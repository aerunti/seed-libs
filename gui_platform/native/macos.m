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
static NSString *const SGP_AXFontBoldAttribute = @"AXFontBold";
static NSString *const SGP_AXFontItalicAttribute = @"AXFontItalic";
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
  NSString *_sgAccessLanguage;
  NSString *_sgAccessValue;
  NSArray *_sgAccessStyles;
  NSMutableArray *_sgAccessItems;
  NSIndexSet *_sgAccessSelection;
  int _sgAccessSelectedIndex;
  NSRange _sgAccessSelectedRange;
  NSRange _sgAccessSelectedRanges[4];
  int _sgAccessSelectedRangeCount;
  int64_t _sgAccessState;
  int64_t _sgAccessActions;
}
- (void)sgSetBackground:(int64_t)rgb;
- (void)sgClear;
- (void)sgAddText:(const char *)utf8 length:(int64_t)length
                x:(CGFloat)x y:(CGFloat)y;
- (void)sgAddTextColor:(const char *)utf8 length:(int64_t)length
                     x:(CGFloat)x y:(CGFloat)y rgb:(int64_t)rgb;
- (void)sgAddTextRun:(const char *)utf8 length:(int64_t)length
                     x:(CGFloat)x y:(CGFloat)y rgb:(int64_t)rgb
                  family:(const char *)family size:(int)size
                  weight:(int)weight flags:(int)flags;
- (void)sgAddRectX:(CGFloat)x y:(CGFloat)y width:(CGFloat)width
            height:(CGFloat)height rgb:(int64_t)rgb;
- (void)sgSetAccessibleRole:(NSString *)role label:(NSString *)label
                       help:(NSString *)help state:(int64_t)state
                    actions:(int64_t)actions;
- (void)sgSetAccessibleState:(int64_t)state actions:(int64_t)actions;
- (void)sgSetAccessibleLanguage:(NSString *)language;
- (void)sgSetAccessibleLabel:(NSString *)label;
- (void)sgSetAccessibleValue:(NSString *)value;
- (void)sgSetAccessibleStyles:(NSArray *)styles;
- (void)sgSetAccessibleItems:(const char *)packed length:(int64_t)length;
- (NSArray *)accessibilityRows;
- (NSInteger)accessibilityRowCount;
- (NSArray *)accessibilitySelectedChildren;
- (NSInteger)sgAccessSelectedIndex;
- (void)setFrame:(NSRect)frame;
- (NSRange)sgAccessClampedRange:(NSRange)range;
- (void)sgSetAccessibleSelection:(NSRange)range;
- (void)setAccessibilitySelectedTextRanges:(NSArray *)ranges;
- (NSRange)sgStyleRangeForIndex:(NSUInteger)index;
- (NSAttributedString *)accessibilityAttributedStringForRange:(NSRange)range;
- (NSAttributedString *)sgStyledAttributedStringForRange:(NSRange)range;
- (CGFloat)sgLineHeightForRange:(NSRange)range;
- (NSRange)sgHitInLine:(NSString *)value start:(NSUInteger)line_start
                   end:(NSUInteger)line_end originX:(CGFloat)origin_x
                localX:(CGFloat)local_x;
- (NSRange)accessibilityStyleRangeForIndex:(NSInteger)index;
- (NSInteger)accessibilityNumberOfCharacters;
- (NSRange)accessibilitySelectedTextRange;
- (void)setAccessibilitySelectedTextRange:(NSRange)range;
- (NSString *)accessibilitySelectedText;
- (NSArray *)accessibilitySelectedTextRanges;
- (NSString *)accessibilityStringForRange:(NSRange)range;
- (NSRange)accessibilityRangeForIndex:(NSInteger)index;
- (NSRange)accessibilityVisibleCharacterRange;
- (NSInteger)accessibilityLineForIndex:(NSInteger)index;
- (NSRange)accessibilityRangeForLine:(NSInteger)line;
- (NSRect)accessibilityBoundsForRange:(NSRange)range;
- (NSRect)accessibilityFrameForRange:(NSRange)range;
- (NSData *)accessibilityRTFForRange:(NSRange)range;
- (NSRange)accessibilityRangeForPosition:(NSPoint)point;
- (NSInteger)accessibilityInsertionPointLineNumber;
- (void)setAccessibilityValue:(id)value;
- (BOOL)accessibilityEnabled;
- (BOOL)accessibilityFocused;
- (void)setAccessibilityFocused:(BOOL)focused;
- (BOOL)sgRequestAccessibilityFocus;
- (id)accessibilityFocusedUIElement;
- (id)accessibilityWindow;
- (NSString *)accessibilityRoleDescription;
- (NSString *)accessibilityLanguage;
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
static int sgp_ax_utf16_offset_for_codepoints(NSString *text,
    int codepoints, NSUInteger *out);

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
static int64_t g_ax_focus_window;
static int g_ax_focus_pending;
typedef struct SGPAXPressEvent {
  int64_t window;
  int64_t item;
} SGPAXPressEvent;
static SGPAXPressEvent g_ax_press_events[16];
static int g_ax_press_head;
static int g_ax_press_count;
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

static NSMutableDictionary *g_sgp_font_cache = nil;

