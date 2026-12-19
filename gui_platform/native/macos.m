/* macos.m — AppKit shim for seed-libs/gui_platform on macOS.
 *
 * Same scalar sgp_* contract as native/linux.c. Window handles are opaque
 * pointers to SGPWindow records; top-level windows own an NSWindow and a
 * flipped SGView content view, child widgets are SGViews inside it. Text and
 * backgrounds are drawn by SGView; events are read from the NSApplication
 * queue in the same scalar order the Linux shim returns.
 *
 * Build:
 *   clang -O2 -fPIC -dynamiclib -o libseed_gui_macos.so macos.m -framework Cocoa
 *
 * The file name deliberately lacks the .dylib suffix: the current Seed
 * compiler treats a relative extern ending in .dylib as a Seed-calling-
 * convention library. A non-.dylib Mach-O dynamic library is bound as a C
 * library, and dyld finds it through DYLD_LIBRARY_PATH (absolute path).
 */
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <util.h>
#include <time.h>
#include <errno.h>
#include <sandbox.h>
int64_t sgp_sandbox_confine(const uint8_t *root_utf8,
    const uint8_t *control_utf8, const uint8_t *program_utf8,
    int64_t capabilities);

@class SGView;
@class SGDelegate;

@interface SGView : NSView <NSTextInputClient> {
  int _sgAccessNotifyCount;
  NSColor *_sgBackground;
  NSMutableArray *_sgLines;
  NSMutableArray *_sgRects;
  NSString *_sgMarkedText;
  NSString *_sgAccessRole;
  NSString *_sgAccessLabel;
  NSString *_sgAccessHelp;
  NSString *_sgAccessValue;
  int64_t _sgAccessState;
  int64_t _sgAccessActions;
}
- (void)sgSetBackground:(int64_t)rgb;
- (void)sgClear;
- (void)sgAddText:(const char *)utf8 length:(int64_t)length
                x:(CGFloat)x y:(CGFloat)y;
- (void)sgAddTextColor:(const char *)utf8 length:(int64_t)length
                     x:(CGFloat)x y:(CGFloat)y rgb:(int64_t)rgb;
- (void)sgAddRectX:(CGFloat)x y:(CGFloat)y width:(CGFloat)width
            height:(CGFloat)height rgb:(int64_t)rgb;
- (void)sgSetAccessibleRole:(NSString *)role label:(NSString *)label
                       help:(NSString *)help state:(int64_t)state
                    actions:(int64_t)actions;
- (void)sgSetAccessibleState:(int64_t)state actions:(int64_t)actions;
- (void)sgSetAccessibleLabel:(NSString *)label;
- (void)sgSetAccessibleValue:(NSString *)value;
- (void)setAccessibilityValue:(id)value;
- (int)sgAccessNotifyCount;
@end

typedef struct SGPWindow {
  int is_top;
  NSWindow *win;
  SGView *view;
  SGDelegate *delegate;
  int64_t last_w;
  int64_t last_h;
} SGPWindow;

static SGPWindow *sgp_find_view(NSView *view);

typedef struct SGPIMEEvent {
  int kind;
  int64_t window;
  int cursor;
  char text[1024];
} SGPIMEEvent;
static SGPIMEEvent g_ime_events[32];
static int g_ime_head;
static int g_ime_count;
static int64_t g_ax_notification_count;
static char g_ime_last_text[1024];
static int g_ime_last_cursor;

static void sgp_ime_queue_event(int kind, int64_t window, NSString *text,
                                int cursor) {
  if (g_ime_count >= 32) return;
  int index = (g_ime_head + g_ime_count) % 32;
  memset(&g_ime_events[index], 0, sizeof(g_ime_events[index]));
  g_ime_events[index].kind = kind;
  g_ime_events[index].window = window;
  g_ime_events[index].cursor = cursor;
  if (text != nil) {
    NSData *data = [text dataUsingEncoding:NSUTF8StringEncoding];
    if (data != nil) {
      NSUInteger length = [data length];
      if (length >= sizeof(g_ime_events[index].text)) {
        length = sizeof(g_ime_events[index].text) - 1;
      }
      if (length > 0) memcpy(g_ime_events[index].text, [data bytes], length);
      g_ime_events[index].text[length] = 0;
    }
  }
  g_ime_count++;
}

static int sgp_ime_pop_event(int *kind, int64_t *window, int *cursor) {
  if (g_ime_count <= 0) return 0;
  SGPIMEEvent *event = &g_ime_events[g_ime_head];
  g_ime_head = (g_ime_head + 1) % 32;
  g_ime_count--;
  *kind = event->kind;
  *window = event->window;
  *cursor = event->cursor;
  memcpy(g_ime_last_text, event->text, sizeof(g_ime_last_text));
  g_ime_last_cursor = event->cursor;
  return 1;
}

static NSUInteger sgp_utf16_to_utf8_offset(NSString *text, NSUInteger location) {
  if (text == nil) return 0;
  if (location > [text length]) location = [text length];
  NSString *prefix = [text substringToIndex:location];
  NSData *data = [prefix dataUsingEncoding:NSUTF8StringEncoding];
  return data != nil ? [data length] : 0;
}

@interface SGDelegate : NSObject <NSWindowDelegate> {
  SGPWindow *_sgpOwner;
}
- (instancetype)initWithOwner:(SGPWindow *)owner;
@end

static SGPWindow *g_top;
static SGPWindow *g_focused;
static int64_t g_closed_handle;
static SGPWindow *g_windows[256];
static int g_window_count;
static int64_t g_last_window;
static int64_t g_last_x;
static int64_t g_last_y;
static int64_t g_last_key;
static int64_t g_last_char;
static SGPWindow *g_mouse_drag_target;
typedef struct SGPTestMouseEvent {
  int kind;
  SGPWindow *target;
  int64_t x;
  int64_t y;
} SGPTestMouseEvent;
static SGPTestMouseEvent g_test_mouse_events[16];
static int g_test_mouse_head;
static int g_test_mouse_count;
#define SGP_TERMINAL_COPY_CHAR 0x110001
#define SGP_TERMINAL_PASTE_CHAR 0x110002

static NSColor *sgp_color_from_rgb(int64_t rgb) {
  double red = (double)((rgb >> 16) & 255) / 255.0;
  double green = (double)((rgb >> 8) & 255) / 255.0;
  double blue = (double)(rgb & 255) / 255.0;
  return [NSColor colorWithDeviceRed:red green:green blue:blue alpha:1.0];
}

static NSString *sgp_nsstring(const char *utf8, int64_t length) {
  if (utf8 == 0 || length < 0) return nil;
  return [[NSString alloc] initWithBytes:utf8 length:(NSUInteger)length
                                  encoding:NSUTF8StringEncoding];
}

static void sgp_register(SGPWindow *handle) {
  if (g_window_count < 256) g_windows[g_window_count++] = handle;
}

static void sgp_unregister(SGPWindow *handle) {
  for (int i = 0; i < g_window_count; i++) {
    if (g_windows[i] == handle) {
      for (int j = i + 1; j < g_window_count; j++) g_windows[j - 1] = g_windows[j];
      g_window_count--;
      return;
    }
  }
}

static SGPWindow *sgp_handle(int64_t value) {
  return (SGPWindow *)(uintptr_t)value;
}

static int64_t sgp_value(SGPWindow *handle) {
  return (int64_t)(uintptr_t)handle;
}

static SGPWindow *sgp_first_top(void) {
  for (int i = 0; i < g_window_count; i++) {
    if (g_windows[i]->is_top && g_windows[i]->win != nil) return g_windows[i];
  }
  return 0;
}

static SGPWindow *sgp_find_window(NSWindow *win) {
  for (int i = 0; i < g_window_count; i++) {
    if (g_windows[i]->is_top && g_windows[i]->win == win) return g_windows[i];
  }
  return 0;
}

static SGPWindow *sgp_find_view(NSView *view) {
  for (int i = 0; i < g_window_count; i++) {
    if (!g_windows[i]->is_top && g_windows[i]->view == view) return g_windows[i];
  }
  return 0;
}

@implementation SGView

- (instancetype)initWithFrame:(NSRect)frame {
  self = [super initWithFrame:frame];
  if (self) {
    _sgBackground = [[NSColor whiteColor] retain];
    _sgLines = [[NSMutableArray alloc] init];
    _sgRects = [[NSMutableArray alloc] init];
    _sgAccessRole = nil;
    _sgAccessLabel = nil;
    _sgAccessHelp = nil;
    _sgAccessValue = nil;
    _sgMarkedText = nil;
    _sgAccessState = 0;
    _sgAccessActions = 0;
  }
  return self;
}

- (void)dealloc {
  [_sgBackground release];
  [_sgLines release];
  [_sgRects release];
  [_sgAccessRole release];
  [_sgAccessLabel release];
  [_sgAccessHelp release];
  [_sgAccessValue release];
  [_sgMarkedText release];
  [super dealloc];
}

- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }

- (void)sgSetBackground:(int64_t)rgb {
  [_sgBackground release];
  _sgBackground = [sgp_color_from_rgb(rgb) retain];
  [self setNeedsDisplay:YES];
}

- (void)sgClear {
  [_sgLines removeAllObjects];
  [_sgRects removeAllObjects];
}

- (void)sgAddText:(const char *)utf8 length:(int64_t)length
                x:(CGFloat)x y:(CGFloat)y {
  [self sgAddTextColor:utf8 length:length x:x y:y rgb:0];
}

- (void)sgAddTextColor:(const char *)utf8 length:(int64_t)length
                     x:(CGFloat)x y:(CGFloat)y rgb:(int64_t)rgb {
  NSString *text = sgp_nsstring(utf8, length);
  if (text == nil) return;
  NSMutableDictionary *line = [NSMutableDictionary dictionary];
  [line setObject:text forKey:@"text"];
  [line setObject:[NSNumber numberWithDouble:x] forKey:@"x"];
  [line setObject:[NSNumber numberWithDouble:y] forKey:@"y"];
  [line setObject:[NSNumber numberWithLongLong:rgb] forKey:@"rgb"];
  [_sgLines addObject:line];
  [text release];
  [self setNeedsDisplay:YES];
}

- (void)sgAddRectX:(CGFloat)x y:(CGFloat)y width:(CGFloat)width
            height:(CGFloat)height rgb:(int64_t)rgb {
  NSMutableDictionary *rect = [NSMutableDictionary dictionary];
  [rect setObject:[NSNumber numberWithDouble:x] forKey:@"x"];
  [rect setObject:[NSNumber numberWithDouble:y] forKey:@"y"];
  [rect setObject:[NSNumber numberWithDouble:width] forKey:@"width"];
  [rect setObject:[NSNumber numberWithDouble:height] forKey:@"height"];
  [rect setObject:[NSNumber numberWithLongLong:rgb] forKey:@"rgb"];
  [_sgRects addObject:rect];
  [self setNeedsDisplay:YES];
}

- (void)sgSetAccessibleRole:(NSString *)role label:(NSString *)label
                       help:(NSString *)help state:(int64_t)state
                    actions:(int64_t)actions {
  if (_sgAccessRole != role) {
    [_sgAccessRole release];
    _sgAccessRole = [role copy];
  }
  BOOL label_changed = _sgAccessLabel != nil && _sgAccessLabel != label &&
    ![_sgAccessLabel isEqualToString:label];
  if (_sgAccessLabel != label) {
    [_sgAccessLabel release];
    _sgAccessLabel = [label copy];
  }
  if (_sgAccessHelp != help) {
    [_sgAccessHelp release];
    _sgAccessHelp = [help copy];
  }
  _sgAccessState = state;
  _sgAccessActions = actions;
  if (label_changed) {
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self, NSAccessibilityTitleChangedNotification);
  }
  [self setNeedsDisplay:YES];
}

- (void)sgSetAccessibleState:(int64_t)state actions:(int64_t)actions {
  _sgAccessState = state;
  _sgAccessActions = actions;
}

- (int)sgAccessNotifyCount { return _sgAccessNotifyCount; }

- (void)sgSetAccessibleLabel:(NSString *)label {
  if (_sgAccessLabel != label && ![_sgAccessLabel isEqualToString:label]) {
    [_sgAccessLabel release];
    _sgAccessLabel = [label copy];
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self, NSAccessibilityTitleChangedNotification);
  }
}

- (void)sgSetAccessibleValue:(NSString *)value {
  if (_sgAccessValue != value && ![_sgAccessValue isEqualToString:value]) {
    [_sgAccessValue release];
    _sgAccessValue = [value copy];
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
  }
}

- (void)setAccessibilityValue:(id)value {
  if ([value isKindOfClass:[NSString class]]) {
    [self sgSetAccessibleValue:(NSString *)value];
  }
}

- (BOOL)isAccessibilityElement { return YES; }

- (NSString *)accessibilityRole {
  NSString *role = _sgAccessRole;
  if (role == nil) return NSAccessibilityGroupRole;
  if ([role isEqualToString:@"button"]) return NSAccessibilityButtonRole;
  if ([role isEqualToString:@"textbox"]) return NSAccessibilityTextFieldRole;
  if ([role isEqualToString:@"password"]) return NSAccessibilityTextFieldRole;
  if ([role isEqualToString:@"list"]) return NSAccessibilityListRole;
  if ([role isEqualToString:@"tablist"]) return NSAccessibilityTabGroupRole;
  if ([role isEqualToString:@"label"]) return NSAccessibilityStaticTextRole;
  if ([role isEqualToString:@"status"]) return NSAccessibilityStaticTextRole;
  if ([role isEqualToString:@"image"]) return NSAccessibilityImageRole;
  if ([role isEqualToString:@"panel"]) return NSAccessibilityGroupRole;
  return NSAccessibilityGroupRole;
}

- (NSString *)accessibilitySubrole {
  if ([_sgAccessRole isEqualToString:@"password"]) {
    return NSAccessibilitySecureTextFieldSubrole;
  }
  return nil;
}

- (NSString *)accessibilityLabel {
  return _sgAccessLabel != nil ? _sgAccessLabel : @"";
}

- (NSString *)accessibilityHelp {
  return _sgAccessHelp != nil ? _sgAccessHelp : @"";
}

- (id)accessibilityValue {
  return _sgAccessValue != nil ? _sgAccessValue : @"";
}

- (NSArray *)accessibilityChildren {
  NSMutableArray *children = [NSMutableArray array];
  NSArray *subviews = [self subviews];
  for (NSUInteger i = 0; i < [subviews count]; i++) {
    id child = [subviews objectAtIndex:i];
    if (![child isKindOfClass:[SGView class]]) continue;
    SGView *view = (SGView *)child;
    if ([view isHidden]) continue;
    if ((view->_sgAccessState & 4) == 0 && view->_sgAccessRole != nil) continue;
    [children addObject:view];
  }
  return children;
}

- (NSArray *)accessibilityActionNames {
  if ((_sgAccessActions & 2) != 0) {
    return [NSArray arrayWithObject:NSAccessibilityPressAction];
  }
  return [NSArray array];
}

- (BOOL)accessibilityPerformPress {
  if ((_sgAccessActions & 2) == 0) return NO;
  SGPWindow *handle = sgp_find_view(self);
  if (handle == 0 || handle->win == nil) return NO;
  @autoreleasepool {
    NSPoint center = NSMakePoint(NSMidX(self.bounds), NSMidY(self.bounds));
    NSPoint point = [self convertPoint:center toView:nil];
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
        location:point modifierFlags:0
        timestamp:[[NSProcessInfo processInfo] systemUptime]
        windowNumber:handle->win.windowNumber context:nil eventNumber:0
        clickCount:1 pressure:1.0];
    if (event != nil) { [NSApp postEvent:event atStart:NO]; return YES; }
  }
  return NO;
}

- (BOOL)acceptsFirstResponder { return YES; }

- (BOOL)hasMarkedText {
  return _sgMarkedText != nil && [_sgMarkedText length] > 0;
}

- (NSRange)markedRange {
  if (![self hasMarkedText]) return NSMakeRange(NSNotFound, 0);
  return NSMakeRange(0, [_sgMarkedText length]);
}

- (NSRange)selectedRange {
  return NSMakeRange(0, 0);
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange
      replacementRange:(NSRange)replacementRange {
  (void)replacementRange;
  NSString *text = nil;
  if ([string isKindOfClass:[NSAttributedString class]]) {
    text = [(NSAttributedString *)string string];
  } else if ([string isKindOfClass:[NSString class]]) {
    text = (NSString *)string;
  }
  SGPWindow *handle = sgp_find_view(self);
  int64_t target = handle != 0 ? sgp_value(handle) : 0;
  if (text == nil || [text length] == 0) {
    [_sgMarkedText release];
    _sgMarkedText = nil;
    sgp_ime_queue_event(5, target, @"", 0);
    return;
  }
  [_sgMarkedText release];
  _sgMarkedText = [text copy];
  int cursor = (int)sgp_utf16_to_utf8_offset(text, selectedRange.location);
  sgp_ime_queue_event(5, target, text, cursor);
}

- (void)unmarkText {
  [_sgMarkedText release];
  _sgMarkedText = nil;
  SGPWindow *handle = sgp_find_view(self);
  sgp_ime_queue_event(5, handle != 0 ? sgp_value(handle) : 0, @"", 0);
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
  (void)replacementRange;
  NSString *text = nil;
  if ([string isKindOfClass:[NSAttributedString class]]) {
    text = [(NSAttributedString *)string string];
  } else if ([string isKindOfClass:[NSString class]]) {
    text = (NSString *)string;
  }
  if (text == nil) return;
  BOOL had_marked = [self hasMarkedText];
  [_sgMarkedText release];
  _sgMarkedText = nil;
  SGPWindow *handle = sgp_find_view(self);
  int64_t target = handle != 0 ? sgp_value(handle) : 0;
  (void)had_marked;
  if ([text length] > 0) sgp_ime_queue_event(6, target, text, 0);
}

- (void)doCommandBySelector:(SEL)selector {
  (void)selector;
}

- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range
      actualRange:(NSRangePointer)actualRange {
  (void)range;
  if (actualRange != 0) *actualRange = NSMakeRange(NSNotFound, 0);
  return nil;
}

- (NSArray *)validAttributesForMarkedText { return [NSArray array]; }

- (NSRect)firstRectForCharacterRange:(NSRange)range
      actualRange:(NSRangePointer)actualRange {
  (void)range;
  if (actualRange != 0) *actualRange = NSMakeRange(NSNotFound, 0);
  NSRect frame = [self bounds];
  NSRect window_rect = [self convertRect:frame toView:nil];
  NSRect screen_rect = [self.window convertRectToScreen:window_rect];
  return screen_rect;
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
  (void)point;
  return 0;
}

- (void)drawRect:(NSRect)dirty {
  (void)dirty;
  [_sgBackground setFill];
  NSRectFill(self.bounds);
  for (NSUInteger i = 0; i < [_sgRects count]; i++) {
    NSDictionary *rect = [_sgRects objectAtIndex:i];
    CGFloat x = [[rect objectForKey:@"x"] doubleValue];
    CGFloat y = [[rect objectForKey:@"y"] doubleValue];
    CGFloat width = [[rect objectForKey:@"width"] doubleValue];
    CGFloat height = [[rect objectForKey:@"height"] doubleValue];
    int64_t rgb = [[rect objectForKey:@"rgb"] longLongValue];
    [sgp_color_from_rgb(rgb) setFill];
    NSRectFill(NSMakeRect(x, y, width, height));
  }
  NSFont *font = [NSFont systemFontOfSize:12];
  for (NSUInteger i = 0; i < [_sgLines count]; i++) {
    NSDictionary *line = [_sgLines objectAtIndex:i];
    NSString *text = [line objectForKey:@"text"];
    CGFloat x = [[line objectForKey:@"x"] doubleValue];
    CGFloat y = [[line objectForKey:@"y"] doubleValue];
    int64_t rgb = [[line objectForKey:@"rgb"] longLongValue];
    NSDictionary *attributes = [NSDictionary dictionaryWithObjectsAndKeys:
        font, NSFontAttributeName,
        sgp_color_from_rgb(rgb), NSForegroundColorAttributeName, nil];
    [text drawAtPoint:NSMakePoint(x, y) withAttributes:attributes];
  }
}

@end

@implementation SGDelegate

- (instancetype)initWithOwner:(SGPWindow *)owner {
  self = [super init];
  if (self) _sgpOwner = owner;
  return self;
}

- (void)windowWillClose:(NSNotification *)notification {
  (void)notification;
  if (_sgpOwner != 0) {
    g_closed_handle = sgp_value(_sgpOwner);
    if (g_top == _sgpOwner) g_top = 0;
  }
}

@end

int64_t sgp_open(void) {
  @autoreleasepool {
    static int opened = 0;
    NSApplication *app = [NSApplication sharedApplication];
    if (!opened) {
      [app setActivationPolicy:NSApplicationActivationPolicyRegular];
      [app finishLaunching];
      opened = 1;
    }
    return (int64_t)(uintptr_t)app;
  }
}

int64_t sgp_close(int64_t platform) {
  (void)platform;
  g_top = 0;
  g_focused = 0;
  return 0;
}

int64_t sgp_flush(int64_t platform) {
  (void)platform;
  @autoreleasepool {
    for (int i = 0; i < g_window_count; i++) {
      SGPWindow *handle = g_windows[i];
      if (!handle->is_top || handle->win == 0) continue;
      [[handle->win contentView] setNeedsDisplay:YES];
      [handle->win displayIfNeeded];
    }
  }
  return 0;
}

int64_t sgp_dpi(int64_t platform) {
  (void)platform;
  @autoreleasepool {
    NSScreen *screen = [NSScreen mainScreen];
    if (screen == nil) return 96;
    CGFloat scale = [screen backingScaleFactor];
    int64_t dpi = (int64_t)(scale * 72.0 + 0.5);
    if (dpi < 1) return 96;
    return dpi;
  }
}

int64_t sgp_window_create(int64_t platform, int64_t parent, int64_t x,
                          int64_t y, int64_t width, int64_t height) {
  (void)platform;
  @autoreleasepool {
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    SGPWindow *handle = (SGPWindow *)calloc(1, sizeof(SGPWindow));
    if (handle == 0) return 0;
    if (parent == 0) {
      NSRect rect = NSMakeRect(100 + x, 100 + y, (CGFloat)width, (CGFloat)height);
      NSWindow *window = [[NSWindow alloc] initWithContentRect:rect
          styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                     NSWindowStyleMaskResizable)
          backing:NSBackingStoreBuffered defer:NO];
      SGView *view = [[SGView alloc] initWithFrame:NSMakeRect(0, 0,
        (CGFloat)width, (CGFloat)height)];
      [view setAutoresizingMask:(NSViewWidthSizable | NSViewHeightSizable)];
      [window setContentView:view];
      [view release];
      [window setReleasedWhenClosed:NO];
      handle->is_top = 1;
      handle->win = window;
      handle->view = view;
      handle->last_w = width;
      handle->last_h = height;
      [view sgSetAccessibleRole:@"window" label:@"" help:@"" state:4 actions:0];
      SGDelegate *delegate = [[SGDelegate alloc] initWithOwner:handle];
      handle->delegate = delegate;
      [window setDelegate:delegate];
      sgp_register(handle);
      if (g_top == 0) g_top = handle;
      return sgp_value(handle);
    }
    SGPWindow *owner = sgp_handle(parent);
    if (owner == 0 || owner->view == 0) {
      free(handle);
      return 0;
    }
    SGView *view = [[SGView alloc] initWithFrame:NSMakeRect((CGFloat)x,
      (CGFloat)y, (CGFloat)width, (CGFloat)height)];
    [owner->view addSubview:view];
    [view release];
    handle->is_top = 0;
    handle->win = owner->win;
    handle->view = view;
    sgp_register(handle);
    return sgp_value(handle);
  }
}

int64_t sgp_window_destroy(int64_t platform, int64_t window) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0) return 0;
  @autoreleasepool {
    if (handle->is_top) {
      handle->win.delegate = nil;
      [handle->delegate release];
      [handle->win close];
      [handle->win release];
      if (g_top == handle) g_top = 0;
    } else if (handle->view != 0) {
      [handle->view removeFromSuperview];
    }
    if (g_focused == handle) g_focused = 0;
    if (g_closed_handle == window) g_closed_handle = 0;
    sgp_unregister(handle);
    if (g_top == handle) g_top = 0;
    if (g_top == 0) g_top = sgp_first_top();
    free(handle);
  }
  return 0;
}