static NSFont *sgp_font_for_run(NSString *family, int size, int weight,
                                int italic) {
  if (size < 1) size = 12;
  if (weight < 1) weight = 400;
  NSString *cache_key = [NSString stringWithFormat:@"%@@%d/%d/%d",
    family != nil ? family : @"", size, weight, italic ? 1 : 0];
  if (g_sgp_font_cache != nil) {
    NSFont *cached = [g_sgp_font_cache objectForKey:cache_key];
    if (cached != nil) return cached;
  }
  NSFont *font = nil;
  if (family != nil && [family length] > 0) {
    if ([family isEqualToString:@"monospace"]) {
      font = [NSFont monospacedSystemFontOfSize:(CGFloat)size
        weight:(weight >= 600 ? NSFontWeightBold : NSFontWeightRegular)];
      if (font == nil) font = [NSFont fontWithName:@"Menlo"
        size:(CGFloat)size];
      if (font == nil)
        font = [NSFont userFixedPitchFontOfSize:(CGFloat)size];
    } else if ([family isEqualToString:@"sans"] ||
               [family isEqualToString:@"sans-serif"]) {
      font = [NSFont systemFontOfSize:(CGFloat)size
        weight:(weight >= 600 ? NSFontWeightBold : NSFontWeightRegular)];
    } else {
      font = [NSFont fontWithName:family size:(CGFloat)size];
      if (font == nil)
        font = [NSFont systemFontOfSize:(CGFloat)size
          weight:(weight >= 600 ? NSFontWeightBold : NSFontWeightRegular)];
    }
  }
  if (font == nil)
    font = [NSFont systemFontOfSize:(CGFloat)size
      weight:(weight >= 600 ? NSFontWeightBold : NSFontWeightRegular)];
  if (font == nil) font = [NSFont fontWithName:@"Helvetica" size:(CGFloat)size];
  NSFontDescriptor *descriptor = [font fontDescriptor];
  NSFontSymbolicTraits traits = [descriptor symbolicTraits];
  NSFontSymbolicTraits wanted = traits;
  if (weight >= 600) wanted |= NSFontBoldTrait;
  if (italic) wanted |= NSFontItalicTrait;
  if (wanted != traits) {
    NSFontDescriptor *styled = [descriptor
      fontDescriptorWithSymbolicTraits:wanted];
    if (styled != nil) {
      NSFont *candidate = [NSFont fontWithDescriptor:styled
        size:(CGFloat)size];
      if (candidate != nil) font = candidate;
    }
  }
  if (italic && ([[font fontDescriptor] symbolicTraits] & NSFontItalicTrait) == 0) {
    NSFont *fallback = [[NSFontManager sharedFontManager]
      convertFont:font toHaveTrait:NSItalicFontMask];
    if (fallback != nil) font = fallback;
  }
  if (font != nil) {
    if (g_sgp_font_cache == nil)
      g_sgp_font_cache = [[NSMutableDictionary alloc] init];
    [g_sgp_font_cache setObject:font forKey:cache_key];
  }
  return font;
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

static NSDictionary *sgp_ax_font_attributes(NSString *family, double size,
    int weight, NSString *style, int color, int background) {
  if (family == nil) family = @"";
  BOOL bold = weight >= 600;
  BOOL italic = style != nil &&
    ([style rangeOfString:@"italic"].location != NSNotFound ||
     [style rangeOfString:@"oblique"].location != NSNotFound);
  BOOL underline = style != nil &&
    [style rangeOfString:@"underline"].location != NSNotFound;
  BOOL strikethrough = style != nil &&
    [style rangeOfString:@"strikethrough"].location != NSNotFound;
  BOOL superscript = style != nil &&
    [style rangeOfString:@"superscript"].location != NSNotFound;
  BOOL subscript = style != nil &&
    [style rangeOfString:@"subscript"].location != NSNotFound;
  NSDictionary *font = [NSDictionary dictionaryWithObjectsAndKeys:
    family, NSAccessibilityFontNameKey,
    family, NSAccessibilityFontFamilyKey,
    family, NSAccessibilityVisibleNameKey,
    [NSNumber numberWithDouble:size], NSAccessibilityFontSizeKey, nil];
  NSMutableDictionary *attributes = [NSMutableDictionary dictionary];
  [attributes setObject:font forKey:NSAccessibilityFontTextAttribute];
  [attributes setObject:[NSNumber numberWithBool:bold]
    forKey:SGP_AXFontBoldAttribute];
  [attributes setObject:[NSNumber numberWithBool:italic]
    forKey:SGP_AXFontItalicAttribute];
  [attributes setObject:[NSNumber numberWithInt:underline ? 1 : 0]
    forKey:NSAccessibilityUnderlineTextAttribute];
  [attributes setObject:[NSNumber numberWithBool:strikethrough]
    forKey:NSAccessibilityStrikethroughTextAttribute];
  int vertical = superscript ? 1 : (subscript ? -1 : 0);
  [attributes setObject:[NSNumber numberWithInt:vertical]
    forKey:NSAccessibilitySuperscriptTextAttribute];
  if (color >= 0) {
    [attributes setObject:sgp_color_from_rgb(color)
      forKey:NSAccessibilityForegroundColorTextAttribute];
  }
  if (background >= 0) {
    [attributes setObject:sgp_color_from_rgb(background)
      forKey:NSAccessibilityBackgroundColorTextAttribute];
  }
  return attributes;
}

static int sgp_ax_style_effective_size(NSDictionary *style) {
  int size = style != nil && [style objectForKey:@"size"] != nil ?
    [[style objectForKey:@"size"] intValue] : 12;
  NSString *style_name = style != nil ? [style objectForKey:@"style"] : nil;
  if (style_name != nil &&
      ([style_name rangeOfString:@"superscript"].location != NSNotFound ||
       [style_name rangeOfString:@"subscript"].location != NSNotFound)) {
    size = size * 2 / 3;
    if (size < 8) size = 8;
  }
  return size;
}

static NSFont *sgp_ax_real_font(NSString *family, double size, int weight,
    NSString *style) {
  if (size <= 0.0) size = 12.0;
  NSFont *font = nil;
  if (family != nil && [family length] > 0) {
    font = [NSFont fontWithName:family size:(CGFloat)size];
  }
  if (font == nil && family != nil && [family length] > 0) {
    font = [[NSFontManager sharedFontManager] fontWithFamily:family
      traits:0 weight:5 size:(CGFloat)size];
  }
  if (font == nil) font = [NSFont systemFontOfSize:(CGFloat)size];
  NSFontManager *manager = [NSFontManager sharedFontManager];
  if (weight >= 600) {
    font = [manager convertFont:font toHaveTrait:NSFontBoldTrait];
  }
  if (style != nil &&
      ([style rangeOfString:@"italic"].location != NSNotFound ||
       [style rangeOfString:@"oblique"].location != NSNotFound)) {
    font = [manager convertFont:font toHaveTrait:NSFontItalicTrait];
  }
  return font;
}

static NSArray *sgp_ax_logical_lines(NSArray *lines) {
  if (lines == nil) return nil;
  NSMutableArray *logical = [NSMutableArray array];
  BOOL have_previous = NO;
  CGFloat last_y = 0.0;
  CGFloat last_x = 0.0;
  for (NSUInteger i = 0; i < [lines count]; i++) {
    NSDictionary *info = [lines objectAtIndex:i];
    CGFloat x = [info objectForKey:@"x"] != nil ?
      [[info objectForKey:@"x"] doubleValue] : 4.0;
    CGFloat y = [info objectForKey:@"y"] != nil ?
      [[info objectForKey:@"y"] doubleValue] : 4.0;
    if (!have_previous || y != last_y || x <= last_x) {
      [logical addObject:info];
      have_previous = YES;
    }
    last_y = y;
    last_x = x;
  }
  return logical;
}

static NSRange sgp_ax_hit_in_line(NSString *value, NSUInteger line_start,
    NSUInteger line_end, CGFloat origin_x, CGFloat local_x) {
  if (line_end <= line_start) return NSMakeRange(line_start, 0);
  if (local_x <= origin_x) {
    NSRange first = [value rangeOfComposedCharacterSequenceAtIndex:line_start];
    if (NSMaxRange(first) > line_end) first.length = line_end - line_start;
    return first;
  }
  NSFont *font = [NSFont systemFontOfSize:12];
  NSDictionary *attrs = [NSDictionary dictionaryWithObject:font
    forKey:NSFontAttributeName];
  NSUInteger i = line_start;
  while (i < line_end) {
    NSRange composed = [value rangeOfComposedCharacterSequenceAtIndex:i];
    NSUInteger end = NSMaxRange(composed);
    if (end > line_end) end = line_end;
    NSString *prefix = [value substringWithRange:
      NSMakeRange(line_start, end - line_start)];
    CGFloat width = [prefix sizeWithAttributes:attrs].width;
    if (local_x <= origin_x + width) {
      if (NSMaxRange(composed) > line_end) composed.length = line_end - composed.location;
      return composed;
    }
    i = end;
  }
  NSRange last = [value rangeOfComposedCharacterSequenceAtIndex:line_end - 1];
  if (NSMaxRange(last) > line_end) last.length = line_end - last.location;
  return last;
}

@interface SGAXListItem : NSAccessibilityElement {
  NSString *_itemLabel;
  NSRect _itemFrame;
  BOOL _itemSelected;
  NSInteger _itemIndex;
  NSString *_itemRole;
}
- (instancetype)initWithLabel:(NSString *)label frame:(NSRect)frame
                     selected:(BOOL)selected index:(NSInteger)index
                         role:(NSString *)role parent:(id)parent;
- (NSInteger)sgItemIndex;
@end

@implementation SGAXListItem

- (instancetype)initWithLabel:(NSString *)label frame:(NSRect)frame
                     selected:(BOOL)selected index:(NSInteger)index
                         role:(NSString *)role parent:(id)parent {
  self = [super init];
  if (self) {
    _itemLabel = [label copy];
    _itemFrame = frame;
    _itemSelected = selected;
    _itemIndex = index;
    _itemRole = [role copy];
    [self setAccessibilityParent:parent];
    [self setAccessibilityFrameInParentSpace:frame];
    [self setAccessibilityRole:role];
  }
  return self;
}

- (void)dealloc {
  [_itemLabel release];
  [_itemRole release];
  [super dealloc];
}

- (NSInteger)sgItemIndex { return _itemIndex; }
- (NSString *)accessibilityRole { return _itemRole; }
- (NSString *)accessibilityLabel { return _itemLabel; }
- (NSString *)accessibilityValue { return _itemLabel; }
- (BOOL)isAccessibilitySelected { return _itemSelected; }
- (BOOL)accessibilitySelected { return _itemSelected; }
- (void)setAccessibilitySelected:(BOOL)selected { _itemSelected = selected; }
- (NSArray *)accessibilityActionNames {
  id parent = [self accessibilityParent];
  if ([parent isKindOfClass:[SGView class]] &&
      [(SGView *)parent accessibilityEnabled]) {
    return [NSArray arrayWithObject:NSAccessibilityPressAction];
  }
  return [NSArray array];
}
- (BOOL)accessibilityPerformPress {
  id parent = [self accessibilityParent];
  if (![parent isKindOfClass:[SGView class]] ||
      ![(SGView *)parent accessibilityEnabled]) return NO;
  SGPWindow *handle = sgp_find_view((NSView *)parent);
  if (handle == 0 || handle->win == nil) return NO;
  if (g_ax_press_count >= 16) return NO;
  int slot = (g_ax_press_head + g_ax_press_count) % 16;
  g_ax_press_events[slot].window = sgp_value(handle);
  g_ax_press_events[slot].item = _itemIndex;
  g_ax_press_count++;
  return YES;
}

@end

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
    _sgAccessLanguage = nil;
    _sgAccessValue = nil;
    _sgAccessStyles = nil;
    _sgAccessItems = [[NSMutableArray alloc] init];
    _sgAccessSelection = [[NSIndexSet alloc] init];
    _sgAccessSelectedIndex = -1;
    _sgAccessSelectedRange = NSMakeRange(0, 0);
    _sgAccessSelectedRangeCount = 1;
    _sgAccessSelectedRanges[0] = NSMakeRange(0, 0);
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
  [_sgAccessLanguage release];
  [_sgAccessValue release];
  [_sgAccessStyles release];
  [_sgAccessItems release];
  [_sgAccessSelection release];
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
  NSString *text = nil;
  if (length == 0) {
    text = [[NSString alloc] init];
  } else {
    text = sgp_nsstring(utf8, length);
  }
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

- (void)sgAddTextRun:(const char *)utf8 length:(int64_t)length
                     x:(CGFloat)x y:(CGFloat)y rgb:(int64_t)rgb
                  family:(const char *)family size:(int)size
                  weight:(int)weight flags:(int)flags {
  NSString *text = length == 0 ? [[NSString alloc] init] :
    sgp_nsstring(utf8, length);
  if (text == nil) return;
  NSString *family_text = (family != 0 && family[0] != 0) ?
    [[NSString alloc] initWithUTF8String:family] : nil;
  NSMutableDictionary *line = [NSMutableDictionary dictionary];
  [line setObject:text forKey:@"text"];
  [line setObject:[NSNumber numberWithDouble:x] forKey:@"x"];
  [line setObject:[NSNumber numberWithDouble:y] forKey:@"y"];
  [line setObject:[NSNumber numberWithLongLong:rgb] forKey:@"rgb"];
  [line setObject:(family_text != nil ? family_text : @"sans")
    forKey:@"family"];
  [line setObject:[NSNumber numberWithInt:size] forKey:@"size"];
  [line setObject:[NSNumber numberWithInt:weight] forKey:@"weight"];
  [line setObject:[NSNumber numberWithInt:flags] forKey:@"flags"];
  [_sgLines addObject:line];
  if (family_text != nil) [family_text release];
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
  if (state != 0) {
    _sgAccessState = state;
    _sgAccessActions = actions;
  }
  if (label_changed) {
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self, NSAccessibilityTitleChangedNotification);
  }
  [self setNeedsDisplay:YES];
}

- (void)sgSetAccessibleState:(int64_t)state actions:(int64_t)actions {
  BOOL was_focused = (_sgAccessState & 2) != 0;
  BOOL is_focused = (state & 2) != 0;
  _sgAccessState = state;
  _sgAccessActions = actions;
  if (was_focused != is_focused) {
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self,
      NSAccessibilityFocusedUIElementChangedNotification);
  }
}

- (void)sgSetAccessibleLanguage:(NSString *)language {
  if (_sgAccessLanguage != language &&
      ![_sgAccessLanguage isEqualToString:language]) {
    [_sgAccessLanguage release];
    _sgAccessLanguage = [language copy];
  }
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
    [_sgAccessStyles release];
    _sgAccessStyles = nil;
    _sgAccessSelectedRange = NSMakeRange(0, 0);
    _sgAccessSelectedRangeCount = 1;
    _sgAccessSelectedRanges[0] = NSMakeRange(0, 0);
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
  }
}

- (void)sgSetAccessibleStyles:(NSArray *)styles {
  NSArray *copy = styles != nil ? [styles copy] : [[NSArray alloc] init];
  [_sgAccessStyles release];
  _sgAccessStyles = copy;
}

- (void)sgSetAccessibleItems:(const char *)packed length:(int64_t)length {
  NSMutableArray *items = [NSMutableArray array];
  NSMutableIndexSet *selected_set = [NSMutableIndexSet indexSet];
  if (packed != 0 && length > 0) {
    char *copy = (char *)malloc((size_t)length + 1);
    if (copy == 0) return;
    memcpy(copy, packed, (size_t)length);
    copy[length] = 0;
    char *cursor = copy;
    char *end = copy + length;
    int field = 0;
    int item_index = 0;
    while (cursor < end) {
      char *start = cursor;
      while (cursor < end && *cursor != 0) cursor++;
      int field_length = (int)(cursor - start);
      if (cursor < end && *cursor == 0) cursor++;
      if (field == 0) {
        char *parse = start;
        char *limit = start + field_length;
        while (parse < limit) {
          int sign = 1;
          if (*parse == '-') { sign = -1; parse++; }
          int value = 0;
          int digits = 0;
          while (parse < limit && *parse >= '0' && *parse <= '9') {
            value = value * 10 + (*parse - '0');
            parse++;
            digits++;
          }
          if (digits > 0 && sign > 0 && value >= 0)
            [selected_set addIndex:(NSUInteger)value];
          while (parse < limit && *parse != ',') parse++;
          if (parse < limit && *parse == ',') parse++;
        }
      } else {
        NSString *label = [[NSString alloc] initWithBytes:start
          length:(NSUInteger)field_length
          encoding:NSUTF8StringEncoding];
        NSString *role = [_sgAccessRole isEqualToString:@"tablist"] ?
          NSAccessibilityRadioButtonRole : NSAccessibilityRowRole;
        NSRect frame = NSMakeRect(4.0, 4.0 + (CGFloat)item_index * 18.0,
          self.bounds.size.width > 8.0 ? self.bounds.size.width - 8.0 : 0.0,
          18.0);
        SGAXListItem *item = [[SGAXListItem alloc] initWithLabel:
          (label != nil ? label : @"") frame:frame
          selected:[selected_set containsIndex:(NSUInteger)item_index]
          index:(NSInteger)item_index role:role parent:self];
        [items addObject:item];
        [item release];
        [label release];
        item_index++;
      }
      field++;
    }
    free(copy);
  }
  int old_count = (int)[_sgAccessItems count];
  int old_selected = _sgAccessSelectedIndex;
  BOOL selection_changed = ![_sgAccessSelection
    isEqualToIndexSet:selected_set];
  [_sgAccessItems release];
  _sgAccessItems = [items retain];
  [_sgAccessSelection release];
  _sgAccessSelection = [selected_set copy];
  _sgAccessSelectedIndex = (int)[selected_set firstIndex];
  if (_sgAccessSelectedIndex == (int)NSNotFound) _sgAccessSelectedIndex = -1;
  if (old_count != (int)[_sgAccessItems count]) {
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self,
      NSAccessibilityRowCountChangedNotification);
    NSAccessibilityPostNotification(self,
      NSAccessibilityLayoutChangedNotification);
  }
  if (selection_changed || old_selected != _sgAccessSelectedIndex) {
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    NSAccessibilityPostNotification(self,
      NSAccessibilitySelectedChildrenChangedNotification);
  }
}

- (NSArray *)accessibilityRows {
  return _sgAccessItems != nil ? _sgAccessItems : [NSArray array];
}

- (NSInteger)accessibilityRowCount {
  return _sgAccessItems != nil ? (NSInteger)[_sgAccessItems count] : 0;
}

- (NSArray *)accessibilitySelectedChildren {
  NSMutableArray *selected = [NSMutableArray array];
  if (_sgAccessItems == nil) return selected;
  for (NSUInteger i = 0; i < [_sgAccessItems count]; i++) {
    id item = [_sgAccessItems objectAtIndex:i];
    if ([item isKindOfClass:[SGAXListItem class]] &&
        [(SGAXListItem *)item isAccessibilitySelected])
      [selected addObject:item];
  }
  return selected;
}

- (NSInteger)sgAccessSelectedIndex { return (NSInteger)_sgAccessSelectedIndex; }

- (void)setFrame:(NSRect)frame {
  NSRect old = [self frame];
  BOOL moved = old.origin.x != frame.origin.x ||
    old.origin.y != frame.origin.y;
  BOOL resized = old.size.width != frame.size.width ||
    old.size.height != frame.size.height;
  [super setFrame:frame];
  if (moved || resized) {
    _sgAccessNotifyCount++;
    g_ax_notification_count++;
    if (moved)
      NSAccessibilityPostNotification(self, NSAccessibilityMovedNotification);
    if (resized)
      NSAccessibilityPostNotification(self, NSAccessibilityResizedNotification);
  }
}

- (NSRange)sgAccessClampedRange:(NSRange)range {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (range.location == NSNotFound) return NSMakeRange(length, 0);
  if (range.location > length) return NSMakeRange(length, 0);
  NSUInteger take = range.length;
  if (take > length - range.location) take = length - range.location;
  return NSMakeRange(range.location, take);
}

- (void)sgSetAccessibleSelection:(NSRange)range {
  NSRange clamped = [self sgAccessClampedRange:range];
  if (_sgAccessSelectedRangeCount == 1 &&
      clamped.location == _sgAccessSelectedRanges[0].location &&
      clamped.length == _sgAccessSelectedRanges[0].length) return;
  _sgAccessSelectedRangeCount = 1;
  _sgAccessSelectedRanges[0] = clamped;
  _sgAccessSelectedRange = clamped;
  _sgAccessNotifyCount++;
  g_ax_notification_count++;
  NSAccessibilityPostNotification(self,
    NSAccessibilitySelectedTextChangedNotification);
}

- (void)setAccessibilitySelectedTextRanges:(NSArray *)ranges {
  if (ranges == nil) return;
  NSUInteger count = [ranges count];
  if (count == 0 || count > 4) return;
  NSRange parsed[4];
  for (NSUInteger i = 0; i < count; i++) {
    id item = [ranges objectAtIndex:i];
    if (![item isKindOfClass:[NSValue class]]) return;
    if (strcmp([item objCType], @encode(NSRange)) != 0) return;
    parsed[i] = [self sgAccessClampedRange:[item rangeValue]];
  }
  for (NSUInteger i = 0; i < count; i++) {
    for (NSUInteger j = i + 1; j < count; j++) {
      if (parsed[i].location < NSMaxRange(parsed[j]) &&
          NSMaxRange(parsed[i]) > parsed[j].location) return;
    }
  }
  for (NSUInteger i = 1; i < count; i++) {
    NSRange value = parsed[i];
    NSUInteger j = i;
    while (j > 0 && (parsed[j - 1].location > value.location ||
        (parsed[j - 1].location == value.location &&
         parsed[j - 1].length > value.length))) {
      parsed[j] = parsed[j - 1];
      j--;
    }
    parsed[j] = value;
  }
  int unchanged = _sgAccessSelectedRangeCount == (int)count;
  if (unchanged) {
    for (NSUInteger i = 0; i < count; i++) {
      if (parsed[i].location != _sgAccessSelectedRanges[i].location ||
          parsed[i].length != _sgAccessSelectedRanges[i].length) {
        unchanged = 0;
        break;
      }
    }
  }
  if (unchanged) return;
  _sgAccessSelectedRangeCount = (int)count;
  for (NSUInteger i = 0; i < count; i++)
    _sgAccessSelectedRanges[i] = parsed[i];
  _sgAccessSelectedRange = parsed[0];
  _sgAccessNotifyCount++;
  g_ax_notification_count++;
  NSAccessibilityPostNotification(self,
    NSAccessibilitySelectedTextChangedNotification);
}

- (NSInteger)accessibilityNumberOfCharacters {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  return (NSInteger)[value length];
}

- (NSRange)accessibilitySelectedTextRange {
  return [self sgAccessClampedRange:_sgAccessSelectedRange];
}

- (void)setAccessibilitySelectedTextRange:(NSRange)range {
  [self sgSetAccessibleSelection:range];
}

- (NSString *)accessibilitySelectedText {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSRange range = [self sgAccessClampedRange:_sgAccessSelectedRange];
  if (range.length == 0) return @"";
  return [value substringWithRange:range];
}

- (NSArray *)accessibilitySelectedTextRanges {
  int count = _sgAccessSelectedRangeCount > 0 ?
    _sgAccessSelectedRangeCount : 1;
  NSMutableArray *ranges = [NSMutableArray arrayWithCapacity:(NSUInteger)count];
  for (int i = 0; i < count; i++) {
    NSRange range = [self sgAccessClampedRange:_sgAccessSelectedRanges[i]];
    [ranges addObject:[NSValue valueWithRange:range]];
  }
  return ranges;
}

- (NSString *)accessibilityStringForRange:(NSRange)range {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (range.location == NSNotFound || range.location > length) return nil;
  NSUInteger take = range.length;
  if (take > length - range.location) take = length - range.location;
  return [value substringWithRange:NSMakeRange(range.location, take)];
}

- (NSRange)accessibilityRangeForIndex:(NSInteger)index {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (index < 0 || (NSUInteger)index >= length) {
    return NSMakeRange(NSNotFound, 0);
  }
  return [value rangeOfComposedCharacterSequenceAtIndex:(NSUInteger)index];
}

- (NSRange)accessibilityVisibleCharacterRange {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (length == 0) return NSMakeRange(0, 0);
  NSArray *lines = sgp_ax_logical_lines(_sgLines);
  if (lines == nil || [lines count] == 0) return NSMakeRange(0, length);
  CGFloat view_height = self.bounds.size.height;
  BOOL found = NO;
  NSUInteger first = 0, last = 0;
  NSInteger line_index = 0;
  NSUInteger line_start = 0;
  while (line_start <= length) {
    NSUInteger line_end = line_start;
    while (line_end < length) {
      unichar c = [value characterAtIndex:line_end];
      if (c == L'\r' || c == L'\n') break;
      line_end++;
    }
    NSUInteger next = line_end;
    if (next < length) {
      if ([value characterAtIndex:next] == L'\r' && next + 1 < length &&
          [value characterAtIndex:next + 1] == L'\n') next += 2;
      else next += 1;
    }
    BOOL visible = (NSUInteger)line_index < [lines count];
    CGFloat origin_y = 4.0 + (CGFloat)line_index * 16.0;
    if (visible) {
      NSDictionary *info = [lines objectAtIndex:(NSUInteger)line_index];
      if ([info objectForKey:@"y"] != nil)
        origin_y = [[info objectForKey:@"y"] doubleValue];
      visible = origin_y >= 0.0 && origin_y < view_height;
    }
    if (visible) {
      if (!found) { first = line_start; found = YES; }
      last = next;
    }
    if (next >= length) break;
    line_start = next;
    line_index++;
  }
  if (!found) return NSMakeRange(0, 0);
  if (last < first) last = first;
  return NSMakeRange(first, last - first);
}

- (NSInteger)accessibilityLineForIndex:(NSInteger)index {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (index <= 0) return 0;
  NSUInteger limit = (NSUInteger)index;
  if (limit > length) limit = length;
  NSInteger line = 0;
  NSUInteger i = 0;
  while (i < limit) {
    unichar c = [value characterAtIndex:i];
    if (c == L'\r') {
      line++;
      if (i + 1 < limit && i + 1 < length &&
          [value characterAtIndex:i + 1] == L'\n') i++;
    } else if (c == L'\n') {
      line++;
    }
    i++;
  }
  return line;
}

- (NSRange)accessibilityRangeForLine:(NSInteger)line {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (line < 0) return NSMakeRange(NSNotFound, 0);
  NSInteger current = 0;
  NSUInteger start = 0;
  while (start <= length) {
    NSUInteger end = start;
    while (end < length) {
      unichar c = [value characterAtIndex:end];
      if (c == L'\r' || c == L'\n') break;
      end++;
    }
    NSUInteger next = end;
    if (next < length) {
      if ([value characterAtIndex:next] == L'\r' && next + 1 < length &&
          [value characterAtIndex:next + 1] == L'\n') next += 2;
      else next += 1;
    }
    if (current == line) return NSMakeRange(start, next - start);
    if (next >= length) break;
    start = next;
    current++;
  }
  return NSMakeRange(NSNotFound, 0);
}