int64_t sgp_window_show(int64_t platform, int64_t window, int64_t visible) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0) return -1;
  @autoreleasepool {
    if (handle->is_top) {
      if (visible) {
        [handle->win makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
      } else {
        [handle->win orderOut:nil];
      }
    } else {
      [handle->view setHidden:visible ? NO : YES];
    }
  }
  return 0;
}

int64_t sgp_window_move(int64_t platform, int64_t window, int64_t x, int64_t y,
                        int64_t width, int64_t height) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0) return -1;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  @autoreleasepool {
    if (handle->is_top) {
      [handle->win setFrame:NSMakeRect((CGFloat)x, (CGFloat)y,
        (CGFloat)width, (CGFloat)height) display:YES];
      handle->last_w = width;
      handle->last_h = height;
    } else {
      [handle->view setFrame:NSMakeRect((CGFloat)x, (CGFloat)y,
        (CGFloat)width, (CGFloat)height)];
      [handle->view setNeedsDisplay:YES];
    }
  }
  return 0;
}

int64_t sgp_window_fill(int64_t platform, int64_t window, int64_t rgb) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  @autoreleasepool {
    [handle->view sgSetBackground:rgb];
    [handle->view sgClear];
  }
  return 0;
}

static int64_t sgp_unpack_i32(const uint8_t *data) {
  uint32_t value = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
    ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
  return (int64_t)(int32_t)value;
}

int64_t sgp_window_fill_rect(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  (void)platform;
  if (packed == 0 || length != 20) return -1;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  int64_t x = sgp_unpack_i32(packed + 0);
  int64_t y = sgp_unpack_i32(packed + 4);
  int64_t width = sgp_unpack_i32(packed + 8);
  int64_t height = sgp_unpack_i32(packed + 12);
  int64_t rgb = sgp_unpack_i32(packed + 16) & 0xFFFFFF;
  if (width < 1 || height < 1 || width > 32768 || height > 32768) return -1;
  @autoreleasepool {
    [handle->view sgAddRectX:(CGFloat)x y:(CGFloat)y width:(CGFloat)width
      height:(CGFloat)height rgb:rgb];
  }
  return 0;
}

int64_t sgp_window_text(int64_t platform, int64_t window, int64_t x,
                        int64_t y, const uint8_t *text, int64_t length) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || text == 0 || length <= 0) return 0;
  @autoreleasepool {
    [handle->view sgAddTextColor:(const char *)text length:length
                          x:(CGFloat)x y:(CGFloat)y rgb:0];
  }
  return 0;
}

int64_t sgp_window_text_rgb(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  (void)platform;
  if (packed == 0 || length < 12) return -1;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  int64_t x = sgp_unpack_i32(packed + 0);
  int64_t y = sgp_unpack_i32(packed + 4);
  int64_t rgb = sgp_unpack_i32(packed + 8) & 0xFFFFFF;
  int64_t text_length = length - 12;
  if (text_length <= 0) return 0;
  @autoreleasepool {
    [handle->view sgAddTextColor:(const char *)(packed + 12)
                          length:text_length x:(CGFloat)x y:(CGFloat)y
                          rgb:rgb];
  }
  return 0;
}

int64_t sgp_window_title(int64_t platform, int64_t window,
                         const uint8_t *title, int64_t length) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->is_top == 0 || handle->win == nil) return -1;
  @autoreleasepool {
    NSString *text = sgp_nsstring((const char *)title, length);
    if (text == nil) return -1;
    [handle->win setTitle:text];
    if (handle->view != nil) {
      [handle->view sgSetAccessibleRole:@"window" label:text help:@"" state:4
        actions:0];
    }
    [text release];
  }
  return 0;
}

int64_t sgp_window_focus(int64_t platform, int64_t window) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0) return -1;
  @autoreleasepool {
    g_focused = handle;
    if (handle->win != nil) {
      [handle->win makeKeyAndOrderFront:nil];
      [NSApp activateIgnoringOtherApps:YES];
    }
  }
  return 0;
}

int64_t sgp_window_close_protocol(int64_t platform, int64_t window) {
  (void)platform;
  (void)window;
  return 0;
}

int64_t sgp_window_pixel(int64_t platform, int64_t window, int64_t x,
                         int64_t y) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  @autoreleasepool {
    SGView *view = handle->view;
    NSRect bounds = [view bounds];
    NSInteger width = (NSInteger)bounds.size.width;
    NSInteger height = (NSInteger)bounds.size.height;
    if (x < 0 || y < 0 || x >= width || y >= height) return -1;
    [view display];
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:NULL pixelsWide:(NSInteger)width
        pixelsHigh:(NSInteger)height bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bytesPerRow:(NSInteger)width * 4 bitsPerPixel:32];
    if (rep == nil) return -1;
    [view cacheDisplayInRect:bounds toBitmapImageRep:rep];
    unsigned char *bytes = [rep bitmapData];
    if (bytes == 0) {
      [rep release];
      return -1;
    }
    /* NSBitmapImageRep rows start at the top of the bitmap; the view is
     * flipped, so top-left pixel (x,y) maps directly. */
    NSUInteger offset = ((NSUInteger)y * (NSUInteger)[rep bytesPerRow]) +
                        ((NSUInteger)x * 4);
    int64_t red = bytes[offset];
    int64_t green = bytes[offset + 1];
    int64_t blue = bytes[offset + 2];
    [rep release];
    return (red << 16) | (green << 8) | blue;
  }
}

/* AppKit's -hitTest: takes a point in the receiver's superview coordinates;
 * our SGView tree is flipped and every widget is an SGView, so walk subviews
 * explicitly with top-left coordinates. */
static NSView *sgp_hit_view(NSView *view, NSPoint point) {
  NSArray *subviews = [view subviews];
  for (NSInteger i = (NSInteger)[subviews count] - 1; i >= 0; i--) {
    NSView *child = [subviews objectAtIndex:(NSUInteger)i];
    if ([child isHidden]) continue;
    if (NSPointInRect(point, [child frame])) {
      NSPoint local = [child convertPoint:point fromView:view];
      NSView *deeper = sgp_hit_view(child, local);
      return deeper != nil ? deeper : child;
    }
  }
  return nil;
}

int64_t sgp_next_event(int64_t platform) {
  (void)platform;
  for (;;) {
    @autoreleasepool {
      int ime_kind = 0, ime_cursor = 0;
      int64_t ime_window = 0;
      if (sgp_ime_pop_event(&ime_kind, &ime_window, &ime_cursor)) {
        g_last_window = ime_window;
        g_last_x = 0;
        g_last_y = 0;
        g_last_key = ime_cursor;
        g_last_char = 0;
        return ime_kind;
      }
      if (g_closed_handle != 0) {
        g_last_window = g_closed_handle;
        g_closed_handle = 0;
        return 3;
      }
      if (g_test_mouse_count > 0) {
        SGPTestMouseEvent queued = g_test_mouse_events[g_test_mouse_head];
        g_test_mouse_head = (g_test_mouse_head + 1) % 16;
        g_test_mouse_count--;
        g_last_window = sgp_value(queued.target);
        g_last_x = queued.x;
        g_last_y = queued.y;
        g_last_key = 0;
        g_last_char = 0;
        return queued.kind;
      }
      for (int i = 0; i < g_window_count; i++) {
        SGPWindow *handle = g_windows[i];
        if (!handle->is_top || handle->win == nil || handle->view == nil) continue;
        NSSize size = [handle->view bounds].size;
        int64_t width = (int64_t)size.width;
        int64_t height = (int64_t)size.height;
        if (width < 1) width = 1;
        if (height < 1) height = 1;
        if (handle->last_w != width || handle->last_h != height) {
          handle->last_w = width;
          handle->last_h = height;
          g_last_window = sgp_value(handle);
          g_last_x = width;
          g_last_y = height;
          return 2;
        }
      }
      NSEventMask mask = NSEventMaskLeftMouseDown |
        NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp |
        NSEventMaskKeyDown;
      NSEvent *event = [NSApp nextEventMatchingMask:mask
          untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]
          inMode:NSDefaultRunLoopMode dequeue:YES];
      if (event == nil) continue;
      if (event.type == NSEventTypeLeftMouseDown) {
        NSWindow *win = event.window;
        SGPWindow *top = (win != nil) ? sgp_find_window(win) : g_top;
        if (top == 0 || top->view == nil) continue;
        NSPoint point = [top->view convertPoint:event.locationInWindow
                                       fromView:nil];
        NSView *hit = sgp_hit_view(top->view, point);
        SGPWindow *target = 0;
        if (hit != nil) target = sgp_find_view(hit);
        if (target == 0) target = top;
        NSPoint local = point;
        if (target->view != nil) {
          local = [target->view convertPoint:point fromView:top->view];
        }
        g_mouse_drag_target = target;
        g_last_window = sgp_value(target);
        g_last_x = (int64_t)local.x;
        g_last_y = (int64_t)local.y;
        return 1;
      }
      if (event.type == NSEventTypeLeftMouseDragged ||
          event.type == NSEventTypeLeftMouseUp) {
        NSWindow *win = event.window;
        SGPWindow *top = (win != nil) ? sgp_find_window(win) : g_top;
        SGPWindow *target = g_mouse_drag_target;
        if (target == 0) target = top;
        if (target == 0 || target->view == nil || top == 0 ||
            top->view == nil) {
          if (event.type == NSEventTypeLeftMouseUp) g_mouse_drag_target = 0;
          continue;
        }
        NSPoint point = [top->view convertPoint:event.locationInWindow
                                       fromView:nil];
        NSPoint local = [target->view convertPoint:point fromView:top->view];
        g_last_window = sgp_value(target);
        g_last_x = (int64_t)local.x;
        g_last_y = (int64_t)local.y;
        if (event.type == NSEventTypeLeftMouseUp) g_mouse_drag_target = 0;
        return event.type == NSEventTypeLeftMouseDragged ? 7 : 8;
      }
      if (event.type == NSEventTypeKeyDown) {
        SGPWindow *target = g_focused;
        if (target == 0) target = g_top;
        const char *ime_mode = getenv("SEED_IME");
        if (ime_mode != 0 && strcmp(ime_mode, "macos") == 0 &&
            target != 0 && target->view != nil) {
          NSString *chars = [event characters];
          unichar first = (chars != nil && [chars length] > 0) ?
            [chars characterAtIndex:0] : 0;
          NSString *role = [target->view accessibilityRole];
          if ([role isEqualToString:NSAccessibilityTextFieldRole] &&
              first >= 0x20 && first != 0x7f &&
              (event.modifierFlags & NSEventModifierFlagControl) == 0) {
            [target->view interpretKeyEvents:[NSArray arrayWithObject:event]];
            if (g_ime_count > 0) continue;
          }
        }
        g_last_window = (target != 0) ? sgp_value(target) : 0;
        g_last_key = (int64_t)event.keyCode;
        NSString *chars = [event characters];
        if (chars == nil || [chars length] == 0) {
          g_last_char = 0;
        } else {
          unichar c = [chars characterAtIndex:0];
          BOOL control = (event.modifierFlags & NSEventModifierFlagControl) != 0;
          BOOL shift = (event.modifierFlags & NSEventModifierFlagShift) != 0;
          if (c == 0x7f || c == NSBackspaceCharacter) g_last_char = 8;
          else if (control && shift && (c == 'c' || c == 'C')) {
            g_last_char = SGP_TERMINAL_COPY_CHAR;
          } else if (control && shift && (c == 'v' || c == 'V')) {
            g_last_char = SGP_TERMINAL_PASTE_CHAR;
          } else if (control && (c == 'c' || c == 'C')) g_last_char = 3;
          else if (control && (c == 'v' || c == 'V')) g_last_char = 22;
          else if (control && (c == 'x' || c == 'X')) g_last_char = 24;
          else g_last_char = (int64_t)c;
        }
        return 4;
      }
    }
  }
}

int64_t sgp_event_window(int64_t platform) {
  (void)platform;
  return g_last_window;
}

int64_t sgp_event_x(int64_t platform) {
  (void)platform;
  return g_last_x;
}

int64_t sgp_event_y(int64_t platform) {
  (void)platform;
  return g_last_y;
}