- (NSRect)accessibilityBoundsForRange:(NSRange)range {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (length == 0 || range.location == NSNotFound ||
      range.location > length) return NSZeroRect;
  NSUInteger take = range.length;
  if (take > length - range.location) take = length - range.location;
  NSRange target = NSMakeRange(range.location, take);
  NSFont *font = [NSFont systemFontOfSize:12];
  NSDictionary *attrs = [NSDictionary dictionaryWithObject:font
    forKey:NSFontAttributeName];
  CGFloat base_x = 4.0;
  CGFloat base_y = 4.0;
  NSArray *lines = sgp_ax_logical_lines(_sgLines);
  if (lines != nil && [lines count] > 0) {
    NSDictionary *first = [lines objectAtIndex:0];
    if ([first objectForKey:@"x"] != nil)
      base_x = [[first objectForKey:@"x"] doubleValue];
    if ([first objectForKey:@"y"] != nil)
      base_y = [[first objectForKey:@"y"] doubleValue];
  }
  CGFloat view_height = self.bounds.size.height;
  NSRect result = NSZeroRect;
  NSInteger line_index = 0;
  NSUInteger line_start = 0;
  while (line_start <= length) {
    NSUInteger line_end = line_start;
    while (line_end < length) {
      unichar c = [value characterAtIndex:line_end];
      if (c == L'\r' || c == L'\n') break;
      line_end++;
    }
    NSUInteger next = line_end;
    if (next < length) {
      if ([value characterAtIndex:next] == L'\r' && next + 1 < length &&
          [value characterAtIndex:next + 1] == L'\n') next += 2;
      else next += 1;
    }
    NSRange line_content = NSMakeRange(line_start, line_end - line_start);
    NSRange overlap = NSIntersectionRange(line_content, target);
    BOOL caret_line = take == 0 && target.location >= line_start &&
      target.location <= line_end;
    BOOL line_visible = YES;
    CGFloat origin_x = base_x;
    CGFloat origin_y = base_y + (CGFloat)line_index * 16.0;
    if (lines != nil && [lines count] > 0) {
      if ((NSUInteger)line_index < [lines count]) {
        NSDictionary *line_info = [lines objectAtIndex:(NSUInteger)line_index];
        if ([line_info objectForKey:@"x"] != nil)
          origin_x = [[line_info objectForKey:@"x"] doubleValue];
        if ([line_info objectForKey:@"y"] != nil)
          origin_y = [[line_info objectForKey:@"y"] doubleValue];
        line_visible = origin_y >= 0.0 && origin_y < view_height;
      } else {
        line_visible = NO;
      }
    }
    if (line_visible && (overlap.length > 0 || caret_line)) {
      NSUInteger local_start = overlap.length > 0 ?
        overlap.location : target.location;
      NSUInteger local_end = overlap.length > 0 ?
        NSMaxRange(overlap) : local_start;
      if (local_start < line_start) local_start = line_start;
      if (local_start > line_end) local_start = line_end;
      if (local_end < local_start) local_end = local_start;
      if (local_end > line_end) local_end = line_end;
      NSAttributedString *prefix_attr =
        [self sgStyledAttributedStringForRange:
          NSMakeRange(line_start, local_start - line_start)];
      NSAttributedString *segment_attr =
        [self sgStyledAttributedStringForRange:
          NSMakeRange(local_start, local_end - local_start)];
      CGFloat prefix_width = prefix_attr != nil ? [prefix_attr size].width : 0.0;
      CGFloat segment_width = segment_attr != nil ? [segment_attr size].width : 0.0;
      CGFloat line_height = [self sgLineHeightForRange:line_content];
      NSRect line_rect = NSMakeRect(origin_x + prefix_width, origin_y,
        segment_width, line_height);
      if (result.size.width == 0 && result.size.height == 0)
        result = line_rect;
      else
        result = NSUnionRect(result, line_rect);
    }
    if (next >= length) break;
    line_start = next;
    line_index++;
  }
  return result;
}

- (NSRect)accessibilityFrameForRange:(NSRange)range {
  NSRect local = [self accessibilityBoundsForRange:range];
  if (local.size.width == 0.0 && local.size.height == 0.0) return NSZeroRect;
  if (self.window == nil) return local;
  return NSAccessibilityFrameInView(self, local);
}

- (NSData *)accessibilityRTFForRange:(NSRange)range {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger value_length = [value length];
  if (range.location == NSNotFound || range.location > value_length) return nil;
  NSUInteger take = range.length;
  if (take > value_length - range.location) take = value_length - range.location;
  if (take == 0) return [NSData data];
  NSRange clipped = NSMakeRange(range.location, take);
  NSString *text = [value substringWithRange:clipped];
  NSMutableAttributedString *attributed =
    [[[NSMutableAttributedString alloc] initWithString:text] autorelease];
  NSFont *default_font = [NSFont systemFontOfSize:12];
  [attributed addAttribute:NSFontAttributeName value:default_font
    range:NSMakeRange(0, [attributed length])];
  if (_sgAccessStyles != nil) {
    for (NSUInteger i = 0; i < [_sgAccessStyles count]; i++) {
      NSDictionary *style = [_sgAccessStyles objectAtIndex:i];
      NSUInteger start = [[style objectForKey:@"start"] unsignedIntegerValue];
      NSUInteger end = [[style objectForKey:@"end"] unsignedIntegerValue];
      NSRange run = NSMakeRange(start, end > start ? end - start : 0);
      NSRange overlap = NSIntersectionRange(run, clipped);
      if (overlap.length == 0) continue;
      NSRange local = NSMakeRange(overlap.location - clipped.location,
        overlap.length);
      NSString *family = [style objectForKey:@"family"];
      NSNumber *size = [style objectForKey:@"size"];
      NSNumber *weight = [style objectForKey:@"weight"];
      NSString *style_name = [style objectForKey:@"style"];
      NSFont *font = sgp_ax_real_font(family,
        size != nil ? [size doubleValue] : 12.0,
        weight != nil ? [weight intValue] : 400,
        style_name != nil ? style_name : @"normal");
      [attributed addAttribute:NSFontAttributeName value:font range:local];
      if (style_name != nil &&
          [style_name rangeOfString:@"underline"].location != NSNotFound)
        [attributed addAttribute:NSUnderlineStyleAttributeName
          value:[NSNumber numberWithInt:NSUnderlineStyleSingle] range:local];
      if (style_name != nil &&
          [style_name rangeOfString:@"strikethrough"].location != NSNotFound)
        [attributed addAttribute:NSStrikethroughStyleAttributeName
          value:[NSNumber numberWithBool:YES] range:local];
      NSNumber *style_color = [style objectForKey:@"color"];
      if (style_color != nil && [style_color intValue] >= 0)
        [attributed addAttribute:NSForegroundColorAttributeName
          value:sgp_color_from_rgb([style_color intValue]) range:local];
      NSNumber *style_background = [style objectForKey:@"background"];
      if (style_background != nil && [style_background intValue] >= 0)
        [attributed addAttribute:NSBackgroundColorAttributeName
          value:sgp_color_from_rgb([style_background intValue]) range:local];
    }
  }
  NSDictionary *documents = [NSDictionary dictionaryWithObject:
    NSRTFTextDocumentType forKey:NSDocumentTypeDocumentAttribute];
  NSError *error = nil;
  NSData *data = [attributed dataFromRange:NSMakeRange(0, [attributed length])
    documentAttributes:documents error:&error];
  return error == nil ? data : nil;
}

- (NSRange)accessibilityRangeForPosition:(NSPoint)point {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (length == 0) return NSMakeRange(NSNotFound, 0);
  NSPoint local = point;
  if (self.window != nil) {
    NSPoint window_point = [self.window convertPointFromScreen:point];
    local = [self convertPoint:window_point fromView:nil];
  }
  NSArray *lines = sgp_ax_logical_lines(_sgLines);
  CGFloat view_height = self.bounds.size.height;
  NSUInteger line_start = 0;
  NSInteger line_index = 0;
  while (line_start <= length) {
    NSUInteger line_end = line_start;
    while (line_end < length) {
      unichar c = [value characterAtIndex:line_end];
      if (c == L'\r' || c == L'\n') break;
      line_end++;
    }
    NSUInteger next = line_end;
    if (next < length) {
      if ([value characterAtIndex:next] == L'\r' && next + 1 < length &&
          [value characterAtIndex:next + 1] == L'\n') next += 2;
      else next += 1;
    }
    if (lines == nil || [lines count] == 0) {
      break;
    }
    if ((NSUInteger)line_index < [lines count]) {
      NSDictionary *line_info = [lines objectAtIndex:(NSUInteger)line_index];
      CGFloat origin_x = 4.0;
      CGFloat origin_y = 4.0 + (CGFloat)line_index * 16.0;
      if ([line_info objectForKey:@"x"] != nil)
        origin_x = [[line_info objectForKey:@"x"] doubleValue];
      if ([line_info objectForKey:@"y"] != nil)
        origin_y = [[line_info objectForKey:@"y"] doubleValue];
      NSRange line_content = NSMakeRange(line_start, line_end - line_start);
      CGFloat line_height = [self sgLineHeightForRange:line_content];
      if (origin_y >= 0.0 && origin_y < view_height &&
          local.y >= origin_y && local.y < origin_y + line_height) {
        return [self sgHitInLine:value start:line_start end:line_end
          originX:origin_x localX:local.x];
      }
    }
    if (next >= length) break;
    line_start = next;
    line_index++;
  }
  return NSMakeRange(NSNotFound, 0);
}

- (NSInteger)accessibilityInsertionPointLineNumber {
  NSRange selection = [self accessibilitySelectedTextRange];
  return [self accessibilityLineForIndex:(NSInteger)selection.location];
}

- (NSRange)sgStyleRangeForIndex:(NSUInteger)index {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger length = [value length];
  if (length == 0) return NSMakeRange(0, 0);
  if (_sgAccessStyles == nil || [_sgAccessStyles count] == 0) {
    return NSMakeRange(0, length);
  }
  for (NSUInteger i = 0; i < [_sgAccessStyles count]; i++) {
    NSDictionary *style = [_sgAccessStyles objectAtIndex:i];
    NSUInteger start = [[style objectForKey:@"start"] unsignedIntegerValue];
    NSUInteger end = [[style objectForKey:@"end"] unsignedIntegerValue];
    if (index >= start && index < end) return NSMakeRange(start, end - start);
  }
  NSUInteger start = 0;
  NSUInteger end = length;
  for (NSUInteger i = 0; i < [_sgAccessStyles count]; i++) {
    NSDictionary *style = [_sgAccessStyles objectAtIndex:i];
    NSUInteger style_start = [[style objectForKey:@"start"] unsignedIntegerValue];
    NSUInteger style_end = [[style objectForKey:@"end"] unsignedIntegerValue];
    if (style_end <= index && style_end > start) start = style_end;
    if (style_start > index && style_start < end) end = style_start;
  }
  if (end < start) end = start;
  return NSMakeRange(start, end - start);
}

- (NSAttributedString *)sgStyledAttributedStringForRange:(NSRange)range {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger value_length = [value length];
  if (range.location == NSNotFound || range.location > value_length)
    return nil;
  NSUInteger take = range.length;
  if (take > value_length - range.location) take = value_length - range.location;
  NSRange clipped = NSMakeRange(range.location, take);
  NSString *substring = [value substringWithRange:clipped];
  NSMutableAttributedString *result =
    [[[NSMutableAttributedString alloc] initWithString:substring]
      autorelease];
  NSUInteger result_length = [result length];
  if (result_length == 0) return result;
  [result addAttribute:NSFontAttributeName
    value:[NSFont systemFontOfSize:12]
    range:NSMakeRange(0, result_length)];
  if (_sgAccessStyles != nil) {
    for (NSUInteger i = 0; i < [_sgAccessStyles count]; i++) {
      NSDictionary *style = [_sgAccessStyles objectAtIndex:i];
      NSUInteger start = [[style objectForKey:@"start"] unsignedIntegerValue];
      NSUInteger end = [[style objectForKey:@"end"] unsignedIntegerValue];
      NSRange run = NSMakeRange(start, end > start ? end - start : 0);
      NSRange overlap = NSIntersectionRange(run, clipped);
      if (overlap.length == 0) continue;
      NSRange local = NSMakeRange(overlap.location - clipped.location,
        overlap.length);
      NSString *family = [style objectForKey:@"family"];
      NSNumber *weight = [style objectForKey:@"weight"];
      NSString *style_name = [style objectForKey:@"style"];
      int effective_size = sgp_ax_style_effective_size(style);
      NSFont *font = sgp_ax_real_font(family, (double)effective_size,
        weight != nil ? [weight intValue] : 400,
        style_name != nil ? style_name : @"normal");
      [result addAttribute:NSFontAttributeName value:font range:local];
    }
  }
  return result;
}