int64_t sgp_event_key(int64_t platform) {
  (void)platform;
  return g_last_key;
}

int64_t sgp_event_char(int64_t platform) {
  (void)platform;
  return g_last_char;
}

int64_t sgp_clipboard_set(int64_t platform, const uint8_t *text,
                          int64_t length) {
  (void)platform;
  if (length < 0 || length > 65536 || (length > 0 && text == 0)) return -1;
  @autoreleasepool {
    NSPasteboard *board = [NSPasteboard generalPasteboard];
    [board clearContents];
    NSString *string = [[NSString alloc] initWithBytes:text
        length:(NSUInteger)length encoding:NSUTF8StringEncoding];
    if (string == nil) return -1;
    BOOL ok = [board setString:string forType:NSPasteboardTypeString];
    [string release];
    return ok ? 0 : -1;
  }
}

int64_t sgp_clipboard_get(int64_t platform, uint8_t *out, int64_t capacity) {
  (void)platform;
  if (out == 0 || capacity <= 0) return -1;
  @autoreleasepool {
    NSPasteboard *board = [NSPasteboard generalPasteboard];
    NSString *string = [board stringForType:NSPasteboardTypeString];
    if (string == nil) return 0;
    NSData *data = [string dataUsingEncoding:NSUTF8StringEncoding];
    if (data == nil) return -1;
    NSUInteger length = [data length];
    if ((int64_t)length > capacity) return -2;
    if (length > 0) memcpy(out, [data bytes], length);
    return (int64_t)length;
  }
}

/* Gate test hooks: OS-level CGEventPost is refused under SSH without
 * Accessibility permission, so the gate posts an NSEvent into the same
 * NSApplication queue real events use. */
int64_t sgp_test_click(int64_t platform, int64_t x, int64_t y) {
  (void)platform;
  SGPWindow *click_base = g_top != 0 ? g_top : sgp_first_top();
  if (click_base == 0 || click_base->win == nil) return -1;
  @autoreleasepool {
    NSPoint base = [click_base->view convertPoint:NSMakePoint((CGFloat)x, (CGFloat)y)
                                     toView:nil];
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
        location:base modifierFlags:0
        timestamp:[[NSProcessInfo processInfo] systemUptime]
        windowNumber:click_base->win.windowNumber context:nil eventNumber:0
        clickCount:1 pressure:1.0];
    if (event == nil) return -1;
    [NSApp postEvent:event atStart:NO];
  }
  return 0;
}

int64_t sgp_test_key(int64_t platform, int64_t character) {
  (void)platform;
  SGPWindow *base = g_focused;
  if (base != 0 && base->win == nil) base = 0;
  if (base == 0) base = g_top;
  if (base == 0) base = sgp_first_top();
  if (base == 0 || base->win == nil) return -1;
  @autoreleasepool {
    unichar buffer[1];
    NSEventModifierFlags flags = 0;
    if (character == SGP_TERMINAL_COPY_CHAR) {
      buffer[0] = 'c';
      flags = NSEventModifierFlagControl | NSEventModifierFlagShift;
    } else if (character == SGP_TERMINAL_PASTE_CHAR) {
      buffer[0] = 'v';
      flags = NSEventModifierFlagControl | NSEventModifierFlagShift;
    } else {
      buffer[0] = (unichar)character;
    }
    NSString *chars = [NSString stringWithCharacters:buffer length:1];
    NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown
        location:NSMakePoint(0, 0) modifierFlags:flags
        timestamp:[[NSProcessInfo processInfo] systemUptime]
        windowNumber:base->win.windowNumber context:nil
        characters:chars charactersIgnoringModifiers:chars
        isARepeat:NO keyCode:0];
    if (event == nil) return -1;
    [NSApp postEvent:event atStart:NO];
  }
  return 0;
}

static int sgp_queue_test_mouse(int kind, SGPWindow *target, int64_t x,
                                int64_t y) {
  if (target == 0 || g_test_mouse_count >= 16) return -1;
  int index = (g_test_mouse_head + g_test_mouse_count) % 16;
  g_test_mouse_events[index].kind = kind;
  g_test_mouse_events[index].target = target;
  g_test_mouse_events[index].x = x;
  g_test_mouse_events[index].y = y;
  g_test_mouse_count++;
  return 0;
}

int64_t sgp_test_drag_window(int64_t platform, int64_t window_handle,
                             int64_t x1, int64_t y1, int64_t x2, int64_t y2) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window_handle);
  if (handle == 0 || !handle->is_top || handle->win == nil ||
      handle->view == nil) return -1;
  @autoreleasepool {
    NSPoint start = NSMakePoint((CGFloat)x1, (CGFloat)y1);
    NSPoint end = NSMakePoint((CGFloat)x2, (CGFloat)y2);
    NSView *hit = sgp_hit_view(handle->view, start);
    SGPWindow *target = (hit != nil) ? sgp_find_view(hit) : handle;
    if (target == 0 || target->view == nil) target = handle;
    NSPoint local_start = [target->view convertPoint:start fromView:handle->view];
    NSPoint local_end = [target->view convertPoint:end fromView:handle->view];
    if (sgp_queue_test_mouse(1, target, (int64_t)local_start.x,
          (int64_t)local_start.y) != 0 ||
        sgp_queue_test_mouse(7, target, (int64_t)local_end.x,
          (int64_t)local_end.y) != 0 ||
        sgp_queue_test_mouse(8, target, (int64_t)local_end.x,
          (int64_t)local_end.y) != 0) return -1;
  }
  return 0;
}

/* --- Bounded modal dialogs ---------------------------------------------- */
/* Same scalar contract as native/linux.c sgp_dialog_run. */
#define SGP_DIALOG_INPUT_MAX 2048
#define SGP_DIALOG_VISIBLE_ROWS 12

static int sgp_mac_dialog_field(const char *packed, size_t total, size_t *pos,
                                char *dst, size_t capacity) {
  if (*pos >= total) { dst[0] = 0; return 0; }
  size_t out = 0;
  while (*pos < total && packed[*pos] != 0) {
    if (out + 1 < capacity) dst[out++] = packed[*pos];
    (*pos)++;
  }
  dst[out] = 0;
  if (*pos < total && packed[*pos] == 0) (*pos)++;
  return (int)out;
}

static int sgp_mac_dialog_parse_items(const char *items, size_t length,
                                      int **starts, int **lengths) {
  int count = 0;
  size_t i = 0;
  while (i < length) {
    size_t start = i;
    while (i < length && items[i] != '\n') i++;
    if (i > start) count++;
    if (i < length) i++;
  }
  *starts = (int *)calloc((size_t)(count > 0 ? count : 1), sizeof(int));
  *lengths = (int *)calloc((size_t)(count > 0 ? count : 1), sizeof(int));
  if (*starts == 0 || *lengths == 0) return -1;
  int index = 0;
  i = 0;
  while (i < length) {
    size_t start = i;
    while (i < length && items[i] != '\n') i++;
    if (i > start) {
      (*starts)[index] = (int)start;
      (*lengths)[index] = (int)(i - start);
      index++;
    }
    if (i < length) i++;
  }
  return index;
}

#define SGP_MAC_DIALOG_LIST_TOP 76
#define SGP_MAC_DIALOG_ROW_HEIGHT 18
#define SGP_MAC_DIALOG_QUERY_MAX 256

static int g_dialog_test_click_pending = 0;
static int g_dialog_test_click_x = 0;
static int g_dialog_test_click_y = 0;

int64_t sgp_test_dialog_click(int64_t platform, int64_t x, int64_t y) {
  (void)platform;
  g_dialog_test_click_pending = 1;
  g_dialog_test_click_x = (int)x;
  g_dialog_test_click_y = (int)y;
  return 0;
}

static int sgp_mac_dialog_matches(const char *text, int length,
                                  const char *query, size_t query_len) {
  if (query_len == 0) return 1;
  size_t matched = 0;
  for (int i = 0; i < length && matched < query_len; i++) {
    unsigned char c = (unsigned char)text[i];
    unsigned char q = (unsigned char)query[matched];
    if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
    if (q >= 'A' && q <= 'Z') q = (unsigned char)(q - 'A' + 'a');
    if (c == q) matched++;
  }
  return matched == query_len;
}

static int sgp_mac_dialog_refresh_matches(const char *items,
                                          const int *starts,
                                          const int *lengths, int item_count,
                                          const char *query, size_t query_len,
                                          int *matches) {
  int count = 0;
  for (int i = 0; i < item_count; i++) {
    if (sgp_mac_dialog_matches(items + starts[i], lengths[i], query,
                               query_len)) {
      matches[count++] = i;
    }
  }
  return count;
}

int64_t sgp_dialog_run(int64_t platform, int64_t kind, const uint8_t *packed,
                       int64_t packed_len, uint8_t *out, int64_t capacity) {
  (void)platform;
  if (packed == 0 || packed_len <= 0 || out == 0 || capacity <= 0 ||
      kind < 0 || kind > 3) return -3;
  const char *data = (const char *)packed;
  size_t total = (size_t)packed_len;
  size_t pos = 0;
  char title[256];
  char prompt[2048];
  char action[256];
  action[0] = 0;
  sgp_mac_dialog_field(data, total, &pos, title, sizeof(title));
  sgp_mac_dialog_field(data, total, &pos, prompt, sizeof(prompt));
  if (kind == 0) sgp_mac_dialog_field(data, total, &pos, action, sizeof(action));
  const char *items = (pos < total) ? data + pos : "";
  size_t items_len = (pos < total) ? total - pos : 0;

  int *item_starts = 0;
  int *item_lengths = 0;
  int item_count = 0;
  if (kind >= 2) {
    item_count = sgp_mac_dialog_parse_items(items, items_len, &item_starts,
                                            &item_lengths);
    if (item_count < 0) return -3;
  }
  int rows = item_count < SGP_DIALOG_VISIBLE_ROWS
             ? item_count : SGP_DIALOG_VISIBLE_ROWS;
  if (rows < 1) rows = 1;
  int width = 520;
  int height = (kind <= 1) ? 170 : (80 + rows * 18 + 28);
  char input[SGP_DIALOG_INPUT_MAX];
  size_t input_len = 0;
  char query[SGP_MAC_DIALOG_QUERY_MAX];
  size_t query_len = 0;
  int *matches = 0;
  int match_count = item_count;
  if (kind >= 2) {
    matches = (int *)malloc((size_t)(item_count > 0 ? item_count : 1) *
                            sizeof(int));
    if (matches == 0) {
      free(item_starts);
      free(item_lengths);
      return -3;
    }
    for (int i = 0; i < item_count; i++) matches[i] = i;
  }
  int selected = 0;
  int scroll = 0;
  int done = 0;
  int cancelled = 0;
  int64_t result = -1;

  @autoreleasepool {
    NSRect rect = NSMakeRect(140, 140, (CGFloat)width, (CGFloat)height);
    NSWindow *window = [[NSWindow alloc] initWithContentRect:rect
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered
        defer:NO];
    SGView *view = [[SGView alloc] initWithFrame:NSMakeRect(0, 0,
        (CGFloat)width, (CGFloat)height)];
    [window setContentView:view];
    [view release];
    [window setReleasedWhenClosed:NO];
    NSString *window_title = [[NSString alloc] initWithBytes:title
        length:strlen(title) encoding:NSUTF8StringEncoding];
    if (window_title != nil) {
      [window setTitle:window_title];
      [window_title release];
    }
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [view sgSetBackground:0xFFFFFF];

    while (!done) {
      [view sgClear];
      [view sgAddText:(const char *)title length:(int64_t)strlen(title)
                    x:12 y:16];
      [view sgAddText:(const char *)prompt length:(int64_t)strlen(prompt)
                    x:12 y:46];
      if (kind <= 1) {
        if (kind == 1) {
          char mask[SGP_DIALOG_INPUT_MAX];
          size_t masked = 0;
          for (size_t i = 0; i < input_len; i++) {
            if (((unsigned char)input[i] & 0xC0) != 0x80) mask[masked++] = '*';
          }
          mask[masked] = 0;
          [view sgAddText:mask length:(int64_t)masked x:12 y:86];
        } else {
          [view sgAddText:input length:(int64_t)input_len x:12 y:86];
        }
        const char *hint = strlen(action) > 0 && kind == 0 ? action : "Enter = OK";
        [view sgAddText:hint length:(int64_t)strlen(hint) x:12
                      y:(CGFloat)(height - 32)];
      } else {
        char qline[SGP_MAC_DIALOG_QUERY_MAX + 16];
        int qlen = snprintf(qline, sizeof(qline), "Filter: %.*s",
                            (int)query_len, query);
        if (qlen > 0) {
          [view sgAddText:qline length:(int64_t)qlen x:12 y:62];
        }
        if (match_count == 0) selected = 0;
        else if (selected >= match_count) selected = match_count - 1;
        if (selected < scroll) scroll = selected;
        if (selected >= scroll + rows) scroll = selected - rows + 1;
        if (scroll < 0) scroll = 0;
        for (int row = 0; row < rows && scroll + row < match_count; row++) {
          int filtered_index = scroll + row;
          int index = matches[filtered_index];
          char line[1024];
          size_t used = 0;
          if (filtered_index == selected) {
            line[used++] = '>';
            line[used++] = ' ';
          }
          int copy = item_lengths[index];
          if (copy > (int)(sizeof(line) - used - 1)) {
            copy = (int)(sizeof(line) - used - 1);
          }
          memcpy(line + used, items + item_starts[index], (size_t)copy);
          used += (size_t)copy;
          [view sgAddText:line length:(int64_t)used x:12
                        y:(CGFloat)(80 + row * 18)];
        }
      }
      [view setNeedsDisplay:YES];
      [view display];

      int click_x = -1;
      int click_y = -1;
      NSEvent *event = nil;
      if (g_dialog_test_click_pending != 0) {
        click_x = g_dialog_test_click_x;
        click_y = g_dialog_test_click_y;
        g_dialog_test_click_pending = 0;
      } else {
        event = [NSApp nextEventMatchingMask:(NSEventMaskKeyDown |
            NSEventMaskLeftMouseDown)
            untilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]
            inMode:NSDefaultRunLoopMode dequeue:YES];
        if (event == nil) continue;
        if (event.type == NSEventTypeLeftMouseDown) {
          if ([event window] == window) {
            NSPoint local = [view convertPoint:[event locationInWindow]
                                      fromView:nil];
            click_x = (int)local.x;
            click_y = (int)local.y;
          }
        }
      }
      if (click_x >= 0) {
        if (kind >= 2 && match_count > 0 && click_x >= 8 &&
            click_x <= width - 8 && click_y >= SGP_MAC_DIALOG_LIST_TOP &&
            click_y < SGP_MAC_DIALOG_LIST_TOP +
                       rows * SGP_MAC_DIALOG_ROW_HEIGHT) {
          int row = (click_y - SGP_MAC_DIALOG_LIST_TOP) /
                    SGP_MAC_DIALOG_ROW_HEIGHT;
          if (scroll + row < match_count) {
            selected = scroll + row;
            done = 1;
          }
        }
        continue;
      }
      if (event == nil || event.type != NSEventTypeKeyDown) continue;
      NSString *chars = [event characters];
      if (chars == nil || [chars length] == 0) continue;
      unichar c = [chars characterAtIndex:0];
      if (c == 27) {
        cancelled = 1;
        done = 1;
      } else if (c == 13 || c == 3) {
        if (kind < 2 || match_count > 0) done = 1;
      } else if (c == 127 || c == 8) {
        if (kind <= 1 && input_len > 0) {
          input_len--;
          while (input_len > 0 &&
                 ((unsigned char)input[input_len] & 0xC0) == 0x80) {
            input_len--;
          }
        } else if (kind >= 2 && query_len > 0) {
          query_len--;
          while (query_len > 0 &&
                 ((unsigned char)query[query_len] & 0xC0) == 0x80) {
            query_len--;
          }
          match_count = sgp_mac_dialog_refresh_matches(items, item_starts,
              item_lengths, item_count, query, query_len, matches);
          selected = 0;
          scroll = 0;
        }
      } else if (c == 0xF701) {
        if (kind >= 2 && match_count > 0 && selected + 1 < match_count)
          selected++;
      } else if (c == 0xF700) {
        if (kind >= 2 && match_count > 0 && selected > 0) selected--;
      } else if (c >= 32) {
        NSData *encoded = [chars dataUsingEncoding:NSUTF8StringEncoding];
        if (encoded != nil) {
          const char *bytes = (const char *)[encoded bytes];
          NSUInteger count = [encoded length];
          if (kind <= 1) {
            for (NSUInteger i = 0; i < count &&
                 input_len < SGP_DIALOG_INPUT_MAX; i++) {
              input[input_len++] = bytes[i];
            }
          } else {
            int changed = 0;
            for (NSUInteger i = 0; i < count &&
                 query_len < SGP_MAC_DIALOG_QUERY_MAX - 1; i++) {
              query[query_len++] = bytes[i];
              changed = 1;
            }
            if (changed) {
              query[query_len] = 0;
              match_count = sgp_mac_dialog_refresh_matches(items, item_starts,
                  item_lengths, item_count, query, query_len, matches);
              selected = 0;
              scroll = 0;
            }
          }
        }
      }
    }
    [window orderOut:nil];
    [window close];
    [window release];
  }

  if (!cancelled) {
    const char *source = input;
    size_t length = input_len;
    if (kind >= 2) {
      if (match_count > 0 && selected >= 0 && selected < match_count) {
        int item_index = matches[selected];
        source = items + item_starts[item_index];
        length = (size_t)item_lengths[item_index];
      } else {
        source = "";
        length = 0;
      }
    }
    if ((int64_t)length > capacity) {
      result = -2;
    } else {
      if (length > 0) memcpy(out, source, length);
      result = (int64_t)length;
    }
  }
  free(item_starts);
  free(item_lengths);
  free(matches);
  return result;
}

/* --- Bounded folder picker (AppKit) ------------------------------------- */
#define SGP_PICK_ROWS 14

static int sgp_mac_pick_compare(const void *a, const void *b) {
  const char *const *left = (const char *const *)a;
  const char *const *right = (const char *const *)b;
  return strcmp(*left, *right);
}

static int sgp_mac_pick_load(const char *directory, char ***names_out) {
  *names_out = 0;
  DIR *dir = opendir(directory);
  if (dir == 0) return 0;
  int capacity = 16;
  int count = 0;
  char **names = (char **)malloc((size_t)capacity * sizeof(char *));
  if (names == 0) {
    closedir(dir);
    return 0;
  }
  struct dirent *entry;
  char full[4096];
  while ((entry = readdir(dir)) != 0) {
    if (entry->d_name[0] == '.') continue;
    if (snprintf(full, sizeof(full), "%s/%s", directory, entry->d_name) >=
        (int)sizeof(full)) continue;
    struct stat info;
    if (stat(full, &info) != 0 || !S_ISDIR(info.st_mode)) continue;
    if (count == capacity) {
      capacity *= 2;
      char **grown = (char **)realloc(names, (size_t)capacity * sizeof(char *));
      if (grown == 0) break;
      names = grown;
    }
    char *copy = (char *)malloc(strlen(entry->d_name) + 1);
    if (copy == 0) break;
    strcpy(copy, entry->d_name);
    names[count++] = copy;
  }
  closedir(dir);
  if (count > 1) qsort(names, (size_t)count, sizeof(char *), sgp_mac_pick_compare);
  *names_out = names;
  return count;
}

static void sgp_mac_pick_free(char **names, int count) {
  if (names == 0) return;
  for (int i = 0; i < count; i++) free(names[i]);
  free(names);
}

static void sgp_mac_pick_parent(const char *directory, char *out, size_t capacity) {
  size_t length = strlen(directory);
  while (length > 1 && directory[length - 1] == '/') length--;
  if (length <= 1) {
    snprintf(out, capacity, "%s", "/");
    return;
  }
  size_t end = length;
  while (end > 0 && directory[end - 1] != '/') end--;
  if (end == 0) {
    snprintf(out, capacity, "%s", directory);
    return;
  }
  while (end > 1 && directory[end - 1] == '/') end--;
  if (end == 0) end = 1;
  size_t copy = end < capacity - 1 ? end : capacity - 1;
  memcpy(out, directory, copy);
  out[copy] = 0;
}

#define SGP_MAC_PICK_LIST_TOP 72

static int sgp_mac_pick_activate(char *cwd, size_t cwd_capacity,
                                 char ***names_ptr, int *name_count_ptr,
                                 int selected) {
  if (selected == 0) return 1;
  if (selected == 1) {
    if (strcmp(cwd, "/") != 0) {
      char parent[4096];
      sgp_mac_pick_parent(cwd, parent, sizeof(parent));
      snprintf(cwd, cwd_capacity, "%s", parent);
      sgp_mac_pick_free(*names_ptr, *name_count_ptr);
      *name_count_ptr = sgp_mac_pick_load(cwd, names_ptr);
    }
    return 0;
  }
  if (selected - 2 < *name_count_ptr) {
    char next[4096];
    int written = snprintf(next, sizeof(next), "%s/%s", cwd,
                           (*names_ptr)[selected - 2]);
    if (written > 0 && written < (int)sizeof(next)) {
      struct stat info;
      if (stat(next, &info) == 0 && S_ISDIR(info.st_mode)) {
        snprintf(cwd, cwd_capacity, "%s", next);
        sgp_mac_pick_free(*names_ptr, *name_count_ptr);
        *name_count_ptr = sgp_mac_pick_load(cwd, names_ptr);
      }
    }
  }
  return 0;
}

#define SGP_MAC_PICK_QUERY_MAX 256

static int sgp_mac_pick_refresh(char **names, int name_count,
                                const char *query, int *matches) {
  size_t query_len = strlen(query);
  int count = 0;
  for (int i = 0; i < name_count; i++) {
    if (sgp_mac_dialog_matches(names[i], (int)strlen(names[i]), query,
                               query_len)) {
      matches[count++] = i;
    }
  }
  return count;
}

static int sgp_mac_pick_refresh_alloc(char **names, int name_count,
                                      const char *query, int **matches_ptr) {
  int capacity = name_count > 0 ? name_count : 1;
  int *grown = (int *)realloc(*matches_ptr, (size_t)capacity * sizeof(int));
  if (grown == 0) return 0;
  *matches_ptr = grown;
  return sgp_mac_pick_refresh(names, name_count, query, grown);
}

static int sgp_mac_pick_view_index(int selected, const int *matches,
                                   int match_count) {
  if (selected < 0) return -1;
  if (selected < 2) return selected;
  if (selected - 2 < match_count) return matches[selected - 2] + 2;
  return -1;
}