- (CGFloat)sgLineHeightForRange:(NSRange)range {
  CGFloat height = 16.0;
  if (_sgAccessStyles == nil || range.length == 0) return height;
  for (NSUInteger i = 0; i < [_sgAccessStyles count]; i++) {
    NSDictionary *style = [_sgAccessStyles objectAtIndex:i];
    NSUInteger start = [[style objectForKey:@"start"] unsignedIntegerValue];
    NSUInteger end = [[style objectForKey:@"end"] unsignedIntegerValue];
    NSRange run = NSMakeRange(start, end > start ? end - start : 0);
    if (NSIntersectionRange(run, range).length == 0) continue;
    int size = sgp_ax_style_effective_size(style);
    if ((CGFloat)size > height) height = (CGFloat)size;
  }
  return height;
}

- (NSRange)sgHitInLine:(NSString *)value start:(NSUInteger)line_start
                   end:(NSUInteger)line_end originX:(CGFloat)origin_x
                localX:(CGFloat)local_x {
  if (line_end <= line_start) return NSMakeRange(line_start, 0);
  if (local_x <= origin_x) {
    NSRange first = [value rangeOfComposedCharacterSequenceAtIndex:line_start];
    if (NSMaxRange(first) > line_end) first.length = line_end - line_start;
    return first;
  }
  NSUInteger i = line_start;
  while (i < line_end) {
    NSRange composed = [value rangeOfComposedCharacterSequenceAtIndex:i];
    NSUInteger end = NSMaxRange(composed);
    if (end > line_end) end = line_end;
    NSAttributedString *prefix_attr =
      [self sgStyledAttributedStringForRange:
        NSMakeRange(line_start, end - line_start)];
    CGFloat width = prefix_attr != nil ? [prefix_attr size].width : 0.0;
    if (local_x <= origin_x + width) {
      if (NSMaxRange(composed) > line_end)
        composed.length = line_end - composed.location;
      return composed;
    }
    i = end;
  }
  NSRange last = [value rangeOfComposedCharacterSequenceAtIndex:line_end - 1];
  if (NSMaxRange(last) > line_end) last.length = line_end - last.location;
  return last;
}

- (NSAttributedString *)accessibilityAttributedStringForRange:(NSRange)range {
  NSString *value = _sgAccessValue != nil ? _sgAccessValue : @"";
  NSUInteger value_length = [value length];
  if (range.location == NSNotFound || range.location > value_length) return nil;
  NSUInteger take = range.length;
  if (take > value_length - range.location) take = value_length - range.location;
  NSRange clipped = NSMakeRange(range.location, take);
  NSString *substring = [value substringWithRange:clipped];
  NSMutableAttributedString *result =
    [[[NSMutableAttributedString alloc] initWithString:substring]
      autorelease];
  NSUInteger result_length = [result length];
  if (result_length == 0) return result;
  NSFont *system_font = [NSFont systemFontOfSize:12];
  NSString *system_family = [system_font familyName];
  if (system_family == nil) system_family = @"System";
  [result addAttributes:sgp_ax_font_attributes(system_family, 12.0, 400,
      @"normal", -1, -1) range:NSMakeRange(0, result_length)];
  if (_sgAccessStyles != nil) {
    for (NSUInteger i = 0; i < [_sgAccessStyles count]; i++) {
      NSDictionary *style = [_sgAccessStyles objectAtIndex:i];
      NSUInteger start = [[style objectForKey:@"start"] unsignedIntegerValue];
      NSUInteger end = [[style objectForKey:@"end"] unsignedIntegerValue];
      NSRange run = NSMakeRange(start, end > start ? end - start : 0);
      NSRange overlap = NSIntersectionRange(run, clipped);
      if (overlap.length == 0) continue;
      NSRange local = NSMakeRange(overlap.location - clipped.location,
        overlap.length);
      NSString *family = [style objectForKey:@"family"];
      NSNumber *size = [style objectForKey:@"size"];
      NSNumber *weight = [style objectForKey:@"weight"];
      NSNumber *color = [style objectForKey:@"color"];
      NSNumber *background = [style objectForKey:@"background"];
      NSString *style_name = [style objectForKey:@"style"];
      [result addAttributes:sgp_ax_font_attributes(family,
          size != nil ? [size doubleValue] : 12.0,
          weight != nil ? [weight intValue] : 400,
          style_name != nil ? style_name : @"normal",
          color != nil ? [color intValue] : -1,
          background != nil ? [background intValue] : -1) range:local];
    }
  }
  return result;
}

- (NSRange)accessibilityStyleRangeForIndex:(NSInteger)index {
  if (index < 0) index = 0;
  return [self sgStyleRangeForIndex:(NSUInteger)index];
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
  if (_sgAccessItems != nil && [_sgAccessItems count] > 0)
    [children addObjectsFromArray:_sgAccessItems];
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

- (BOOL)accessibilityEnabled {
  return (_sgAccessState & 64) == 0;
}

- (BOOL)isAccessibilityEnabled {
  return [self accessibilityEnabled];
}

- (BOOL)accessibilityFocused {
  return (_sgAccessState & 2) != 0;
}

- (BOOL)sgRequestAccessibilityFocus {
  if ((_sgAccessState & 64) != 0) return NO;
  if ([self accessibilityFocused]) return YES;
  SGPWindow *handle = sgp_find_view(self);
  if (handle == 0 || handle->win == nil) return NO;
  g_ax_focus_window = sgp_value(handle);
  g_ax_focus_pending = 1;
  return YES;
}

- (void)setAccessibilityFocused:(BOOL)focused {
  if (focused) [self sgRequestAccessibilityFocus];
}

- (id)accessibilityFocusedUIElement {
  if ([self accessibilityFocused]) return self;
  NSArray *children = [self accessibilityChildren];
  for (NSUInteger i = 0; i < [children count]; i++) {
    id child = [children objectAtIndex:i];
    if (![child isKindOfClass:[SGView class]]) continue;
    id found = [(SGView *)child accessibilityFocusedUIElement];
    if (found != nil) return found;
  }
  return nil;
}

- (id)accessibilityWindow {
  return self.window;
}

- (NSString *)accessibilityRoleDescription {
  return NSAccessibilityRoleDescription([self accessibilityRole],
    [self accessibilitySubrole]);
}

- (NSString *)accessibilityLanguage {
  return _sgAccessLanguage != nil ? _sgAccessLanguage : @"";
}

- (NSArray *)accessibilityActionNames {
  if ([self accessibilityEnabled] && (_sgAccessActions & 2) != 0) {
    return [NSArray arrayWithObject:NSAccessibilityPressAction];
  }
  return [NSArray array];
}

- (BOOL)accessibilityPerformPress {
  if (![self accessibilityEnabled] || (_sgAccessActions & 2) == 0) return NO;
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
    NSColor *color = sgp_color_from_rgb(rgb);
    NSString *family = [line objectForKey:@"family"];
    if (family != nil) {
      int size = [[line objectForKey:@"size"] intValue];
      int weight = [[line objectForKey:@"weight"] intValue];
      int flags = [[line objectForKey:@"flags"] intValue];
      NSFont *run_font = sgp_font_for_run(family, size, weight,
        (flags & 1) != 0);
      NSDictionary *attributes = [NSDictionary dictionaryWithObjectsAndKeys:
          run_font, NSFontAttributeName,
          color, NSForegroundColorAttributeName, nil];
      [text drawAtPoint:NSMakePoint(x, y - [run_font ascender])
        withAttributes:attributes];
      if ((flags & 6) != 0) {
        CGFloat width = ceil([text sizeWithAttributes:attributes].width);
        [color setFill];
        if ((flags & 2) != 0)
          NSRectFill(NSMakeRect(x, y + 2, width, 1));
        if ((flags & 4) != 0)
          NSRectFill(NSMakeRect(x, y - 5, width, 1));
      }
    } else {
      NSDictionary *attributes = [NSDictionary dictionaryWithObjectsAndKeys:
          font, NSFontAttributeName,
          color, NSForegroundColorAttributeName, nil];
      [text drawAtPoint:NSMakePoint(x, y) withAttributes:attributes];
    }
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
  if (handle == 0 || handle->view == nil || length < 0 ||
      (length > 0 && text == 0)) return 0;
  @autoreleasepool {
    const char *bytes = length > 0 ? (const char *)text : "";
    [handle->view sgAddTextColor:bytes length:length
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
  if (text_length < 0) return 0;
  @autoreleasepool {
    const char *bytes = text_length > 0 ? (const char *)(packed + 12) : "";
    [handle->view sgAddTextColor:bytes length:text_length x:(CGFloat)x
                          y:(CGFloat)y rgb:rgb];
  }
  return 0;
}

int64_t sgp_text_width(int64_t platform, const uint8_t *text,
                       int64_t length) {
  (void)platform;
  if (text == 0 || length < 0) return -1;
  @autoreleasepool {
    NSString *string = sgp_nsstring((const char *)text, length);
    if (string == nil) return -1;
    NSFont *font = [NSFont systemFontOfSize:12];
    NSDictionary *attributes = [NSDictionary dictionaryWithObjectsAndKeys:
        font, NSFontAttributeName, nil];
    NSSize size = [string sizeWithAttributes:attributes];
    [string release];
    return (int64_t)ceil(size.width);
  }
}

static int sgp_mac_extract_run(const uint8_t *packed, int64_t length,
    int header, const char **family, const char **text, int *text_length) {
  if (packed == 0 || length <= header + 1) return 0;
  const uint8_t *base = packed + header;
  int64_t available = length - header;
  int64_t family_length = 0;
  while (family_length < available && base[family_length] != 0)
    family_length++;
  if (family_length <= 0 || family_length >= 64 ||
      family_length + 1 >= available) return 0;
  int64_t body_length = available - family_length - 1;
  if (body_length <= 0 || body_length > 65535) return 0;
  *family = (const char *)base;
  *text = (const char *)(base + family_length + 1);
  *text_length = (int)body_length;
  return 1;
}

int64_t sgp_text_run_width(int64_t platform, const uint8_t *packed,
                           int64_t length) {
  (void)platform;
  if (packed == 0 || length < 12 + 2) return -1;
  int size = (int)sgp_unpack_i32(packed + 0);
  int weight = (int)sgp_unpack_i32(packed + 4);
  int flags = (int)sgp_unpack_i32(packed + 8);
  const char *family = 0;
  const char *text = 0;
  int text_length = 0;
  if (size < 1 || size > 256 || weight < 1 || weight > 1000 ||
      flags < 0 || flags > 7 ||
      !sgp_mac_extract_run(packed, length, 12, &family, &text,
        &text_length)) return -1;
  @autoreleasepool {
    NSString *string = sgp_nsstring(text, text_length);
    if (string == nil) return -1;
    NSString *family_string = [[NSString alloc] initWithUTF8String:family];
    NSFont *font = sgp_font_for_run(family_string, size, weight,
      (flags & 1) != 0);
    [family_string release];
    NSDictionary *attributes = [NSDictionary dictionaryWithObjectsAndKeys:
        font, NSFontAttributeName, nil];
    NSSize measured = [string sizeWithAttributes:attributes];
    [string release];
    return (int64_t)ceil(measured.width);
  }
}

int64_t sgp_window_text_run(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  (void)platform;
  if (packed == 0 || length < 24 + 2) return -1;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  int x = (int)sgp_unpack_i32(packed + 0);
  int y = (int)sgp_unpack_i32(packed + 4);
  int64_t rgb = sgp_unpack_i32(packed + 8) & 0xFFFFFF;
  int size = (int)sgp_unpack_i32(packed + 12);
  int weight = (int)sgp_unpack_i32(packed + 16);
  int flags = (int)sgp_unpack_i32(packed + 20);
  const char *family = 0;
  const char *text = 0;
  int text_length = 0;
  if (size < 1 || size > 256 || weight < 1 || weight > 1000 ||
      flags < 0 || flags > 7 ||
      !sgp_mac_extract_run(packed, length, 24, &family, &text,
        &text_length)) return -1;
  @autoreleasepool {
    [handle->view sgAddTextRun:text length:text_length x:(CGFloat)x
      y:(CGFloat)y rgb:rgb family:family size:size weight:weight
      flags:flags];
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
      if (g_ax_press_count > 0) {
        SGPAXPressEvent press = g_ax_press_events[g_ax_press_head];
        g_ax_press_head = (g_ax_press_head + 1) % 16;
        g_ax_press_count--;
        g_last_window = press.window;
        g_last_x = press.item;
        g_last_y = 0;
        g_last_key = 0;
        g_last_char = 0;
        return 14;
      }
      if (g_ax_focus_pending) {
        g_ax_focus_pending = 0;
        g_last_window = g_ax_focus_window;
        g_last_x = 0;
        g_last_y = 0;
        g_last_key = 0;
        g_last_char = 0;
        return 12;
      }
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
  char role[64], label[4096], help[4096], language[128];
  language[0] = 0;
  size_t pos = 0, total = (size_t)packed_len;
  const char *data = (const char *)packed;
  sgp_ax_field(data, total, &pos, role, sizeof(role));
  sgp_ax_field(data, total, &pos, label, sizeof(label));
  sgp_ax_field(data, total, &pos, help, sizeof(help));
  sgp_ax_field(data, total, &pos, language, sizeof(language));
  @autoreleasepool {
    NSString *nsrole = [NSString stringWithUTF8String:role];
    NSString *nslabel = [NSString stringWithUTF8String:label];
    NSString *nshelp = [NSString stringWithUTF8String:help];
    NSString *nslanguage = [NSString stringWithUTF8String:language];
    if (nsrole == nil) nsrole = @"";
    if (nslabel == nil) nslabel = @"";
    if (nshelp == nil) nshelp = @"";
    if (nslanguage == nil) nslanguage = @"";
    [handle->view sgSetAccessibleRole:nsrole label:nslabel help:nshelp
      state:0 actions:0];
    [handle->view sgSetAccessibleLanguage:nslanguage];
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

static int sgp_ax_rtf_font_matches(NSAttributedString *attr,
    NSUInteger index, double size, BOOL want_bold, BOOL want_italic,
    NSString *family) {
  if (attr == nil || index >= [attr length]) return 0;
  NSFont *font = [attr attribute:NSFontAttributeName atIndex:index
    effectiveRange:NULL];
  if (font == nil) return 0;
  if (fabs([font pointSize] - size) > 0.5) return 0;
  NSFontTraitMask traits =
    [[NSFontManager sharedFontManager] traitsOfFont:font];
  NSString *name = [font fontName];
  BOOL bold = (traits & NSFontBoldTrait) != 0 ||
    (name != nil && [name rangeOfString:@"Bold"
      options:NSCaseInsensitiveSearch].location != NSNotFound);
  BOOL italic = (traits & NSFontItalicTrait) != 0 ||
    (name != nil && ([name rangeOfString:@"Italic"
        options:NSCaseInsensitiveSearch].location != NSNotFound ||
      [name rangeOfString:@"Oblique"
        options:NSCaseInsensitiveSearch].location != NSNotFound));
  if (bold != want_bold || italic != want_italic) return 0;
  if (family != nil && [family length] > 0) {
    NSString *actual = [font familyName];
    if (actual == nil || [actual rangeOfString:family].location == NSNotFound)
      return 0;
  }
  return 1;
}

static void sgp_ax_snapshot_multiline(SGView *view, NSString *label,
    NSString *value, NSMutableString *out) {
  NSUInteger length = [value length];
  NSRange line0 = [view accessibilityRangeForLine:0];
  NSRange line1 = [view accessibilityRangeForLine:1];
  NSRange line5 = [view accessibilityRangeForLine:5];
  NSRange line9 = [view accessibilityRangeForLine:9];
  NSRange beyond = [view accessibilityRangeForLine:10];
  NSRange theta_range = [value rangeOfString:@"theta"];
  NSInteger line_at = theta_range.location != NSNotFound ?
    [view accessibilityLineForIndex:(NSInteger)theta_range.location] : -1;
  NSRange visible = [view accessibilityVisibleCharacterRange];
  NSRect theta_local = theta_range.location != NSNotFound ?
    [view accessibilityBoundsForRange:theta_range] : NSZeroRect;
  NSRect theta_frame = theta_range.location != NSNotFound ?
    [view accessibilityFrameForRange:theta_range] : NSZeroRect;
  int theta_visible = theta_local.size.width > 0.0 &&
    theta_local.size.height > 0.0 ? 1 : 0;
  int bounds_frame_ok = 0;
  if (theta_visible) {
    bounds_frame_ok = theta_frame.size.width > 0.0 &&
      theta_frame.size.height > 0.0 &&
      fabs(theta_frame.size.width - theta_local.size.width) < 0.01 &&
      fabs(theta_frame.size.height - theta_local.size.height) < 0.01 &&
      theta_local.origin.y >= 0.0 &&
      theta_local.origin.y < [view bounds].size.height ? 1 : 0;
  } else {
    bounds_frame_ok = theta_frame.size.width == 0.0 &&
      theta_frame.size.height == 0.0 ? 1 : 0;
  }
  int hidden_empty = 0;
  BOOL found_hidden = NO;
  for (NSInteger li = 0; li < 10; li++) {
    NSRange lr = [view accessibilityRangeForLine:li];
    if (lr.location == NSNotFound) continue;
    BOOL in_visible = visible.length > 0 &&
      lr.location >= visible.location &&
      NSMaxRange(lr) <= NSMaxRange(visible);
    if (!in_visible) {
      NSRect hidden_bounds = [view accessibilityBoundsForRange:lr];
      hidden_empty = (hidden_bounds.size.width == 0.0 &&
        hidden_bounds.size.height == 0.0) ? 1 : 0;
      found_hidden = YES;
      break;
    }
  }
  if (!found_hidden) hidden_empty = 0;
  NSRange hit = NSMakeRange(NSNotFound, 0);
  int position_ok = 0;
  NSUInteger probe_index = visible.location;
  NSUInteger visible_end = NSMaxRange(visible);
  if (visible_end > length) visible_end = length;
  while (probe_index < visible_end) {
    unichar c = [value characterAtIndex:probe_index];
    if (c != L'\r' && c != L'\n') break;
    probe_index++;
  }
  if (probe_index < length) {
    NSRange char_range = [view accessibilityRangeForIndex:(NSInteger)probe_index];
    NSRect char_frame = [view accessibilityFrameForRange:char_range];
    if (char_frame.size.width > 0.0 && char_frame.size.height > 0.0) {
      NSPoint center = NSMakePoint(NSMidX(char_frame), NSMidY(char_frame));
      hit = [view accessibilityRangeForPosition:center];
      position_ok = hit.location == probe_index &&
        hit.length == char_range.length ? 1 : 0;
    }
  }
  NSData *rtf_data = [view accessibilityRTFForRange:NSMakeRange(0, length)];
  int rtf_ok = 0;
  int rtf_styled = 0;
  long parsed_length = -1;
  if (rtf_data != nil && [rtf_data length] >= 5) {
    const uint8_t *bytes = (const uint8_t *)[rtf_data bytes];
    if (bytes[0] == '{' && bytes[1] == '\\' && bytes[2] == 'r' &&
        bytes[3] == 't' && bytes[4] == 'f') rtf_ok = 1;
    if (rtf_ok) {
      NSAttributedString *parsed =
        [[[NSAttributedString alloc] initWithRTF:rtf_data
          documentAttributes:NULL] autorelease];
      if (parsed != nil) {
        parsed_length = (long)[parsed length];
        if ([parsed length] > 30 &&
            sgp_ax_rtf_font_matches(parsed, 0, 16, YES, NO, @"Menlo") &&
            sgp_ax_rtf_font_matches(parsed, 7, 13, NO, YES, @"Menlo") &&
            sgp_ax_rtf_font_matches(parsed, 30, 14, YES, YES, @"Menlo")) {
          rtf_styled = 1;
        }
      }
    }
  }
  NSInteger insertion_line = [view accessibilityInsertionPointLineNumber];
  [out appendFormat:@"axmulti label=%@ count=%lu visible=%lu,%lu line_at=%ld line0=%lu,%lu line1=%lu,%lu line5=%lu,%lu line9=%lu,%lu beyond=%d theta_bounds=%.1f,%.1f,%.1f,%.1f theta_visible=%d bounds_frame_ok=%d hidden_empty=%d hit=%lu,%lu position_ok=%d insertion_line=%ld rtf_ok=%d rtf_styled=%d rtf_bytes=%lu rtf_count=%ld\n",
    label, (unsigned long)length,
    (unsigned long)visible.location, (unsigned long)visible.length,
    (long)line_at,
    (unsigned long)line0.location, (unsigned long)line0.length,
    (unsigned long)line1.location, (unsigned long)line1.length,
    (unsigned long)line5.location, (unsigned long)line5.length,
    (unsigned long)line9.location, (unsigned long)line9.length,
    beyond.location == NSNotFound ? 1 : 0,
    (double)theta_local.origin.x, (double)theta_local.origin.y,
    (double)theta_local.size.width, (double)theta_local.size.height,
    theta_visible, bounds_frame_ok, hidden_empty,
    (unsigned long)hit.location, (unsigned long)hit.length, position_ok,
    (long)insertion_line, rtf_ok, rtf_styled,
    (unsigned long)(rtf_data != nil ? [rtf_data length] : 0), parsed_length];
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
  NSString *help = [view accessibilityHelp];
  if (help == nil) help = @"";
  NSString *language = [view accessibilityLanguage];
  if (language == nil) language = @"";
  NSString *role_description = [view accessibilityRoleDescription];
  int role_description_ok = role_description != nil &&
    [role_description length] > 0 ? 1 : 0;
  int enabled = [view accessibilityEnabled] ? 1 : 0;
  int focused = [view accessibilityFocused] ? 1 : 0;
  int window_ok = [view accessibilityWindow] != nil ? 1 : 0;
  [out appendFormat:@"ax role=%@ subrole=%@ label=%@ actions=%@ frame=%.0f,%.0f,%.0f,%.0f value=%@\n",
    role, subrole, label, action_list, frame.origin.x, frame.origin.y,
    frame.size.width, frame.size.height, value];
  [out appendFormat:@"axmeta role=%@ label=%@ enabled=%d focused=%d help=%@ language=%@ role_desc_ok=%d window_ok=%d\n",
    role, label, enabled, focused, help, language, role_description_ok,
    window_ok];
  NSArray *ax_children = [view accessibilityChildren];
  for (NSUInteger ai = 0; ai < [ax_children count]; ai++) {
    id child = [ax_children objectAtIndex:ai];
    if (![child isKindOfClass:[SGAXListItem class]]) continue;
    SGAXListItem *item = (SGAXListItem *)child;
    NSRect item_frame = [item accessibilityFrameInParentSpace];
    [out appendFormat:@"axitem role=%@ label=%@ selected=%d index=%ld parent_ok=%d frame=%.0f,%.0f,%.0f,%.0f\n",
      [item accessibilityRole], [item accessibilityLabel],
      [item isAccessibilitySelected] ? 1 : 0, (long)[item sgItemIndex],
      [item accessibilityParent] == view ? 1 : 0,
      (double)item_frame.origin.x, (double)item_frame.origin.y,
      (double)item_frame.size.width, (double)item_frame.size.height];
  }
  if ([role isEqualToString:NSAccessibilityListRole] ||
      [role isEqualToString:NSAccessibilityTabGroupRole]) {
    NSArray *selected_children = [view accessibilitySelectedChildren];
    NSString *selected_label = @"";
    if ([selected_children count] > 0) {
      id first = [selected_children objectAtIndex:0];
      if ([first isKindOfClass:[SGAXListItem class]])
        selected_label = [(SGAXListItem *)first accessibilityLabel];
      if (selected_label == nil) selected_label = @"";
    }
    [out appendFormat:@"axlist label=%@ rows=%ld selected=%ld selected_label=%@ children=%lu selected_count=%lu\n",
      label, (long)[view accessibilityRowCount],
      (long)[view sgAccessSelectedIndex], selected_label,
      (unsigned long)[ax_children count],
      (unsigned long)[selected_children count]];
  }
  if ([value isKindOfClass:[NSString class]] && [value length] > 0) {
    NSRange first_style = [view accessibilityStyleRangeForIndex:0];
    if (first_style.length > 0 && first_style.location != NSNotFound) {
      NSRect first_bounds = [view accessibilityBoundsForRange:first_style];
      NSAttributedString *styled_attr =
        [view sgStyledAttributedStringForRange:first_style];
      NSString *plain_sub = [(NSString *)value substringWithRange:first_style];
      NSDictionary *plain_attrs = [NSDictionary dictionaryWithObject:
        [NSFont systemFontOfSize:12] forKey:NSFontAttributeName];
      CGFloat styled_width = styled_attr != nil ? [styled_attr size].width : 0.0;
      CGFloat plain_width = [plain_sub sizeWithAttributes:plain_attrs].width;
      int width_ok = styled_width > 0.0 &&
        fabs(styled_width - plain_width) > 0.5 ? 1 : 0;
      [out appendFormat:@"axstyled label=%@ range=%lu,%lu width=%.1f plain=%.1f width_ok=%d height=%.1f\n",
        label, (unsigned long)first_style.location,
        (unsigned long)first_style.length, (double)styled_width,
        (double)plain_width, width_ok, (double)first_bounds.size.height];
    }
    NSUInteger length = [(NSString *)value length];
    NSUInteger index = 0;
    while (index < length) {
      NSRange run = [view accessibilityStyleRangeForIndex:(NSInteger)index];
      if (run.length == 0 || run.location > index ||
          NSMaxRange(run) <= index) break;
      NSAttributedString *attr =
        [view accessibilityAttributedStringForRange:run];
      NSDictionary *font = nil;
      BOOL bold = NO;
      BOOL italic = NO;
      BOOL underline = NO;
      BOOL strikethrough = NO;
      NSInteger position = 0;
      int color_rgb = 0;
      int background_rgb = 0xffffff;
      if (attr != nil && [attr length] > 0) {
        font = [attr attribute:NSAccessibilityFontTextAttribute atIndex:0
          effectiveRange:NULL];
        id bold_value = [attr attribute:SGP_AXFontBoldAttribute
          atIndex:0 effectiveRange:NULL];
        id italic_value = [attr attribute:SGP_AXFontItalicAttribute
          atIndex:0 effectiveRange:NULL];
        bold = bold_value != nil && [bold_value boolValue];
        italic = italic_value != nil && [italic_value boolValue];
        id underline_value = [attr attribute:NSAccessibilityUnderlineTextAttribute
          atIndex:0 effectiveRange:NULL];
        id strike_value = [attr attribute:NSAccessibilityStrikethroughTextAttribute
          atIndex:0 effectiveRange:NULL];
        id position_value = [attr attribute:NSAccessibilitySuperscriptTextAttribute
          atIndex:0 effectiveRange:NULL];
        underline = underline_value != nil && [underline_value intValue] != 0;
        strikethrough = strike_value != nil && [strike_value boolValue];
        position = position_value != nil ? (NSInteger)[position_value intValue] : 0;
        id color_value = [attr attribute:NSAccessibilityForegroundColorTextAttribute
          atIndex:0 effectiveRange:NULL];
        if (color_value != nil && [color_value isKindOfClass:[NSColor class]]) {
          NSColor *resolved = [(NSColor *)color_value
            colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
          if (resolved == nil) resolved = (NSColor *)color_value;
          int red = (int)lround([resolved redComponent] * 255.0);
          int green = (int)lround([resolved greenComponent] * 255.0);
          int blue = (int)lround([resolved blueComponent] * 255.0);
          if (red < 0) red = 0;
          if (red > 255) red = 255;
          if (green < 0) green = 0;
          if (green > 255) green = 255;
          if (blue < 0) blue = 0;
          if (blue > 255) blue = 255;
          color_rgb = (red << 16) | (green << 8) | blue;
        }
        id background_value = [attr attribute:NSAccessibilityBackgroundColorTextAttribute
          atIndex:0 effectiveRange:NULL];
        if (background_value != nil &&
            [background_value isKindOfClass:[NSColor class]]) {
          NSColor *resolved = [(NSColor *)background_value
            colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
          if (resolved == nil) resolved = (NSColor *)background_value;
          int red = (int)lround([resolved redComponent] * 255.0);
          int green = (int)lround([resolved greenComponent] * 255.0);
          int blue = (int)lround([resolved blueComponent] * 255.0);
          if (red < 0) red = 0;
          if (red > 255) red = 255;
          if (green < 0) green = 0;
          if (green > 255) green = 255;
          if (blue < 0) blue = 0;
          if (blue > 255) blue = 255;
          background_rgb = (red << 16) | (green << 8) | blue;
        }
      }
      NSString *family = font != nil ?
        [font objectForKey:NSAccessibilityFontFamilyKey] : nil;
      if (family == nil && font != nil)
        family = [font objectForKey:NSAccessibilityFontNameKey];
      if (family == nil) family = @"";
      double size = font != nil ?
        [[font objectForKey:NSAccessibilityFontSizeKey] doubleValue] : 0.0;
      [out appendFormat:@"axattrs label=%@ start=%lu end=%lu size=%.0f bold=%d italic=%d family=%@ underline=%d strike=%d position=%ld color=%06x bg=%06x\n",
        label, (unsigned long)run.location, (unsigned long)NSMaxRange(run),
        size, bold ? 1 : 0, italic ? 1 : 0, family, underline ? 1 : 0,
        strikethrough ? 1 : 0, (long)position, (unsigned int)color_rgb,
        (unsigned int)background_rgb];
      index = NSMaxRange(run);
    }
  }
  if ([value isKindOfClass:[NSString class]] && [value length] > 0) {
    NSString *string_value = (NSString *)value;
    NSUInteger value_length = [string_value length];
    NSInteger char_count = [view accessibilityNumberOfCharacters];
    NSRange selection = [view accessibilitySelectedTextRange];
    NSString *selected = [view accessibilitySelectedText];
    if (selected == nil) selected = @"";
    NSUInteger sample_length = value_length < 5 ? value_length : 5;
    NSRange sample_range = NSMakeRange(0, sample_length);
    NSString *sliced = [view accessibilityStringForRange:sample_range];
    if (sliced == nil) sliced = @"";
    NSInteger sample_index = value_length > 5 ? 5 : 0;
    NSRange index_range = [view accessibilityRangeForIndex:sample_index];
    [view setAccessibilitySelectedTextRange:sample_range];
    NSRange probe_range = [view accessibilitySelectedTextRange];
    NSString *probe_text = [view accessibilitySelectedText];
    if (probe_text == nil) probe_text = @"";
    [view setAccessibilitySelectedTextRange:selection];
    int multi_ranges_ok = 0;
    int multi_overlap_rejected = 0;
    NSArray *original_ranges =
      [[view accessibilitySelectedTextRanges] retain];
    if (value_length >= 7) {
      NSArray *multi = [NSArray arrayWithObjects:
        [NSValue valueWithRange:NSMakeRange(4, 3)],
        [NSValue valueWithRange:NSMakeRange(0, 2)], nil];
      [view setAccessibilitySelectedTextRanges:multi];
      NSArray *got = [view accessibilitySelectedTextRanges];
      if ([got count] == 2) {
        NSRange first = [[got objectAtIndex:0] rangeValue];
        NSRange second = [[got objectAtIndex:1] rangeValue];
        multi_ranges_ok = first.location == 0 && first.length == 2 &&
          second.location == 4 && second.length == 3;
      }
      NSArray *overlap = [NSArray arrayWithObjects:
        [NSValue valueWithRange:NSMakeRange(1, 2)],
        [NSValue valueWithRange:NSMakeRange(2, 2)], nil];
      [view setAccessibilitySelectedTextRanges:overlap];
      NSArray *after_bad = [view accessibilitySelectedTextRanges];
      if ([after_bad count] == 2) {
        NSRange first = [[after_bad objectAtIndex:0] rangeValue];
        NSRange second = [[after_bad objectAtIndex:1] rangeValue];
        multi_overlap_rejected = first.location == 0 && first.length == 2 &&
          second.location == 4 && second.length == 3;
      }
    }
    [view setAccessibilitySelectedTextRanges:original_ranges];
    [original_ranges release];
    [out appendFormat:@"axread label=%@ count=%ld selection=%lu,%lu selected=%@ probe_selection=%lu,%lu probe_text=%@ string=%@ index_at=%ld index_range=%lu,%lu multi_ranges_ok=%d multi_overlap_rejected=%d\n",
      label, (long)char_count, (unsigned long)selection.location,
      (unsigned long)selection.length, selected,
      (unsigned long)probe_range.location, (unsigned long)probe_range.length,
      probe_text, sliced, (long)sample_index,
      (unsigned long)index_range.location,
      (unsigned long)index_range.length, multi_ranges_ok,
      multi_overlap_rejected];
    NSRange visible = [view accessibilityVisibleCharacterRange];
    NSInteger line_at = [view accessibilityLineForIndex:sample_index];
    NSRange line_range = [view accessibilityRangeForLine:0];
    NSRect local_bounds = [view accessibilityBoundsForRange:sample_range];
    NSRect screen_frame = [view accessibilityFrameForRange:sample_range];
    int frame_ok = local_bounds.size.width > 0.0 &&
      local_bounds.size.height > 0.0 && screen_frame.size.width > 0.0 &&
      screen_frame.size.height > 0.0 &&
      fabs(screen_frame.size.width - local_bounds.size.width) < 0.01 &&
      fabs(screen_frame.size.height - local_bounds.size.height) < 0.01;
    [out appendFormat:@"axrange label=%@ visible=%lu,%lu line_at=%ld line=%ld line_range=%lu,%lu frame_ok=%d bounds=%.1f,%.1f,%.1f,%.1f frame=%.1f,%.1f,%.1f,%.1f\n",
      label, (unsigned long)visible.location,
      (unsigned long)visible.length, (long)sample_index, (long)line_at,
      (unsigned long)line_range.location, (unsigned long)line_range.length,
      frame_ok, (double)local_bounds.origin.x, (double)local_bounds.origin.y,
      (double)local_bounds.size.width, (double)local_bounds.size.height,
      (double)screen_frame.origin.x, (double)screen_frame.origin.y,
      (double)screen_frame.size.width, (double)screen_frame.size.height];
    NSData *rtf_data = [view accessibilityRTFForRange:sample_range];
    int rtf_ok = 0;
    if (rtf_data != nil && [rtf_data length] >= 5) {
      const uint8_t *bytes = (const uint8_t *)[rtf_data bytes];
      rtf_ok = bytes[0] == '{' && bytes[1] == '\\' && bytes[2] == 'r' &&
        bytes[3] == 't' && bytes[4] == 'f';
    }
    NSRect char_frame = [view accessibilityFrameForRange:NSMakeRange(1, 1)];
    NSPoint char_mid = NSMakePoint(NSMidX(char_frame), NSMidY(char_frame));
    NSRange position_range = [view accessibilityRangeForPosition:char_mid];
    int position_ok = position_range.location == 1 &&
      position_range.length == 1;
    NSInteger insertion_line = [view accessibilityInsertionPointLineNumber];
    [out appendFormat:@"axparam label=%@ insertion_line=%ld rtf_ok=%d rtf_bytes=%lu position_ok=%d position_range=%lu,%lu\n",
      label, (long)insertion_line, rtf_ok,
      (unsigned long)(rtf_data != nil ? [rtf_data length] : 0),
      position_ok, (unsigned long)position_range.location,
      (unsigned long)position_range.length];
    if ([label isEqualToString:@"Multiline"]) {
      sgp_ax_snapshot_multiline(view, label, string_value, out);
    }
  }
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
    id focused_ui = [handle->view accessibilityFocusedUIElement];
    NSString *focused_label = @"";
    if ([focused_ui isKindOfClass:[SGView class]]) {
      NSString *value = [(SGView *)focused_ui accessibilityLabel];
      if (value != nil) focused_label = value;
    }
    [text appendFormat:@"axfocus label=%@\n", focused_label];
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

static id sgp_ax_find_element(SGView *view, NSString *label, int depth) {
  if (view == nil || [view isHidden] || depth > 32) return nil;
  if ([[view accessibilityLabel] isEqualToString:label]) return view;
  NSArray *children = [view accessibilityChildren];
  for (NSUInteger i = 0; i < [children count]; i++) {
    id child = [children objectAtIndex:i];
    if ([child isKindOfClass:[SGView class]]) {
      id found = sgp_ax_find_element((SGView *)child, label, depth + 1);
      if (found != nil) return found;
    } else if ([child isKindOfClass:[SGAXListItem class]]) {
      NSString *item_label = [(SGAXListItem *)child accessibilityLabel];
      if (item_label != nil && [item_label isEqualToString:label])
        return child;
    }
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
    id element = sgp_ax_find_element(handle->view, target, 0);
    if (element == nil) { [target release]; return -1; }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSArray *actions = [element accessibilityActionNames];
#pragma clang diagnostic pop
    BOOL supported = [actions containsObject:NSAccessibilityPressAction];
    if (!supported) { [target release]; return -1; }
    BOOL pressed = [element accessibilityPerformPress];
    if (!pressed) { [target release]; return -1; }
    [target release];
  }
  return 0;
}

int64_t sgp_test_ax_focus(int64_t platform, int64_t window,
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
    BOOL already_focused = [view accessibilityFocused];
    [target release];
    if (already_focused) return 2;
    g_ax_focus_pending = 0;
    BOOL requested = [view sgRequestAccessibilityFocus];
    if (!requested || !g_ax_focus_pending) return -1;
  }
  return 0;
}

int64_t sgp_window_accessible_items(int64_t platform, int64_t window,
                                     const uint8_t *packed, int64_t length) {
  (void)platform;
  if (length < 0 || length > 65536 || (length > 0 && packed == 0))
    return -1;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil) return -1;
  @autoreleasepool {
    [handle->view sgSetAccessibleItems:(const char *)packed length:length];
  }
  return 0;
}

int64_t sgp_window_accessible_text(int64_t platform, int64_t window,
                                   const uint8_t *text, int64_t length,
                                   int64_t caret) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || length < 0 ||
      (length > 0 && text == 0)) return -1;
  @autoreleasepool {
    NSString *value = length == 0 ? @"" :
      sgp_nsstring((const char *)text, length);
    if (value == nil) return -1;
    [handle->view sgSetAccessibleValue:value];
    NSUInteger caret_unit = 0;
    if (caret > 0) {
      if (!sgp_ax_utf16_offset_for_codepoints(value, (int)caret,
          &caret_unit)) caret_unit = 0;
    } else if (caret < 0) {
      caret_unit = 0;
    }
    [handle->view sgSetAccessibleSelection:NSMakeRange(caret_unit, 0)];
    if (length > 0) [value release];
  }
  return 0;
}

static int sgp_ax_style_int(const char *text, int *out) {
  if (text == 0 || text[0] == 0) return 0;
  char *end = 0;
  long value = strtol(text, &end, 10);
  if (end == text || *end != 0 || value < -2147483647L ||
      value > 2147483647L) return 0;
  *out = (int)value;
  return 1;
}

static int sgp_ax_style_token_rank(const char *token, size_t length) {
  if ((length == 6 && strncmp(token, "italic", 6) == 0) ||
      (length == 7 && strncmp(token, "oblique", 7) == 0)) return 1;
  if (length == 9 && strncmp(token, "underline", 9) == 0) return 2;
  if (length == 13 && strncmp(token, "strikethrough", 13) == 0) return 3;
  if ((length == 11 && strncmp(token, "superscript", 11) == 0) ||
      (length == 9 && strncmp(token, "subscript", 9) == 0)) return 4;
  return 0;
}

static int sgp_ax_style_tokens_valid(const char *style) {
  if (style == 0) return 0;
  if (strcmp(style, "normal") == 0) return 1;
  int last = 0;
  int count = 0;
  const char *cursor = style;
  while (*cursor != 0) {
    const char *start = cursor;
    while (*cursor != 0 && *cursor != '-') cursor++;
    size_t length = (size_t)(cursor - start);
    if (length == 0) return 0;
    int rank = sgp_ax_style_token_rank(start, length);
    if (rank == 0 || rank <= last) return 0;
    last = rank;
    count++;
    if (*cursor == '-') {
      cursor++;
      if (*cursor == 0) return 0;
    }
  }
  return count > 0;
}

static int sgp_ax_utf16_offset_for_codepoints(NSString *text,
    int codepoints, NSUInteger *out) {
  NSUInteger units = [text length];
  int count = 0;
  NSUInteger i = 0;
  while (i < units) {
    if (count == codepoints) { *out = i; return 1; }
    unichar first = [text characterAtIndex:i];
    if (first >= 0xD800 && first <= 0xDBFF && i + 1 < units) {
      unichar second = [text characterAtIndex:i + 1];
      if (second >= 0xDC00 && second <= 0xDFFF) i += 2;
      else i += 1;
    } else {
      i += 1;
    }
    count++;
  }
  if (count == codepoints) { *out = units; return 1; }
  return 0;
}

int64_t sgp_window_accessible_styles(int64_t platform, int64_t window,
                                     const uint8_t *packed,
                                     int64_t packed_len) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->view == nil || packed_len < 0 ||
      packed_len >= 16384 || (packed_len > 0 && packed == 0)) return -1;
  char copy[16384];
  if (packed_len > 0)
    memcpy(copy, packed, (size_t)packed_len);
  copy[packed_len] = 0;
  @autoreleasepool {
    NSString *value = [handle->view accessibilityValue];
    if (![value isKindOfClass:[NSString class]]) value = @"";
    NSMutableArray *styles = [NSMutableArray array];
    if (packed_len > 0) {
      int previous_end = -1;
      char *cursor = copy;
      while (*cursor != 0) {
        char *line = cursor;
        while (*cursor != 0 && *cursor != '\n') cursor++;
        if (*cursor == '\n') { *cursor = 0; cursor++; }
        char *fields[8];
        int field_count = 0;
        char *field = line;
        fields[field_count++] = field;
        for (char *scan = line; *scan != 0; scan++) {
          if (*scan == '\t') {
            *scan = 0;
            if (field_count >= 8) return -1;
            fields[field_count++] = scan + 1;
          }
        }
        if (field_count != 8) return -1;
        int start = 0, end = 0, size = 0, weight = 0, color = -1, background = -1;
        if (!sgp_ax_style_int(fields[0], &start) ||
            !sgp_ax_style_int(fields[1], &end) ||
            !sgp_ax_style_int(fields[3], &size) ||
            !sgp_ax_style_int(fields[4], &weight) ||
            !sgp_ax_style_int(fields[6], &color) ||
            !sgp_ax_style_int(fields[7], &background)) return -1;
        const char *family_text = fields[2];
        const char *style_text = fields[5];
        size_t family_length = strlen(family_text);
        if (start < 0 || end <= start || size < 1 || size > 256 ||
            weight < 1 || weight > 1000 || color < -1 || color > 16777215 ||
            background < -1 || background > 16777215 ||
            family_length == 0 || family_length >= 64 ||
            !sgp_ax_style_tokens_valid(style_text)) return -1;
        if (previous_end >= 0 && start < previous_end) return -1;
        previous_end = end;
        NSUInteger start_unit = 0, end_unit = 0;
        if (!sgp_ax_utf16_offset_for_codepoints(value, start, &start_unit) ||
            !sgp_ax_utf16_offset_for_codepoints(value, end, &end_unit) ||
            end_unit <= start_unit) return -1;
        NSString *family = sgp_nsstring(family_text, (int64_t)family_length);
        if (family == nil) return -1;
        NSDictionary *entry = [NSDictionary dictionaryWithObjectsAndKeys:
          [NSNumber numberWithUnsignedInteger:start_unit], @"start",
          [NSNumber numberWithUnsignedInteger:end_unit], @"end",
          family, @"family",
          [NSNumber numberWithInt:size], @"size",
          [NSNumber numberWithInt:weight], @"weight",
          [NSString stringWithUTF8String:style_text], @"style",
          [NSNumber numberWithInt:color], @"color",
          [NSNumber numberWithInt:background], @"background", nil];
        [family release];
        [styles addObject:entry];
        if (*cursor == 0) break;
      }
    }
    [handle->view sgSetAccessibleStyles:styles];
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
    kill(terminal->pid, terminate ? SIGKILL : SIGHUP);
    // Bounded reap: a shell that changed its process group must not hang the
    // UI thread in a blocking waitpid.
    int status = 0;
    int attempts = 0;
    while (attempts < 200) {
      pid_t waited = waitpid(terminal->pid, &status, WNOHANG);
      if (waited == terminal->pid) break;
      if (waited < 0 && errno != EINTR) break;
      usleep(10000);
      attempts++;
    }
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