int64_t sgp_pick_folder(int64_t platform, const uint8_t *title,
                        int64_t title_len, uint8_t *out, int64_t capacity) {
  (void)platform;
  if (title == 0 || title_len < 0 || out == 0 || capacity <= 0) return -3;
  char dialog_title[256];
  size_t tlen = (size_t)title_len;
  if (tlen >= sizeof(dialog_title)) tlen = sizeof(dialog_title) - 1;
  memcpy(dialog_title, title, tlen);
  dialog_title[tlen] = 0;

  char cwd[4096];
  const char *start = getenv("SPROUT_PICKER_DIR");
  if (start == 0 || start[0] == 0) start = getenv("HOME");
  if (start == 0 || start[0] == 0) start = ".";
  char resolved[4096];
  if (realpath(start, resolved) != 0) snprintf(cwd, sizeof(cwd), "%s", resolved);
  else snprintf(cwd, sizeof(cwd), "%s", start);

  int width = 600;
  int height = 80 + SGP_PICK_ROWS * 18 + 28;
  char **names = 0;
  int name_count = sgp_mac_pick_load(cwd, &names);
  char query[SGP_MAC_PICK_QUERY_MAX];
  int query_len = 0;
  query[0] = 0;
  int *matches = 0;
  int match_count = sgp_mac_pick_refresh_alloc(names, name_count, query,
                                               &matches);
  int selected = 0;
  int scroll = 0;
  int done = 0;
  int cancelled = 0;
  int64_t result = -3;

  @autoreleasepool {
    NSRect rect = NSMakeRect(140, 140, (CGFloat)width, (CGFloat)height);
    NSWindow *window = [[NSWindow alloc] initWithContentRect:rect
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered
        defer:NO];
    SGView *view = [[SGView alloc] initWithFrame:NSMakeRect(0, 0,
        (CGFloat)width, (CGFloat)height)];
    [window setContentView:view];
    [view release];
    [window setReleasedWhenClosed:NO];
    NSString *window_title = [[NSString alloc] initWithBytes:dialog_title
        length:strlen(dialog_title) encoding:NSUTF8StringEncoding];
    if (window_title != nil) {
      [window setTitle:window_title];
      [window_title release];
    }
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [view sgSetBackground:0xFFFFFF];

    while (!done) {
      [view sgClear];
      [view sgAddText:(const char *)dialog_title
               length:(int64_t)strlen(dialog_title) x:12 y:16];
      [view sgAddText:cwd length:(int64_t)strlen(cwd) x:12 y:42];
      char qline[SGP_MAC_PICK_QUERY_MAX + 16];
      snprintf(qline, sizeof(qline), "Filter: %s", query);
      [view sgAddText:qline length:(int64_t)strlen(qline) x:12 y:60];
      int total = match_count + 2;
      if (selected >= total) selected = total - 1;
      if (selected < scroll) scroll = selected;
      if (selected >= scroll + SGP_PICK_ROWS) scroll = selected - SGP_PICK_ROWS + 1;
      if (scroll < 0) scroll = 0;
      for (int row = 0; row < SGP_PICK_ROWS && scroll + row < total; row++) {
        int index = scroll + row;
        const char *label = "";
        char line[2048];
        if (index == 0) label = "[ Select this folder ]";
        else if (index == 1) label = "..";
        else label = names[matches[index - 2]];
        size_t used = 0;
        if (index == selected) { line[used++] = '>'; line[used++] = ' '; }
        size_t label_len = strlen(label);
        if (label_len > sizeof(line) - used - 1) label_len = sizeof(line) - used - 1;
        memcpy(line + used, label, label_len);
        used += label_len;
        [view sgAddText:line length:(int64_t)used x:12 y:(CGFloat)(76 + row * 18)];
      }
      [view setNeedsDisplay:YES];
      [view display];

      int click_x = -1;
      int click_y = -1;
      NSEvent *event = nil;
      if (g_dialog_test_click_pending != 0) {
        click_x = g_dialog_test_click_x;
        click_y = g_dialog_test_click_y;
        g_dialog_test_click_pending = 0;
      } else {
        event = [NSApp nextEventMatchingMask:(NSEventMaskKeyDown |
            NSEventMaskLeftMouseDown)
            untilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]
            inMode:NSDefaultRunLoopMode dequeue:YES];
        if (event == nil) continue;
        if (event.type == NSEventTypeLeftMouseDown) {
          if ([event window] == window) {
            NSPoint local = [view convertPoint:[event locationInWindow]
                                      fromView:nil];
            click_x = (int)local.x;
            click_y = (int)local.y;
          }
        }
      }
      if (click_x >= 0) {
        if (click_x >= 8 && click_x <= width - 8 &&
            click_y >= SGP_MAC_PICK_LIST_TOP &&
            click_y < SGP_MAC_PICK_LIST_TOP + SGP_PICK_ROWS * 18) {
          int row = (click_y - SGP_MAC_PICK_LIST_TOP) / 18;
          if (scroll + row < total) {
            selected = scroll + row;
            int mapped = sgp_mac_pick_view_index(selected, matches,
                                                 match_count);
            if (mapped >= 0 && sgp_mac_pick_activate(cwd, sizeof(cwd), &names,
                                                     &name_count, mapped)) {
              done = 1;
            } else {
              query_len = 0;
              query[0] = 0;
              match_count = sgp_mac_pick_refresh_alloc(names, name_count,
                                                       query, &matches);
              selected = 0;
              scroll = 0;
            }
          }
        }
        continue;
      }
      if (event == nil || event.type != NSEventTypeKeyDown) continue;
      NSString *chars = [event characters];
      if (chars == nil || [chars length] == 0) continue;
      unichar c = [chars characterAtIndex:0];
      if (c == 27) { cancelled = 1; done = 1; }
      else if (c == 127 || c == 8) {
        if (query_len > 0) {
          query_len--;
          while (query_len > 0 &&
                 ((unsigned char)query[query_len] & 0xC0) == 0x80) {
            query_len--;
          }
          query[query_len] = 0;
          match_count = sgp_mac_pick_refresh(names, name_count, query, matches);
          selected = match_count > 0 ? 2 : 0;
          scroll = 0;
        } else if (strcmp(cwd, "/") != 0) {
          char parent[4096];
          sgp_mac_pick_parent(cwd, parent, sizeof(parent));
          snprintf(cwd, sizeof(cwd), "%s", parent);
          sgp_mac_pick_free(names, name_count);
          name_count = sgp_mac_pick_load(cwd, &names);
          match_count = sgp_mac_pick_refresh_alloc(names, name_count, query,
                                                   &matches);
          selected = 1;
          scroll = 0;
        }
      } else if (c == 0xF701) {
        if (selected + 1 < total) selected++;
      } else if (c == 0xF700) {
        if (selected > 0) selected--;
      } else if (c == 13 || c == 3) {
        int mapped = sgp_mac_pick_view_index(selected, matches, match_count);
        if (mapped >= 0 && sgp_mac_pick_activate(cwd, sizeof(cwd), &names,
                                                 &name_count, mapped)) {
          done = 1;
        } else {
          query_len = 0;
          query[0] = 0;
          match_count = sgp_mac_pick_refresh_alloc(names, name_count, query,
                                                   &matches);
          selected = 0;
          scroll = 0;
        }
      } else if (c >= 32) {
        NSData *encoded = [chars dataUsingEncoding:NSUTF8StringEncoding];
        if (encoded != nil) {
          const char *bytes = (const char *)[encoded bytes];
          NSUInteger count = [encoded length];
          int changed = 0;
          for (NSUInteger i = 0; i < count &&
               query_len < SGP_MAC_PICK_QUERY_MAX - 1; i++) {
            query[query_len++] = bytes[i];
            changed = 1;
          }
          if (changed) {
            query[query_len] = 0;
            match_count = sgp_mac_pick_refresh(names, name_count, query,
                                               matches);
            selected = match_count > 0 ? 2 : 0;
            scroll = 0;
          }
        }
      }
    }
    [window orderOut:nil];
    [window close];
    [window release];
  }

  if (!cancelled) {
    size_t length = strlen(cwd);
    if ((int64_t)length > capacity) result = -2;
    else {
      memcpy(out, cwd, length);
      result = (int64_t)length;
    }
  } else {
    result = -1;
  }
  free(matches);
  sgp_mac_pick_free(names, name_count);
  return result;
}

int64_t sgp_test_resize(int64_t platform, int64_t width, int64_t height) {
  (void)platform;
  SGPWindow *resize_win = g_top != 0 ? g_top : sgp_first_top();
  if (resize_win == 0 || resize_win->win == nil) return -1;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  @autoreleasepool {
    [resize_win->win setContentSize:NSMakeSize((CGFloat)width, (CGFloat)height)];
  }
  return 0;
}

int64_t sgp_test_click_window(int64_t platform, int64_t window_handle,
                              int64_t x, int64_t y) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window_handle);
  if (handle == 0 || !handle->is_top || handle->win == nil ||
      handle->view == nil) return -1;
  @autoreleasepool {
    NSPoint base = [handle->view convertPoint:NSMakePoint((CGFloat)x, (CGFloat)y)
                                     toView:nil];
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
        location:base modifierFlags:0
        timestamp:[[NSProcessInfo processInfo] systemUptime]
        windowNumber:handle->win.windowNumber context:nil eventNumber:0
        clickCount:1 pressure:1.0];
    if (event == nil) return -1;
    [NSApp postEvent:event atStart:NO];
  }
  return 0;
}

/* --- Native NSAccessibility mapping (UI5) -------------------------------- */
static int sgp_ax_field(const char *packed, size_t total, size_t *pos,
                        char *dst, size_t capacity) {
  if (packed == 0 || pos == 0 || dst == 0 || capacity == 0) return 0;
  size_t out = 0;
  while (*pos < total && packed[*pos] != 0) {
    if (out + 1 < capacity) dst[out++] = packed[*pos];
    (*pos)++;
  }
  dst[out] = 0;
  if (*pos < total && packed[*pos] == 0) (*pos)++;
  return (int)out;
}

int64_t sgp_window_accessible(int64_t platform, int64_t window,
                              const uint8_t *packed, int64_t packed_len) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || packed == 0 || packed_len <= 0) {
    return -1;
  }
  char role[64], label[4096], help[4096];
  size_t pos = 0, total = (size_t)packed_len;
  const char *data = (const char *)packed;
  sgp_ax_field(data, total, &pos, role, sizeof(role));
  sgp_ax_field(data, total, &pos, label, sizeof(label));
  sgp_ax_field(data, total, &pos, help, sizeof(help));
  @autoreleasepool {
    NSString *nsrole = [NSString stringWithUTF8String:role];
    NSString *nslabel = [NSString stringWithUTF8String:label];
    NSString *nshelp = [NSString stringWithUTF8String:help];
    if (nsrole == nil) nsrole = @"";
    if (nslabel == nil) nslabel = @"";
    if (nshelp == nil) nshelp = @"";
    [handle->view sgSetAccessibleRole:nsrole label:nslabel help:nshelp
      state:0 actions:0];
  }
  return 0;
}

int64_t sgp_window_accessible_state(int64_t platform, int64_t window,
                                    int64_t flags, int64_t actions) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  [handle->view sgSetAccessibleState:flags actions:actions];
  return 0;
}

static void sgp_ax_snapshot_view(SGView *view, NSMutableString *out,
                                 int depth) {
  if (view == nil || [view isHidden] || depth > 32) return;
  NSString *role = [view accessibilityRole];
  NSString *subrole = [view accessibilitySubrole];
  if (subrole == nil) subrole = @"";
  NSString *label = [view accessibilityLabel];
  id value = [view accessibilityValue];
  if (value == nil) value = @"";
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  NSArray *actions = [view accessibilityActionNames];
#pragma clang diagnostic pop
  NSMutableString *action_list = [NSMutableString string];
  for (NSUInteger i = 0; i < [actions count]; i++) {
    if (i > 0) [action_list appendString:@","];
    [action_list appendString:(NSString *)[actions objectAtIndex:i]];
  }
  NSRect frame = [view frame];
  [out appendFormat:@"ax role=%@ subrole=%@ label=%@ actions=%@ frame=%.0f,%.0f,%.0f,%.0f value=%@\n",
    role, subrole, label, action_list, frame.origin.x, frame.origin.y,
    frame.size.width, frame.size.height, value];
  NSArray *children = [view accessibilityChildren];
  for (NSUInteger i = 0; i < [children count]; i++) {
    id child = [children objectAtIndex:i];
    if ([child isKindOfClass:[SGView class]]) {
      sgp_ax_snapshot_view((SGView *)child, out, depth + 1);
    }
  }
}

int64_t sgp_test_ax_snapshot(int64_t platform, int64_t window,
                             uint8_t *out, int64_t capacity) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || out == 0 || capacity <= 0) {
    return -1;
  }
  @autoreleasepool {
    NSMutableString *text = [NSMutableString string];
    sgp_ax_snapshot_view(handle->view, text, 0);
    NSData *data = [text dataUsingEncoding:NSUTF8StringEncoding];
    if (data == nil) return -1;
    NSUInteger length = [data length];
    if ((int64_t)length > capacity) return -2;
    if (length > 0) memcpy(out, [data bytes], length);
    return (int64_t)length;
  }
}

static SGView *sgp_ax_find_view(SGView *view, NSString *label, int depth) {
  if (view == nil || [view isHidden] || depth > 32) return nil;
  if ([[view accessibilityLabel] isEqualToString:label]) return view;
  NSArray *children = [view accessibilityChildren];
  for (NSUInteger i = 0; i < [children count]; i++) {
    id child = [children objectAtIndex:i];
    if (![child isKindOfClass:[SGView class]]) continue;
    SGView *found = sgp_ax_find_view((SGView *)child, label, depth + 1);
    if (found != nil) return found;
  }
  return nil;
}

int64_t sgp_test_ax_press(int64_t platform, int64_t window,
                          const uint8_t *label, int64_t label_len) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || label == 0 || label_len < 0) {
    return -1;
  }
  @autoreleasepool {
    NSString *target = sgp_nsstring((const char *)label, label_len);
    if (target == nil) return -1;
    SGView *view = sgp_ax_find_view(handle->view, target, 0);
    if (view == nil) { [target release]; return -1; }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSArray *actions = [view accessibilityActionNames];
#pragma clang diagnostic pop
    BOOL supported = [actions containsObject:NSAccessibilityPressAction];
    if (!supported) { [target release]; return -1; }
    BOOL pressed = [view accessibilityPerformPress];
    if (!pressed) { [target release]; return -1; }
    [target release];
  }
  return 0;
}

int64_t sgp_window_accessible_text(int64_t platform, int64_t window,
                                   const uint8_t *text, int64_t length,
                                   int64_t caret) {
  (void)platform; (void)caret;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || length < 0 ||
      (length > 0 && text == 0)) return -1;
  @autoreleasepool {
    NSString *value = length == 0 ? @"" :
      sgp_nsstring((const char *)text, length);
    if (value == nil) return -1;
    [handle->view sgSetAccessibleValue:value];
    if (length > 0) [value release];
  }
  return 0;
}

int64_t sgp_event_ime_text(int64_t platform, uint8_t *out, int64_t capacity) {
  (void)platform;
  int64_t length = (int64_t)strlen(g_ime_last_text);
  if (length >= capacity) return -2;
  if (length > 0) memcpy(out, g_ime_last_text, (size_t)length);
  if (capacity > 0) out[length] = 0;
  return length;
}

int64_t sgp_event_ime_cursor(int64_t platform) {
  (void)platform;
  return (int64_t)g_ime_last_cursor;
}

int64_t sgp_test_ime_mark(int64_t platform, int64_t window,
                          const uint8_t *text, int64_t text_len,
                          int64_t selected_location) {
  (void)platform; (void)window;
  SGPWindow *target = g_focused != 0 ? g_focused : g_top;
  if (target == 0 || target->view == nil) return -1;
  @autoreleasepool {
    NSString *string = text_len == 0 ? @"" :
      sgp_nsstring((const char *)text, text_len);
    if (string == nil) return -1;
    [target->view setMarkedText:string
      selectedRange:NSMakeRange((NSUInteger)selected_location, 0)
      replacementRange:NSMakeRange(NSNotFound, 0)];
    if (text_len > 0) [string release];
  }
  return 0;
}

/* --- Bounded PTY terminal sessions for the UI6 terminal platform-view --- */
#define SGP_MAC_TERM_CAPACITY 32

typedef struct SGPMacTerminal {
  int fd;
  pid_t pid;
  uint64_t generation;
  unsigned char pending[4];
  int pending_length;
  int exit_code;
  int active;
} SGPMacTerminal;

static SGPMacTerminal g_sgp_mac_terminals[SGP_MAC_TERM_CAPACITY];

static uint64_t sgp_mac_term_now_ms(void) {
  struct timespec value;
  if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) return 0;
  return (uint64_t)value.tv_sec * 1000u + (uint64_t)value.tv_nsec / 1000000u;
}

static SGPMacTerminal *sgp_mac_term_lookup(int64_t session) {
  if (session <= 0) return 0;
  int slot = (int)(session & 255) - 1;
  uint64_t generation = (uint64_t)session >> 8;
  if (slot < 0 || slot >= SGP_MAC_TERM_CAPACITY) return 0;
  SGPMacTerminal *terminal = &g_sgp_mac_terminals[slot];
  if (!terminal->active || terminal->generation != generation) return 0;
  return terminal;
}

static int sgp_mac_term_utf8_prefix(const unsigned char *data, int length,
    int *complete_length) {
  int offset = 0;
  while (offset < length) {
    unsigned char first = data[offset];
    int width = first < 0x80 ? 1 :
      (first >= 0xc2 && first <= 0xdf) ? 2 :
      (first >= 0xe0 && first <= 0xef) ? 3 :
      (first >= 0xf0 && first <= 0xf4) ? 4 : 0;
    if (width == 0) return 0;
    if (offset + width > length) break;
    for (int index = 1; index < width; index++) {
      if ((data[offset + index] & 0xc0) != 0x80) return 0;
    }
    if (width == 3 && first == 0xe0 && data[offset + 1] < 0xa0) return 0;
    if (width == 3 && first == 0xed && data[offset + 1] >= 0xa0) return 0;
    if (width == 4 && first == 0xf0 && data[offset + 1] < 0x90) return 0;
    if (width == 4 && first == 0xf4 && data[offset + 1] >= 0x90) return 0;
    offset += width;
  }
  *complete_length = offset;
  return 1;
}

static int sgp_mac_term_shell_split(const char *arguments, char *copy,
    size_t copy_size, char **argv, int max_args) {
  if (copy_size == 0 || max_args < 2) return -1;
  const char *source = arguments ? arguments : "";
  if (strlen(source) + 1 > copy_size) return -1;
  memcpy(copy, source, strlen(source) + 1);
  int argc = 0;
  char *readp = copy;
  char *writep = copy;
  while (*readp != 0) {
    while (*readp == ' ' || *readp == '\t' || *readp == '\r' ||
           *readp == '\n') readp++;
    if (*readp == 0) break;
    if (argc + 1 >= max_args) return -1;
    argv[argc++] = writep;
    char quote = 0;
    while (*readp != 0) {
      char c = *readp++;
      if (quote != 0) {
        if (c == quote) {
          quote = 0;
        } else if (c == '\\' && quote == '"' && *readp != 0) {
          *writep++ = *readp++;
        } else {
          *writep++ = c;
        }
      } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        break;
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '\\' && *readp != 0) {
        *writep++ = *readp++;
      } else {
        *writep++ = c;
      }
    }
    *writep++ = 0;
  }
  if (argc >= max_args) return -1;
  argv[argc] = 0;
  return argc;
}

static int sgp_mac_term_cstr_length(const uint8_t *text, int limit) {
  if (text == 0) return 0;
  int length = 0;
  while (length < limit && text[length] != 0) length++;
  return length < limit ? length : -1;
}

static int64_t sgp_terminal_start_impl(const uint8_t *program_utf8,
    const uint8_t *arguments_utf8, const uint8_t *directory_utf8,
    int64_t columns_value, int64_t rows_value, const char *control,
    int64_t capabilities) {
  int program_length = sgp_mac_term_cstr_length(program_utf8, 32768);
  int arguments_length = sgp_mac_term_cstr_length(arguments_utf8, 32768);
  int directory_length = sgp_mac_term_cstr_length(directory_utf8, 32768);
  int columns = (int)columns_value;
  int rows = (int)rows_value;
  if (program_length <= 0 || arguments_length < 0 || directory_length < 0 ||
      columns < 2 || columns > 500 || rows < 1 || rows > 200) return -1;
  int slot = -1;
  for (int index = 0; index < SGP_MAC_TERM_CAPACITY; index++) {
    if (!g_sgp_mac_terminals[index].active) { slot = index; break; }
  }
  if (slot < 0) return -2;
  char *argument_copy = (char *)malloc((size_t)arguments_length + 1);
  if (argument_copy == 0) return -4;
  char *argv[65];
  int argc = sgp_mac_term_shell_split((const char *)arguments_utf8,
    argument_copy, (size_t)arguments_length + 1, argv + 1, 64);
  if (argc < 0) { free(argument_copy); return -4; }
  argv[0] = (char *)program_utf8;
  argv[argc + 1] = 0;
  struct winsize winsize;
  memset(&winsize, 0, sizeof(winsize));
  winsize.ws_row = (unsigned short)rows;
  winsize.ws_col = (unsigned short)columns;
  int master = -1;
  pid_t pid = forkpty(&master, 0, 0, &winsize);
  if (pid < 0) { free(argument_copy); return -5; }
  if (pid == 0) {
    if (control != 0 && sgp_sandbox_confine(directory_utf8,
          (const uint8_t *)control, program_utf8, capabilities) != 0) {
      _exit(125);
    }
    if (directory_length > 0 &&
        chdir((const char *)directory_utf8) != 0) _exit(126);
    setenv("TERM", "xterm-256color", 1);
    execvp((const char *)program_utf8, argv);
    _exit(127);
  }
  free(argument_copy);
  int flags = fcntl(master, F_GETFL, 0);
  if (flags >= 0) fcntl(master, F_SETFL, flags | O_NONBLOCK);
  SGPMacTerminal *terminal = &g_sgp_mac_terminals[slot];
  uint64_t generation = terminal->generation + 1;
  if (generation == 0 || generation > (uint64_t)(INT64_MAX >> 8))
    generation = 1;
  terminal->generation = generation;
  terminal->fd = master;
  terminal->pid = pid;
  terminal->pending_length = 0;
  terminal->exit_code = -1;
  terminal->active = 1;
  return (int64_t)((generation << 8) | (uint64_t)(slot + 1));
}

int64_t sgp_terminal_start(const uint8_t *program_utf8,
    const uint8_t *arguments_utf8, const uint8_t *directory_utf8,
    int64_t columns_value, int64_t rows_value) {
  return sgp_terminal_start_impl(program_utf8, arguments_utf8, directory_utf8,
    columns_value, rows_value, 0, 0);
}

int64_t sgp_terminal_start_confined(const uint8_t *program_utf8,
    const uint8_t *arguments_utf8, const uint8_t *directory_utf8,
    int64_t columns_value, int64_t rows_value, const uint8_t *policy_utf8) {
  if (policy_utf8 == 0) return -1;
  const char *policy = (const char *)policy_utf8;
  const char *newline = strchr(policy, '\n');
  if (newline == 0) return -1;
  size_t control_len = (size_t)(newline - policy);
  char *control = (char *)malloc(control_len + 1);
  if (control == 0) return -4;
  memcpy(control, policy, control_len);
  control[control_len] = 0;
  int64_t capabilities = strtoll(newline + 1, 0, 10);
  int64_t handle = sgp_terminal_start_impl(program_utf8, arguments_utf8,
    directory_utf8, columns_value, rows_value, control, capabilities);
  free(control);
  return handle;
}

int64_t sgp_terminal_resize(int64_t session, int64_t columns_value,
    int64_t rows_value) {
  SGPMacTerminal *terminal = sgp_mac_term_lookup(session);
  int columns = (int)columns_value;
  int rows = (int)rows_value;
  if (terminal == 0 || columns < 2 || columns > 500 || rows < 1 || rows > 200)
    return -1;
  struct winsize winsize;
  memset(&winsize, 0, sizeof(winsize));
  winsize.ws_row = (unsigned short)rows;
  winsize.ws_col = (unsigned short)columns;
  if (ioctl(terminal->fd, TIOCSWINSZ, &winsize) != 0) return -2;
  kill(terminal->pid, SIGWINCH);
  return 0;
}

int64_t sgp_terminal_write(int64_t session, const uint8_t *data,
    int64_t length_value) {
  SGPMacTerminal *terminal = sgp_mac_term_lookup(session);
  if (terminal == 0 || length_value < 0 ||
      (length_value > 0 && data == 0)) return -1;
  int length = (int)length_value;
  int offset = 0;
  while (offset < length) {
    ssize_t written = write(terminal->fd, data + offset,
      (size_t)(length - offset));
    if (written < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        struct pollfd pfd;
        pfd.fd = terminal->fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        if (poll(&pfd, 1, 100) <= 0) return -2;
        continue;
      }
      return -2;
    }
    if (written == 0) return -2;
    offset += (int)written;
  }
  return offset;
}

int64_t sgp_terminal_read(int64_t session, uint8_t *output,
    int64_t capacity_value, int64_t timeout_value) {
  SGPMacTerminal *terminal = sgp_mac_term_lookup(session);
  if (terminal == 0 || output == 0 || capacity_value < 8 ||
      capacity_value > 65536 || timeout_value < 0 ||
      timeout_value > 600000) return -1;
  int capacity = (int)capacity_value;
  int timeout_ms = (int)timeout_value;
  uint64_t deadline = sgp_mac_term_now_ms() + (uint64_t)timeout_ms;
  unsigned char *combined = (unsigned char *)malloc((size_t)capacity + 4);
  if (combined == 0) return -3;
  int result = 0;
  for (;;) {
    int total = terminal->pending_length;
    memcpy(combined, terminal->pending, (size_t)total);
    struct pollfd pfd;
    pfd.fd = terminal->fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    uint64_t now = sgp_mac_term_now_ms();
    int remaining = now >= deadline ? 0 : (int)(deadline - now);
    int ready = poll(&pfd, 1, remaining);
    if (ready < 0) {
      if (errno == EINTR) continue;
      result = -2;
      break;
    }
    if (ready == 0) {
      result = 0;
      break;
    }
    ssize_t received = read(terminal->fd, combined + total,
      (size_t)(capacity - total));
    if (received < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
      result = -2;
      break;
    }
    if (received == 0) {
      result = terminal->pending_length == 0 ? 0 : -3;
      break;
    }
    total += (int)received;
    int complete = 0;
    if (!sgp_mac_term_utf8_prefix(combined, total, &complete)) {
      terminal->pending_length = 0;
      result = -4;
      break;
    }
    int pending = total - complete;
    if (pending > 3) {
      terminal->pending_length = 0;
      result = -4;
      break;
    }
    if (pending > 0) memcpy(terminal->pending, combined + complete,
      (size_t)pending);
    terminal->pending_length = pending;
    if (complete > 0) {
      memcpy(output, combined, (size_t)complete);
      result = complete;
      break;
    }
    if (sgp_mac_term_now_ms() >= deadline) {
      result = 0;
      break;
    }
  }
  free(combined);
  return result;
}

int64_t sgp_terminal_status(int64_t session) {
  SGPMacTerminal *terminal = sgp_mac_term_lookup(session);
  if (terminal == 0) return -2;
  if (terminal->exit_code >= 0) return terminal->exit_code;
  int status = 0;
  pid_t waited = waitpid(terminal->pid, &status, WNOHANG);
  if (waited == 0) return -1;
  if (waited < 0) return terminal->exit_code >= 0 ? terminal->exit_code : -2;
  int code = 0;
  if (WIFEXITED(status)) code = WEXITSTATUS(status);
  else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
  else code = status;
  terminal->exit_code = code;
  return code;
}

int64_t sgp_terminal_close(int64_t session, int64_t terminate) {
  SGPMacTerminal *terminal = sgp_mac_term_lookup(session);
  if (terminal == 0) return -1;
  if (terminal->exit_code < 0) {
    if (terminate) kill(-terminal->pid, SIGKILL);
    else kill(-terminal->pid, SIGHUP);
    int status = 0;
    pid_t waited = waitpid(terminal->pid, &status, 0);
    if (waited < 0 && errno == EINTR) waitpid(terminal->pid, &status, 0);
  }
  if (terminal->fd >= 0) close(terminal->fd);
  terminal->fd = -1;
  terminal->pid = 0;
  terminal->pending_length = 0;
  terminal->exit_code = -1;
  terminal->active = 0;
  return 0;
}

int64_t sgp_sandbox_confine(const uint8_t *root_utf8,
    const uint8_t *control_utf8, const uint8_t *program_utf8,
    int64_t capabilities) {
  if (root_utf8 == 0 || control_utf8 == 0 || program_utf8 == 0) return -1;
  char root_buf[4096], control_buf[4096], program_buf[4096];
  const char *root = realpath((const char *)root_utf8, root_buf);
  if (root == 0) root = (const char *)root_utf8;
  const char *control = realpath((const char *)control_utf8, control_buf);
  if (control == 0) control = (const char *)control_utf8;
  const char *program = realpath((const char *)program_utf8, program_buf);
  if (program == 0) program = (const char *)program_utf8;
  char profile[16384];
  int used = snprintf(profile, sizeof(profile),
    "(version 1)(deny default)(allow process*)(allow sysctl-read)"
    "(allow mach-lookup)(allow file-read-metadata)(allow system*)"
    "(allow ipc-posix*)(allow signal (target self))"
    "(allow file-read* (subpath \"/usr\") (subpath \"/System\")"
    " (subpath \"/Library\") (subpath \"/bin\") (subpath \"/sbin\")"
    " (subpath \"/dev\") (subpath \"/private/etc\") (literal \"%s\"))"
    "(allow file-read* file-write* (subpath \"%s\") (literal \"/dev/null\"))",
    program, control);
  if (used <= 0 || used >= (int)sizeof(profile)) return -2;
  if ((capabilities & 1) != 0) {
    int n = snprintf(profile + used, sizeof(profile) - (size_t)used,
      "(allow file-read* (subpath \"%s\"))", root);
    if (n <= 0 || used + n >= (int)sizeof(profile)) return -2;
    used += n;
  }
  if ((capabilities & 2) != 0) {
    int n = snprintf(profile + used, sizeof(profile) - (size_t)used,
      "(allow file-read* file-write* (subpath \"%s\"))", root);
    if (n <= 0 || used + n >= (int)sizeof(profile)) return -2;
    used += n;
  }
  char *error = 0;
  int rc = sandbox_init(profile, 0, &error);
  if (error != 0) sandbox_free_error(error);
  return rc == 0 ? 0 : -3;
}

int64_t sgp_path_lstat_kind(const uint8_t *path_utf8) {
  if (path_utf8 == 0 || path_utf8[0] == 0) return -2;
  struct stat info;
  if (lstat((const char *)path_utf8, &info) != 0) {
    if (errno == ENOENT || errno == ENOTDIR) return -1;
    return -2;
  }
  if (S_ISLNK(info.st_mode)) return 2;
  if (S_ISDIR(info.st_mode)) return 1;
  if (S_ISREG(info.st_mode)) return 0;
  return 3;
}

int64_t sgp_path_delete_allowed(const uint8_t *path_utf8) {
  if (path_utf8 == 0 || path_utf8[0] == 0) return -1;
  struct stat info;
  if (lstat((const char *)path_utf8, &info) != 0) {
    if (errno == ENOENT || errno == ENOTDIR) return 1;
    return -1;
  }
  char parent[4096];
  size_t length = strlen((const char *)path_utf8);
  if (length + 1 > sizeof(parent)) return -1;
  memcpy(parent, path_utf8, length + 1);
  char *slash = strrchr(parent, '/');
  if (slash == 0) {
    strcpy(parent, ".");
  } else if (slash == parent) {
    parent[1] = 0;
  } else {
    *slash = 0;
  }
  if (access(parent, W_OK | X_OK) != 0) return 0;
  if (S_ISDIR(info.st_mode) && access((const char *)path_utf8, W_OK | X_OK) != 0)
    return 0;
  return 1;
}

int64_t sgp_test_accessibility_notifications(int64_t platform, int64_t window) {
  (void)platform;
  (void)window;
  return g_ax_notification_count;
}

typedef struct SGPAAXProbeState {
  int notified;
  int matched;
} SGPAAXProbeState;

static void sgp_ax_probe_callback(AXObserverRef observer,
    AXUIElementRef element, CFStringRef notification, void *refcon) {
  (void)observer; (void)element;
  SGPAAXProbeState *state = (SGPAAXProbeState *)refcon;
  state->notified = 1;
  if (CFStringCompare(notification, kAXValueChangedNotification, 0) ==
      kCFCompareEqualTo) {
    state->matched = 1;
  }
}

static AXUIElementRef sgp_ax_find_label(AXUIElementRef element,
    NSString *label, int depth) {
  if (element == 0 || label == nil || depth > 12) return 0;
  CFTypeRef value = 0;
  if (AXUIElementCopyAttributeValue(element, kAXDescriptionAttribute,
        &value) == kAXErrorSuccess && value != 0) {
    int match = CFGetTypeID(value) == CFStringGetTypeID() &&
      [(NSString *)value isEqualToString:label];
    CFRelease(value);
    if (match) return (AXUIElementRef)CFRetain(element);
  }
  value = 0;
  if (AXUIElementCopyAttributeValue(element, kAXTitleAttribute, &value) ==
      kAXErrorSuccess && value != 0) {
    int match = CFGetTypeID(value) == CFStringGetTypeID() &&
      [(NSString *)value isEqualToString:label];
    CFRelease(value);
    if (match) return (AXUIElementRef)CFRetain(element);
  }
  CFTypeRef children = 0;
  if (AXUIElementCopyAttributeValue(element, kAXChildrenAttribute,
        &children) != kAXErrorSuccess || children == 0) return 0;
  AXUIElementRef found = 0;
  if (CFGetTypeID(children) == CFArrayGetTypeID()) {
    CFIndex count = CFArrayGetCount((CFArrayRef)children);
    if (count > 512) count = 512;
    for (CFIndex i = 0; i < count && found == 0; ++i) {
      AXUIElementRef child = (AXUIElementRef)CFArrayGetValueAtIndex(
        (CFArrayRef)children, i);
      found = sgp_ax_find_label(child, label, depth + 1);
    }
  }
  CFRelease(children);
  return found;
}

int64_t sgp_ax_observer_probe(int64_t pid, const uint8_t *label_utf8,
    int64_t timeout_ms) {
  if (pid <= 0 || label_utf8 == 0 || timeout_ms < 100) return -1;
  if (!AXIsProcessTrusted()) return -2;
  @autoreleasepool {
    NSString *label = [NSString stringWithUTF8String:(const char *)label_utf8];
    if (label == nil) return -1;
    AXUIElementRef app = AXUIElementCreateApplication((pid_t)pid);
    if (app == 0) return -3;
    AXUIElementRef target = sgp_ax_find_label(app, label, 0);
    CFRelease(app);
    if (target == 0) return -3;
    AXObserverRef observer = 0;
    if (AXObserverCreate((pid_t)pid, sgp_ax_probe_callback, &observer) !=
        kAXErrorSuccess || observer == 0) {
      CFRelease(target);
      return -4;
    }
    SGPAAXProbeState state = {0, 0};
    if (AXObserverAddNotification(observer, target,
          kAXValueChangedNotification, &state) != kAXErrorSuccess) {
      CFRelease(observer);
      CFRelease(target);
      return -5;
    }
    CFRunLoopSourceRef source = AXObserverGetRunLoopSource(observer);
    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    AXError set_error = AXUIElementSetAttributeValue(target, kAXValueAttribute,
      CFSTR("ax-external"));
    CFAbsoluteTime deadline = CFAbsoluteTimeGetCurrent() +
      (double)timeout_ms / 1000.0;
    while (!state.matched && CFAbsoluteTimeGetCurrent() < deadline) {
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
    }
    int value_ok = 0;
    CFTypeRef current = 0;
    if (AXUIElementCopyAttributeValue(target, kAXValueAttribute, &current) ==
        kAXErrorSuccess && current != 0) {
      value_ok = CFGetTypeID(current) == CFStringGetTypeID() &&
        [(NSString *)current isEqualToString:@"ax-external"];
      CFRelease(current);
    }
    CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    AXObserverRemoveNotification(observer, target, kAXValueChangedNotification);
    CFRelease(observer);
    CFRelease(target);
    if (set_error != kAXErrorSuccess) return -6;
    if (!state.matched) return -7;
    if (!value_ok) return -8;
    return 0;
  }
}

int64_t sgp_test_run_external_ax_probe(const uint8_t *probe_path_utf8,
    const uint8_t *label_utf8, int64_t timeout_ms) {
  if (probe_path_utf8 == 0 || label_utf8 == 0 || timeout_ms < 100) return -1;
  if (!AXIsProcessTrusted()) return -2;
  char pid_text[32];
  char timeout_text[32];
  snprintf(pid_text, sizeof(pid_text), "%d", (int)getpid());
  snprintf(timeout_text, sizeof(timeout_text), "%lld", (long long)timeout_ms);
  char *argv[5];
  argv[0] = (char *)probe_path_utf8;
  argv[1] = pid_text;
  argv[2] = (char *)label_utf8;
  argv[3] = timeout_text;
  argv[4] = 0;
  pid_t child = fork();
  if (child < 0) return -2;
  if (child == 0) {
    execv((const char *)probe_path_utf8, argv);
    _exit(127);
  }
  int status = 0;
  CFAbsoluteTime deadline = CFAbsoluteTimeGetCurrent() +
    (double)(timeout_ms + 3000) / 1000.0;
  for (;;) {
    pid_t waited = waitpid(child, &status, WNOHANG);
    if (waited == child) break;
    if (waited < 0) return -3;
    if (CFAbsoluteTimeGetCurrent() > deadline) {
      kill(child, SIGKILL);
      waitpid(child, &status, 0);
      return -4;
    }
    [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
      beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
  }
  if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
  return -5;
}
