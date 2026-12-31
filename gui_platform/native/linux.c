/* linux.c — Xlib/Xft shim for seed-libs/gui_platform on Linux.
 *
 * The Seed FFI carries at most six integer/pointer scalars and no callbacks
 * or structs. This shim owns Xlib types, flattens each XEvent into scalars,
 * and keeps handles opaque. Build:
 *   gcc -O2 -fPIC -shared -Wl,-soname,libseed_gui_linux.so.1 \
 *       -I/usr/include/freetype2 -o libseed_gui_linux.so.1 linux.c \
 *       -lX11 -lXft -lfontconfig
 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <fontconfig/fontconfig.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include "linux_accessibility.inc"
#include "linux_ime.inc"
#include "linux_text.inc"

static int64_t last_window;
static int64_t last_x;
static int64_t last_y;
static int64_t last_key;
static int64_t last_char;
#define SGP_TERMINAL_COPY_CHAR 0x110001
#define SGP_TERMINAL_PASTE_CHAR 0x110002
static XFontSet fontset;
static XftFont *xft_font;
static XftColor xft_color;
static int xft_ready;
typedef struct SGPTopWindow {
  Window window;
  int64_t width;
  int64_t height;
} SGPTopWindow;
static SGPTopWindow g_top_windows[64];
static int g_top_window_count;

static void sgp_clip_drop(Display *d);

static uint32_t utf8_first_codepoint(const unsigned char *text, int length) {
  if (length <= 0 || text == 0) return 0;
  unsigned char c = text[0];
  if (c < 0x80) return (uint32_t)c;
  if ((c & 0xe0) == 0xc0 && length >= 2) {
    return (uint32_t)(((c & 0x1f) << 6) | (text[1] & 0x3f));
  }
  if ((c & 0xf0) == 0xe0 && length >= 3) {
    return (uint32_t)(((c & 0x0f) << 12) | ((text[1] & 0x3f) << 6) |
                      (text[2] & 0x3f));
  }
  if ((c & 0xf8) == 0xf0 && length >= 4) {
    return (uint32_t)(((c & 0x07) << 18) | ((text[1] & 0x3f) << 12) |
                      ((text[2] & 0x3f) << 6) | (text[3] & 0x3f));
  }
  return (uint32_t)c;
}

static int sgp_top_find(Window window) {
  for (int i = 0; i < g_top_window_count; i++) {
    if (g_top_windows[i].window == window) return i;
  }
  return -1;
}

static void sgp_top_remove(Window window) {
  int index = sgp_top_find(window);
  if (index < 0) return;
  for (int i = index + 1; i < g_top_window_count; i++) {
    g_top_windows[i - 1] = g_top_windows[i];
  }
  g_top_window_count--;
}

int64_t sgp_open(void) {
  setlocale(LC_ALL, "");
  XSetLocaleModifiers("");
  fontset = 0;
  xft_font = 0;
  xft_ready = 0;
  Display *display = XOpenDisplay(0);
  if (display != 0) {
    sgp_acc_init();
    sgp_ime_init();
  }
  return (int64_t)(uintptr_t)display;
}

int64_t sgp_close(int64_t platform) {
  if (platform == 0) return 0;
  Display *d = (Display *)(uintptr_t)platform;
  sgp_ime_shutdown();
  sgp_acc_shutdown();
  sgp_clip_drop(d);
  if (xft_font) {
    XftFontClose(d, xft_font);
    xft_font = 0;
  }
  if (fontset) {
    XFreeFontSet(d, fontset);
    fontset = 0;
  }
  xft_ready = 0;
  return XCloseDisplay(d);
}

int64_t sgp_flush(int64_t platform) {
  Display *d = (Display *)(uintptr_t)platform;
  XFlush(d);
  return 0;
}

int64_t sgp_dpi(int64_t platform) {
  Display *d = (Display *)(uintptr_t)platform;
  int screen = DefaultScreen(d);
  int mm = DisplayWidthMM(d, screen);
  if (mm <= 0) return 96;
  double dpi = (double)DisplayWidth(d, screen) * 25.4 / (double)mm;
  if (dpi < 1.0 || dpi > 1000.0) return 96;
  return (int64_t)(dpi + 0.5);
}

int64_t sgp_window_create(int64_t platform, int64_t parent, int64_t x,
                          int64_t y, int64_t width, int64_t height) {
  Display *d = (Display *)(uintptr_t)platform;
  Window host = parent == 0 ? XDefaultRootWindow(d) : (Window)(uintptr_t)parent;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  Window window = XCreateSimpleWindow(d, host, (int)x, (int)y,
      (unsigned int)width, (unsigned int)height, 0, 0, 0xffffff);
  XSelectInput(d, window, ExposureMask | StructureNotifyMask | FocusChangeMask |
      ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask);
  sgp_acc_node_create((int64_t)(uintptr_t)window,
    parent == 0 ? 0 : (int64_t)(uintptr_t)parent, parent == 0);
  sgp_acc_node_bounds((int64_t)(uintptr_t)window, (int)x, (int)y,
    (int)width, (int)height);
  if (parent == 0 && g_top_window_count < 64) {
    g_top_windows[g_top_window_count].window = window;
    g_top_windows[g_top_window_count].width = width;
    g_top_windows[g_top_window_count].height = height;
    g_top_window_count++;
  }
  return (int64_t)(uintptr_t)window;
}

int64_t sgp_window_destroy(int64_t platform, int64_t window) {
  if (window == 0) return 0;
  Display *d = (Display *)(uintptr_t)platform;
  sgp_top_remove((Window)(uintptr_t)window);
  sgp_acc_node_destroy((int64_t)(uintptr_t)window);
  XDestroyWindow(d, (Window)(uintptr_t)window);
  XFlush(d);
  return 0;
}

int64_t sgp_window_show(int64_t platform, int64_t window, int64_t visible) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  if (visible) XMapWindow(d, w);
  else XUnmapWindow(d, w);
  sgp_acc_node_visible((int64_t)(uintptr_t)window, visible != 0);
  XFlush(d);
  return 0;
}

int64_t sgp_window_move(int64_t platform, int64_t window, int64_t x, int64_t y,
                        int64_t width, int64_t height) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  XMoveResizeWindow(d, w, (int)x, (int)y, (unsigned int)width,
                    (unsigned int)height);
  sgp_acc_node_bounds((int64_t)(uintptr_t)window, (int)x, (int)y,
    (int)width, (int)height);
  return 0;
}

static int64_t sgp_unpack_i32(const uint8_t *data) {
  uint32_t value = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
    ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
  return (int64_t)(int32_t)value;
}

int64_t sgp_window_fill_rect(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  if (packed == 0 || length != 20 || window == 0) return -1;
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  int x = (int)sgp_unpack_i32(packed + 0);
  int y = (int)sgp_unpack_i32(packed + 4);
  int width = (int)sgp_unpack_i32(packed + 8);
  int height = (int)sgp_unpack_i32(packed + 12);
  int64_t rgb = sgp_unpack_i32(packed + 16) & 0xFFFFFF;
  if (width < 1 || height < 1 || width > 32768 || height > 32768) return -1;
  GC gc = XCreateGC(d, w, 0, 0);
  if (gc == 0) return -1;
  XSetForeground(d, gc, (unsigned long)rgb);
  XFillRectangle(d, w, gc, x, y, (unsigned int)width, (unsigned int)height);
  XFreeGC(d, gc);
  XFlush(d);
  return 0;
}

int64_t sgp_window_fill(int64_t platform, int64_t window, int64_t rgb) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  XSetWindowBackground(d, w, (unsigned long)rgb);
  XClearWindow(d, w);
  return 0;
}

// XSetInputFocus raises BadMatch (fatal by default) when the window is not
// viewable yet, which happens when the app focuses a widget right after the
// window is mapped. Skip the request until the window is viewable.
static void sgp_set_focus_if_viewable(Display *d, Window w) {
  XWindowAttributes attributes;
  if (XGetWindowAttributes(d, w, &attributes) == 0) return;
  if (attributes.map_state != IsViewable) return;
  XSetInputFocus(d, w, RevertToPointerRoot, CurrentTime);
}

int64_t sgp_window_focus(int64_t platform, int64_t window) {
  Display *d = (Display *)(uintptr_t)platform;
  sgp_set_focus_if_viewable(d, (Window)(uintptr_t)window);
  sgp_acc_node_active((int64_t)(uintptr_t)window, 1);
  XFlush(d);
  return 0;
}

int64_t sgp_window_close_protocol(int64_t platform, int64_t window) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  Atom atom = XInternAtom(d, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(d, w, &atom, 1);
  return 0;
}

int64_t sgp_window_title(int64_t platform, int64_t window,
                         const uint8_t *title, int64_t length) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  if (title == 0 || length < 0) return -1;
  char *buffer = malloc((size_t)length + 1);
  if (buffer == 0) return -1;
  for (int64_t i = 0; i < length; i++) buffer[i] = (char)title[i];
  buffer[length] = 0;
  XStoreName(d, w, buffer);
  sgp_acc_node_title((int64_t)(uintptr_t)window, buffer, (int)length);
  free(buffer);
  return 0;
}

int64_t sgp_window_accessible(int64_t platform, int64_t window,
                              const uint8_t *packed, int64_t packed_len) {
  (void)platform;
  if (packed == 0 || packed_len <= 0) return -1;
  return sgp_acc_node_metadata(window, (const char *)packed, packed_len);
}

int64_t sgp_window_accessible_state(int64_t platform, int64_t window,
                                    int64_t flags, int64_t actions) {
  (void)platform;
  return sgp_acc_node_state(window, (int)flags, (int)actions);
}

int64_t sgp_window_accessible_text(int64_t platform, int64_t window,
                                   const uint8_t *text, int64_t length,
                                   int64_t caret) {
  (void)platform;
  return sgp_acc_node_text(window, (const char *)text, length, (int)caret);
}

int64_t sgp_window_accessible_styles(int64_t platform, int64_t window,
                                     const uint8_t *packed, int64_t length) {
  (void)platform;
  return sgp_acc_node_styles(window, (const char *)packed, length);
}

int64_t sgp_window_accessible_items(int64_t platform, int64_t window,
                                    const uint8_t *packed, int64_t length) {
  (void)platform;
  return sgp_acc_node_items(window, (const char *)packed, length);
}

int64_t sgp_window_accessible_scroll(int64_t platform, int64_t window,
                                     int64_t top, int64_t left) {
  (void)platform;
  return sgp_acc_node_text_scroll(window, (int)top, (int)left);
}

int64_t sgp_window_accessible_relations(int64_t platform, int64_t window,
                                        const uint8_t *packed,
                                        int64_t length) {
  (void)platform;
  return sgp_acc_node_relations(window, (const char *)packed, length);
}

int64_t sgp_event_ime_text(int64_t platform, uint8_t *out, int64_t capacity) {
  (void)platform;
  const char *text = sgp_acc_event_text();
  int64_t length = (int64_t)strlen(text);
  if (length >= capacity) return -2;
  if (length > 0) memcpy(out, text, (size_t)length);
  if (capacity > 0) out[length] = 0;
  return length;
}

int64_t sgp_event_ime_cursor(int64_t platform) {
  (void)platform;
  return (int64_t)sgp_acc_event_cursor();
}

/* --- Clipboard ---------------------------------------------------------- */
/* One hidden owner window per X display; sgp_next_event services
 * SelectionRequest so other clients can read what Seed placed on CLIPBOARD. */
#define SGP_CLIP_MAX 65536
typedef struct SGPClip {
  Display *display;
  Window window;
  Atom clipboard;
  Atom utf8;
  Atom text;
  Atom targets;
  Atom property;
  char *content;
  size_t length;
  int has;
} SGPClip;

static SGPClip g_clips[4];
static int g_clip_count;

static SGPClip *sgp_clip_for(Display *d) {
  for (int i = 0; i < g_clip_count; i++) {
    if (g_clips[i].display == d) return &g_clips[i];
  }
  if (g_clip_count >= 4) return 0;
  SGPClip *c = &g_clips[g_clip_count++];
  memset(c, 0, sizeof(*c));
  c->display = d;
  c->clipboard = XInternAtom(d, "CLIPBOARD", False);
  c->utf8 = XInternAtom(d, "UTF8_STRING", False);
  c->text = XInternAtom(d, "TEXT", False);
  c->targets = XInternAtom(d, "TARGETS", False);
  c->property = XInternAtom(d, "SEED_GUI_CLIPBOARD", False);
  c->window = XCreateSimpleWindow(d, RootWindow(d, DefaultScreen(d)),
                                  0, 0, 1, 1, 0, 0, 0);
  return c->window == 0 ? 0 : c;
}

static void sgp_clip_drop(Display *d) {
  for (int i = 0; i < g_clip_count; i++) {
    if (g_clips[i].display == d) {
      if (g_clips[i].content != 0) free(g_clips[i].content);
      g_clips[i] = g_clips[g_clip_count - 1];
      g_clip_count--;
      return;
    }
  }
}

static int sgp_serve_selection(Display *d, XEvent *event) {
  if (event->type == SelectionRequest) {
    XSelectionRequestEvent *request = &event->xselectionrequest;
    SGPClip *clip = 0;
    for (int i = 0; i < g_clip_count; i++) {
      if (g_clips[i].display == d && g_clips[i].window == request->owner) {
        clip = &g_clips[i];
        break;
      }
    }
    XEvent reply;
    memset(&reply, 0, sizeof(reply));
    reply.xselection.type = SelectionNotify;
    reply.xselection.display = request->display;
    reply.xselection.requestor = request->requestor;
    reply.xselection.selection = request->selection;
    reply.xselection.target = request->target;
    reply.xselection.time = request->time;
    reply.xselection.property = None;
    if (clip != 0 && clip->has) {
      Atom property = request->property != None ? request->property
                                                : request->target;
      if (request->target == clip->targets) {
        Atom targets[3] = { clip->targets, clip->utf8, XA_STRING };
        XChangeProperty(d, request->requestor, property, XA_ATOM, 32,
                        PropModeReplace, (unsigned char *)targets, 3);
        reply.xselection.property = property;
      } else if (request->target == clip->utf8 ||
                 request->target == XA_STRING ||
                 request->target == clip->text) {
        Atom type = request->target == XA_STRING ? XA_STRING : clip->utf8;
        XChangeProperty(d, request->requestor, property, type, 8,
                        PropModeReplace,
                        (const unsigned char *)clip->content,
                        (int)clip->length);
        reply.xselection.property = property;
      }
    }
    XSendEvent(d, request->requestor, False, NoEventMask, &reply);
    XFlush(d);
    return 1;
  }
  if (event->type == SelectionClear) {
    for (int i = 0; i < g_clip_count; i++) {
      if (g_clips[i].display == d &&
          g_clips[i].window == event->xselectionclear.window) {
        g_clips[i].has = 0;
      }
    }
    return 1;
  }
  return 0;
}

int64_t sgp_clipboard_set(int64_t platform, const uint8_t *text,
                          int64_t length) {
  if (platform == 0 || length < 0 || length > SGP_CLIP_MAX ||
      (length > 0 && text == 0)) return -1;
  Display *d = (Display *)(uintptr_t)platform;
  SGPClip *clip = sgp_clip_for(d);
  if (clip == 0) return -1;
  char *copy = (char *)malloc((size_t)length + 1);
  if (copy == 0) return -1;
  if (length > 0) memcpy(copy, text, (size_t)length);
  copy[length] = 0;
  free(clip->content);
  clip->content = copy;
  clip->length = (size_t)length;
  clip->has = 1;
  XSetSelectionOwner(d, clip->clipboard, clip->window, CurrentTime);
  XFlush(d);
  if (XGetSelectionOwner(d, clip->clipboard) != clip->window) {
    clip->has = 0;
    return -1;
  }
  return 0;
}

int64_t sgp_clipboard_get(int64_t platform, uint8_t *out, int64_t capacity) {
  if (platform == 0 || out == 0 || capacity <= 0) return -1;
  Display *d = (Display *)(uintptr_t)platform;
  SGPClip *clip = sgp_clip_for(d);
  if (clip == 0) return -1;
  if (clip->has && XGetSelectionOwner(d, clip->clipboard) == clip->window) {
    if (clip->length > (size_t)capacity) return -2;
    if (clip->length > 0) memcpy(out, clip->content, clip->length);
    return (int64_t)clip->length;
  }
  XDeleteProperty(d, clip->window, clip->property);
  XConvertSelection(d, clip->clipboard, clip->utf8, clip->property,
                    clip->window, CurrentTime);
  XFlush(d);
  int fd = ConnectionNumber(d);
  for (int attempt = 0; attempt < 30; attempt++) {
    while (XPending(d) == 0) {
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(fd, &fds);
      struct timeval wait = { 0, 100000 };
      if (select(fd + 1, &fds, 0, 0, &wait) <= 0) break;
    }
    if (XPending(d) == 0) continue;
    XEvent event;
    XNextEvent(d, &event);
    if (event.type == SelectionRequest || event.type == SelectionClear) {
      sgp_serve_selection(d, &event);
      continue;
    }
    if (event.type != SelectionNotify ||
        event.xselection.requestor != clip->window ||
        event.xselection.selection != clip->clipboard) {
      continue;
    }
    if (event.xselection.property == None) return -1;
    Atom actual_type = 0;
    int actual_format = 0;
    unsigned long items = 0;
    unsigned long after = 0;
    unsigned char *data = 0;
    long request_length = (long)(capacity / 4 + 16);
    if (XGetWindowProperty(d, clip->window, clip->property, 0,
                           request_length, False, AnyPropertyType,
                           &actual_type, &actual_format, &items, &after,
                           &data) != Success) {
      return -1;
    }
    XDeleteProperty(d, clip->window, clip->property);
    if (actual_format != 8) {
      if (data != 0) XFree(data);
      return -1;
    }
    if (after != 0 || items > (unsigned long)capacity) {
      if (data != 0) XFree(data);
      return -2;
    }
    if (items > 0 && data != 0) memcpy(out, data, (size_t)items);
    if (data != 0) XFree(data);
    return (int64_t)items;
  }
  return -1;
}

int64_t sgp_window_pixel(int64_t platform, int64_t window, int64_t x,
                         int64_t y) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  // XGetImage on a not-yet-viewable window raises BadMatch and kills the
  // connection: wait (bounded) for the server to process the map first.
  XWindowAttributes attrs;
  memset(&attrs, 0, sizeof(attrs));
  int tries = 0;
  while (tries < 2000) {
    if (XGetWindowAttributes(d, w, &attrs) && attrs.map_state == IsViewable) {
      break;
    }
    XSync(d, False);
    usleep(1000);
    tries = tries + 1;
  }
  if (attrs.map_state != IsViewable) return -1;
  XImage *image = XGetImage(d, w, (int)x, (int)y, 1, 1, AllPlanes, ZPixmap);
  if (image == 0) return -1;
  unsigned long pixel = XGetPixel(image, 0, 0);
  XDestroyImage(image);
  XColor color;
  color.pixel = pixel;
  color.flags = DoRed | DoGreen | DoBlue;
  if (!XQueryColor(d, DefaultColormap(d, DefaultScreen(d)), &color)) {
    return (int64_t)pixel;
  }
  return ((int64_t)(color.red >> 8) << 16) |
         ((int64_t)(color.green >> 8) << 8) | (int64_t)(color.blue >> 8);
}

static int64_t sgp_window_text_rgb_impl(int64_t platform, int64_t window,
    int64_t x, int64_t y, int64_t rgb, const uint8_t *text, int64_t length) {
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  if (text == 0 || length <= 0) return 0;
  int screen = DefaultScreen(d);
  double red = (double)((rgb >> 16) & 255) / 255.0;
  double green = (double)((rgb >> 8) & 255) / 255.0;
  double blue = (double)(rgb & 255) / 255.0;
  if (sgp_text_ready()) {
    XWindowAttributes attributes;
    if (XGetWindowAttributes(d, w, &attributes) && attributes.width > 0 &&
        attributes.height > 0) {
      cairo_surface_t *surface = cairo_xlib_surface_create(d, w,
        DefaultVisual(d, screen), attributes.width, attributes.height);
      if (surface != 0) {
        cairo_t *cr = cairo_create(surface);
        if (cr != 0) {
          cairo_set_source_rgb(cr, red, green, blue);
          int shaped = sgp_text_draw_cairo(cr, (int)x, (int)y,
            (const char *)text, (int)length);
          cairo_destroy(cr);
          cairo_surface_flush(surface);
          cairo_surface_destroy(surface);
          if (shaped == 0) {
            XFlush(d);
            return 0;
          }
        } else {
          cairo_surface_destroy(surface);
        }
      }
    }
  }
  /* Fontconfig ("sans-12") is the Linux fallback path; the Xlib core-font
   * path stays as a fallback for minimal X servers without Xft. */
  if (!xft_ready) {
    xft_font = XftFontOpenName(d, screen, "sans-12");
    if (xft_font) {
      XftColorAllocName(d, DefaultVisual(d, screen),
                        DefaultColormap(d, screen), "black", &xft_color);
    }
    xft_ready = 1;
  }
  if (xft_font) {
    XftDraw *draw = XftDrawCreate(d, w, DefaultVisual(d, screen),
                                  DefaultColormap(d, screen));
    if (draw) {
      XRenderColor xr;
      xr.red = (unsigned short)(((rgb >> 16) & 255) * 257);
      xr.green = (unsigned short)(((rgb >> 8) & 255) * 257);
      xr.blue = (unsigned short)((rgb & 255) * 257);
      xr.alpha = 65535;
      XftColor color;
      if (XftColorAllocValue(d, DefaultVisual(d, screen),
            DefaultColormap(d, screen), &xr, &color)) {
        XftDrawStringUtf8(draw, &color, xft_font, (int)x, (int)y,
                          (const FcChar8 *)text, (int)length);
        XftColorFree(d, DefaultVisual(d, screen), DefaultColormap(d, screen),
          &color);
      }
      XftDrawDestroy(draw);
      XFlush(d);
      return 0;
    }
  }
  if (!fontset) {
    char **missing = 0;
    int nmissing = 0;
    char *def = 0;
    fontset = XCreateFontSet(d, "fixed", &missing, &nmissing, &def);
    if (missing) XFreeStringList(missing);
  }
  GC gc = XCreateGC(d, w, 0, 0);
  XSetForeground(d, gc, (unsigned long)(rgb & 0xFFFFFF));
  if (fontset) {
    XmbDrawString(d, w, fontset, gc, (int)x, (int)y,
                  (const char *)text, (int)length);
  } else {
    XDrawString(d, w, gc, (int)x, (int)y, (const char *)text, (int)length);
  }
  XFreeGC(d, gc);
  XFlush(d);
  return 0;
}

int64_t sgp_window_text(int64_t platform, int64_t window, int64_t x,
                        int64_t y, const uint8_t *text, int64_t length) {
  return sgp_window_text_rgb_impl(platform, window, x, y, 0, text, length);
}

int64_t sgp_window_text_rgb(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  if (packed == 0 || length < 12) return -1;
  int64_t x = sgp_unpack_i32(packed + 0);
  int64_t y = sgp_unpack_i32(packed + 4);
  int64_t rgb = sgp_unpack_i32(packed + 8) & 0xFFFFFF;
  if (length == 12) return 0;
  return sgp_window_text_rgb_impl(platform, window, x, y, rgb,
    packed + 12, length - 12);
}

int64_t sgp_text_shaping_available(void) {
  return sgp_text_ready() ? 1 : 0;
}

int64_t sgp_text_width(int64_t platform, const uint8_t *text, int64_t length) {
  (void)platform;
  if (text == 0 || length < 0) return -1;
  return (int64_t)sgp_text_width_px((const char *)text, (int)length, 0);
}

static int sgp_extract_text_run(const uint8_t *packed, int64_t length,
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
      !sgp_extract_text_run(packed, length, 12, &family, &text,
        &text_length)) return -1;
  int width = sgp_text_styled_width_px(text, text_length, family, size,
    weight, (flags & 1) != 0);
  if (width < 0) width = text_length * 8;
  return (int64_t)width;
}

int64_t sgp_window_text_run(int64_t platform, int64_t window,
                            const uint8_t *packed, int64_t length) {
  if (packed == 0 || length < 24 + 2) return -1;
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
      !sgp_extract_text_run(packed, length, 24, &family, &text,
        &text_length)) return -1;
  Display *d = (Display *)(uintptr_t)platform;
  Window w = (Window)(uintptr_t)window;
  int screen = DefaultScreen(d);
  double red = (double)((rgb >> 16) & 255) / 255.0;
  double green = (double)((rgb >> 8) & 255) / 255.0;
  double blue = (double)(rgb & 255) / 255.0;
  if (sgp_text_ready()) {
    XWindowAttributes attributes;
    if (XGetWindowAttributes(d, w, &attributes) && attributes.width > 0 &&
        attributes.height > 0) {
      cairo_surface_t *surface = cairo_xlib_surface_create(d, w,
        DefaultVisual(d, screen), attributes.width, attributes.height);
      if (surface != 0) {
        cairo_t *cr = cairo_create(surface);
        if (cr != 0) {
          cairo_set_source_rgb(cr, red, green, blue);
          int shaped = sgp_text_draw_styled_cairo(cr, x, y, text,
            text_length, family, size, weight, (flags & 1) != 0,
            (flags & 2) != 0, (flags & 4) != 0, 0);
          cairo_destroy(cr);
          cairo_surface_flush(surface);
          cairo_surface_destroy(surface);
          if (shaped == 0) {
            XFlush(d);
            return 0;
          }
        } else {
          cairo_surface_destroy(surface);
        }
      }
    }
  }
  sgp_window_text_rgb_impl(platform, window, x, y, rgb,
    (const uint8_t *)text, text_length);
  if ((flags & 6) != 0) {
    GC gc = XCreateGC(d, w, 0, 0);
    XSetForeground(d, gc, (unsigned long)(rgb & 0xFFFFFF));
    int width = text_length * 8;
    if ((flags & 2) != 0) XFillRectangle(d, w, gc, x, y + 2, width, 1);
    if ((flags & 4) != 0) XFillRectangle(d, w, gc, x, y - 5, width, 1);
    XFreeGC(d, gc);
    XFlush(d);
  }
  return 0;
}

/* Returns a Seed event kind, or 0 for presentation-only X events. */
int64_t sgp_next_event(int64_t platform) {
  Display *d = (Display *)(uintptr_t)platform;
  XEvent event;
  for (;;) {
    sgp_acc_service_clipboard(platform);
    int acc_kind = 0;
    int64_t acc_window = 0;
    int acc_x = 0, acc_y = 0, acc_char = 0;
    if (sgp_acc_pop_event(&acc_kind, &acc_window, &acc_x, &acc_y,
                          &acc_char)) {
      last_window = acc_window;
      last_x = acc_x;
      last_y = acc_y;
      last_char = acc_char;
      return acc_kind;
    }
    if (XPending(d) > 0) {
      XNextEvent(d, &event);
    } else {
      struct pollfd fds[2];
      int count = 1;
      fds[0].fd = ConnectionNumber(d);
      fds[0].events = POLLIN;
      fds[0].revents = 0;
      int wake_fd = sgp_acc_wakeup_fd();
      if (wake_fd >= 0) {
        fds[1].fd = wake_fd;
        fds[1].events = POLLIN;
        fds[1].revents = 0;
        count = 2;
      }
      int ready = poll(fds, (nfds_t)count, -1);
      if (ready < 0) {
        if (errno == EINTR) continue;
        return -1;
      }
      if (count == 2 && (fds[1].revents & POLLIN) != 0) {
        char bytes[64];
        while (read(wake_fd, bytes, sizeof(bytes)) > 0) { }
      }
      if ((fds[0].revents & POLLIN) != 0) {
        XNextEvent(d, &event);
      } else {
        continue;
      }
    }
    if (event.type == SelectionRequest || event.type == SelectionClear) {
      sgp_serve_selection(d, &event);
      continue;
    }
    if (event.type == ConfigureNotify) {
      int top = sgp_top_find(event.xconfigure.window);
      if (top >= 0) {
        int64_t width = event.xconfigure.width;
        int64_t height = event.xconfigure.height;
        if (width < 1) width = 1;
        if (height < 1) height = 1;
        if (g_top_windows[top].width != width ||
            g_top_windows[top].height != height) {
          g_top_windows[top].width = width;
          g_top_windows[top].height = height;
          sgp_acc_node_bounds((int64_t)(uintptr_t)event.xconfigure.window,
            event.xconfigure.x, event.xconfigure.y, (int)width, (int)height);
          last_window = (int64_t)(uintptr_t)event.xconfigure.window;
          last_x = width;
          last_y = height;
          return 2;
        }
      }
      continue;
    }
    switch (event.type) {
      case FocusIn:
        sgp_acc_node_active((int64_t)(uintptr_t)event.xfocus.window, 1);
        break;
      case FocusOut: {
        Window focus = None;
        int revert = 0;
        XGetInputFocus(d, &focus, &revert);
        if (focus == None ||
            !sgp_acc_xid_same_top((int64_t)(uintptr_t)focus,
              (int64_t)(uintptr_t)event.xfocus.window)) {
          sgp_acc_node_active((int64_t)(uintptr_t)event.xfocus.window, 0);
        }
        break;
      }
      case ButtonPress:
        last_window = (int64_t)(uintptr_t)event.xbutton.window;
        last_x = event.xbutton.x;
        last_y = event.xbutton.y;
        return 1;
      case ButtonRelease:
        if (event.xbutton.button == Button1) {
          last_window = (int64_t)(uintptr_t)event.xbutton.window;
          last_x = event.xbutton.x;
          last_y = event.xbutton.y;
          return 8;
        }
        break;
      case MotionNotify:
        if ((event.xmotion.state & Button1Mask) != 0) {
          last_window = (int64_t)(uintptr_t)event.xmotion.window;
          last_x = event.xmotion.x;
          last_y = event.xmotion.y;
          return 7;
        }
        break;
      case KeyPress: {
        char buffer[16];
        KeySym keysym;
        int count = XLookupString(&event.xkey, buffer, sizeof(buffer),
                                  &keysym, 0);
        last_window = (int64_t)(uintptr_t)event.xkey.window;
        last_key = (int64_t)event.xkey.keycode;
        if (sgp_ime_process_key((uint64_t)(uintptr_t)event.xkey.window,
                                (unsigned long)keysym,
                                (unsigned int)event.xkey.keycode,
                                (unsigned int)event.xkey.state)) {
          continue;
        }
        if ((event.xkey.state & ControlMask) != 0 &&
            (event.xkey.state & ShiftMask) != 0 &&
            (keysym == XK_c || keysym == XK_C)) {
          last_char = SGP_TERMINAL_COPY_CHAR;
        } else if ((event.xkey.state & ControlMask) != 0 &&
                   (event.xkey.state & ShiftMask) != 0 &&
                   (keysym == XK_v || keysym == XK_V)) {
          last_char = SGP_TERMINAL_PASTE_CHAR;
        } else if ((event.xkey.state & ControlMask) != 0 &&
            (keysym == XK_c || keysym == XK_C)) last_char = 3;
        else if ((event.xkey.state & ControlMask) != 0 &&
                 (keysym == XK_v || keysym == XK_V)) last_char = 22;
        else if ((event.xkey.state & ControlMask) != 0 &&
                 (keysym == XK_x || keysym == XK_X)) last_char = 24;
        else if (keysym == XK_BackSpace) last_char = 8;
        else if (count > 0) last_char = (int64_t)utf8_first_codepoint(
            (const unsigned char *)buffer, count);
        else if (keysym == XK_Down || keysym == XK_Up ||
                 keysym == XK_Left || keysym == XK_Right ||
                 keysym == XK_Home || keysym == XK_End ||
                 keysym == XK_Page_Up || keysym == XK_Page_Down)
          last_char = (int64_t)keysym;
        else last_char = 0;
        return 4;
      }
      case ClientMessage:
        if ((Atom)event.xclient.data.l[0] ==
            XInternAtom(d, "WM_DELETE_WINDOW", False)) {
          last_window = (int64_t)(uintptr_t)event.xclient.window;
          return 3;
        }
        break;
      case DestroyNotify:
        last_window = (int64_t)(uintptr_t)event.xdestroywindow.window;
        return 3;
      default:
        break;
    }
  }
}

int64_t sgp_event_window(int64_t platform) {
  (void)platform;
  return last_window;
}

int64_t sgp_event_x(int64_t platform) {
  (void)platform;
  return last_x;
}

int64_t sgp_event_y(int64_t platform) {
  (void)platform;
  return last_y;
}

int64_t sgp_event_key(int64_t platform) {
  (void)platform;
  return last_key;
}

int64_t sgp_event_char(int64_t platform) {
  (void)platform;
  return last_char;
}

/* --- Bounded modal dialogs ---------------------------------------------- */
/* kind: 0 input, 1 password, 2 select, 3 quick_open.
 * packed holds title\0prompt[\0action|items]. Returns UTF-8 length, -1 cancel,
 * -2 output too small, -3 error. */
#define SGP_DIALOG_INPUT_MAX 2048
#define SGP_DIALOG_VISIBLE_ROWS 12

static int sgp_dialog_field(const char *packed, size_t total, size_t *pos,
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

static int sgp_dialog_parse_items(const char *items, size_t length,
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

#define SGP_DIALOG_LIST_TOP 70
#define SGP_DIALOG_ROW_HEIGHT 18
#define SGP_DIALOG_QUERY_MAX 256

/* Case-insensitive ASCII subsequence search; non-ASCII bytes compare exact. */
static int sgp_dialog_matches(const char *text, int length,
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

static int sgp_dialog_refresh_matches(const char *items,
                                      const int *starts, const int *lengths,
                                      int item_count, const char *query,
                                      size_t query_len, int *matches) {
  int count = 0;
  for (int i = 0; i < item_count; i++) {
    if (sgp_dialog_matches(items + starts[i], lengths[i], query, query_len)) {
      matches[count++] = i;
    }
  }
  return count;
}

int64_t sgp_dialog_run(int64_t platform, int64_t kind, const uint8_t *packed,
                       int64_t packed_len, uint8_t *out, int64_t capacity) {
  if (platform == 0 || packed == 0 || packed_len <= 0 || out == 0 ||
      capacity <= 0 || kind < 0 || kind > 3) return -3;
  Display *d = (Display *)(uintptr_t)platform;
  const char *data = (const char *)packed;
  size_t total = (size_t)packed_len;
  size_t pos = 0;
  char title[256];
  char prompt[2048];
  char action[256];
  action[0] = 0;
  sgp_dialog_field(data, total, &pos, title, sizeof(title));
  sgp_dialog_field(data, total, &pos, prompt, sizeof(prompt));
  if (kind == 0) sgp_dialog_field(data, total, &pos, action, sizeof(action));
  const char *items = (pos < total) ? data + pos : "";
  size_t items_len = (pos < total) ? total - pos : 0;

  int *item_starts = 0;
  int *item_lengths = 0;
  int item_count = 0;
  if (kind >= 2) {
    item_count = sgp_dialog_parse_items(items, items_len, &item_starts,
                                        &item_lengths);
    if (item_count < 0) return -3;
  }

  int rows = item_count < SGP_DIALOG_VISIBLE_ROWS
             ? item_count : SGP_DIALOG_VISIBLE_ROWS;
  if (rows < 1) rows = 1;
  int *matches = 0;
  int match_count = item_count;
  if (kind >= 2) {
    matches = (int *)malloc((size_t)(item_count > 0 ? item_count : 1) * sizeof(int));
    if (matches == 0) {
      free(item_starts);
      free(item_lengths);
      return -3;
    }
    for (int i = 0; i < item_count; i++) matches[i] = i;
  }
  int width = 520;
  int height = (kind <= 1) ? 170 : (80 + rows * 18 + 28);
  Window dialog = XCreateSimpleWindow(d, DefaultRootWindow(d), 120, 120,
      (unsigned int)width, (unsigned int)height, 0, 0, 0xFFFFFF);
  if (dialog == 0) {
    free(item_starts);
    free(item_lengths);
    free(matches);
    return -3;
  }
  XStoreName(d, dialog, title);
  XSelectInput(d, dialog, ExposureMask | KeyPressMask | ButtonPressMask |
                StructureNotifyMask);
  Atom wm_delete = XInternAtom(d, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(d, dialog, &wm_delete, 1);
  XSetWindowBackground(d, dialog, 0xFFFFFF);
  XMapWindow(d, dialog);
  sgp_set_focus_if_viewable(d, dialog);
  XFlush(d);

  char input[SGP_DIALOG_INPUT_MAX];
  size_t input_len = 0;
  char query[SGP_DIALOG_QUERY_MAX];
  size_t query_len = 0;
  int selected = 0;
  int scroll = 0;
  int done = 0;
  int cancelled = 0;

  while (!done) {
    XClearWindow(d, dialog);
    sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 24,
                    (const uint8_t *)title, (int64_t)strlen(title));
    sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 52,
                    (const uint8_t *)prompt, (int64_t)strlen(prompt));
    if (kind <= 1) {
      if (kind == 1) {
        char mask[SGP_DIALOG_INPUT_MAX];
        size_t masked = 0;
        for (size_t i = 0; i < input_len; i++) {
          if ((input[i] & 0xC0) != 0x80) mask[masked++] = '*';
        }
        mask[masked] = 0;
        sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 92,
                        (const uint8_t *)mask, (int64_t)masked);
      } else {
        sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 92,
                        (const uint8_t *)input, (int64_t)input_len);
      }
      const char *hint = strlen(action) > 0 && kind == 0 ? action : "Enter = OK";
      sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12,
                      height - 18, (const uint8_t *)hint,
                      (int64_t)strlen(hint));
    } else {
      char qline[SGP_DIALOG_QUERY_MAX + 16];
      int qlen = snprintf(qline, sizeof(qline), "Filter: %.*s",
                          (int)query_len, query);
      if (qlen > 0) {
        sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 70,
                        (const uint8_t *)qline, (int64_t)qlen);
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
        sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12,
                        84 + row * 18,
                        (const uint8_t *)line, (int64_t)used);
      }
    }
    XFlush(d);

    XEvent event;
    XNextEvent(d, &event);
    if (event.type == Expose) continue;
    if (event.type == SelectionRequest || event.type == SelectionClear) {
      sgp_serve_selection(d, &event);
      continue;
    }
    if (event.type == ClientMessage) {
      if ((Atom)event.xclient.data.l[0] == wm_delete) {
        cancelled = 1;
        done = 1;
      }
      continue;
    }
    if (event.type == ButtonPress) {
      if (event.xbutton.button == Button1 && kind >= 2 && match_count > 0) {
        int mx = (int)event.xbutton.x;
        int my = (int)event.xbutton.y;
        if (mx >= 8 && mx <= width - 8 &&
            my >= SGP_DIALOG_LIST_TOP &&
            my < SGP_DIALOG_LIST_TOP + rows * SGP_DIALOG_ROW_HEIGHT) {
          int row = (my - SGP_DIALOG_LIST_TOP) / SGP_DIALOG_ROW_HEIGHT;
          if (scroll + row < match_count) {
            selected = scroll + row;
            done = 1;
          }
        }
      }
      continue;
    }
    if (event.type != KeyPress) continue;
    char buffer[16];
    KeySym keysym = 0;
    int count = XLookupString(&event.xkey, buffer, sizeof(buffer), &keysym, 0);
    if (keysym == XK_Escape) {
      cancelled = 1;
      done = 1;
    } else if (keysym == XK_Return || keysym == XK_KP_Enter) {
      if (kind < 2 || match_count > 0) done = 1;
    } else if (keysym == XK_BackSpace) {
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
        match_count = sgp_dialog_refresh_matches(items, item_starts,
            item_lengths, item_count, query, query_len, matches);
        selected = 0;
        scroll = 0;
      }
    } else if (keysym == XK_Down) {
      if (kind >= 2 && match_count > 0 && selected + 1 < match_count) selected++;
    } else if (keysym == XK_Up) {
      if (kind >= 2 && match_count > 0 && selected > 0) selected--;
    } else if (kind <= 1 && count > 0) {
      for (int i = 0; i < count; i++) {
        unsigned char c = (unsigned char)buffer[i];
        if (c >= 32 && input_len < SGP_DIALOG_INPUT_MAX) {
          input[input_len++] = (char)c;
        }
      }
    } else if (kind >= 2 && count > 0) {
      int changed = 0;
      for (int i = 0; i < count; i++) {
        unsigned char c = (unsigned char)buffer[i];
        if (c >= 32 && query_len < SGP_DIALOG_QUERY_MAX - 1) {
          query[query_len++] = (char)c;
          changed = 1;
        }
      }
      if (changed) {
        query[query_len] = 0;
        match_count = sgp_dialog_refresh_matches(items, item_starts,
            item_lengths, item_count, query, query_len, matches);
        selected = 0;
        scroll = 0;
      }
    }
  }

  XDestroyWindow(d, dialog);
  XFlush(d);
  int64_t result = -1;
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

/* --- Bounded folder picker ---------------------------------------------- */
/* A modal directory browser: entry 0 selects the current folder, entry 1 is
 * "..", later entries are sorted subdirectories. Enter enters/selects, Esc
 * cancels, Backspace/Up go to the parent. Returns path length, -1 cancel,
 * -2 output too small, -3 error. */
#define SGP_PICK_ROWS 14
#define SGP_PICK_QUERY_MAX 256

static int sgp_pick_refresh(char **names, int name_count, const char *query,
                            int *matches) {
  size_t query_len = strlen(query);
  int count = 0;
  for (int i = 0; i < name_count; i++) {
    if (sgp_dialog_matches(names[i], (int)strlen(names[i]), query, query_len))
      matches[count++] = i;
  }
  return count;
}

static int sgp_pick_refresh_alloc(char **names, int name_count,
                                  const char *query, int **matches_ptr) {
  int capacity = name_count > 0 ? name_count : 1;
  int *grown = (int *)realloc(*matches_ptr, (size_t)capacity * sizeof(int));
  if (grown == 0) return 0;
  *matches_ptr = grown;
  return sgp_pick_refresh(names, name_count, query, grown);
}

static int sgp_pick_view_index(int selected, const int *matches,
                               int match_count) {
  if (selected < 0) return -1;
  if (selected < 2) return selected;
  if (selected - 2 < match_count) return matches[selected - 2] + 2;
  return -1;
}

static int sgp_pick_compare(const void *a, const void *b) {
  const char *const *left = (const char *const *)a;
  const char *const *right = (const char *const *)b;
  return strcmp(*left, *right);
}

static int sgp_pick_load(const char *directory, char ***names_out) {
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
  if (count > 1) qsort(names, (size_t)count, sizeof(char *), sgp_pick_compare);
  *names_out = names;
  return count;
}

static void sgp_pick_free(char **names, int count) {
  if (names == 0) return;
  for (int i = 0; i < count; i++) free(names[i]);
  free(names);
}

static void sgp_pick_parent(const char *directory, char *out, size_t capacity) {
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

static int sgp_pick_activate(char *cwd, size_t cwd_capacity,
                             char ***names_ptr, int *name_count_ptr,
                             int selected) {
  if (selected == 0) return 1;
  if (selected == 1) {
    if (strcmp(cwd, "/") != 0) {
      char parent[4096];
      sgp_pick_parent(cwd, parent, sizeof(parent));
      snprintf(cwd, cwd_capacity, "%s", parent);
      sgp_pick_free(*names_ptr, *name_count_ptr);
      *name_count_ptr = sgp_pick_load(cwd, names_ptr);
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
        sgp_pick_free(*names_ptr, *name_count_ptr);
        *name_count_ptr = sgp_pick_load(cwd, names_ptr);
      }
    }
  }
  return 0;
}

int64_t sgp_pick_folder(int64_t platform, const uint8_t *title,
                        int64_t title_len, uint8_t *out, int64_t capacity) {
  if (platform == 0 || title == 0 || title_len < 0 || out == 0 ||
      capacity <= 0) return -3;
  Display *d = (Display *)(uintptr_t)platform;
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
  Window dialog = XCreateSimpleWindow(d, DefaultRootWindow(d), 120, 120,
      (unsigned int)width, (unsigned int)height, 0, 0, 0xFFFFFF);
  if (dialog == 0) return -3;
  XStoreName(d, dialog, dialog_title);
  XSelectInput(d, dialog, ExposureMask | KeyPressMask | ButtonPressMask |
                StructureNotifyMask);
  Atom wm_delete = XInternAtom(d, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(d, dialog, &wm_delete, 1);
  XSetWindowBackground(d, dialog, 0xFFFFFF);
  XMapWindow(d, dialog);
  sgp_set_focus_if_viewable(d, dialog);
  XFlush(d);

  char **names = 0;
  int name_count = sgp_pick_load(cwd, &names);
  char query[SGP_PICK_QUERY_MAX];
  int query_len = 0;
  query[0] = 0;
  int *matches = 0;
  int match_count = sgp_pick_refresh_alloc(names, name_count, query, &matches);
  int selected = 0;
  int scroll = 0;
  int done = 0;
  int cancelled = 0;
  int64_t result = -3;

  while (!done) {
    XClearWindow(d, dialog);
    sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 24,
                    (const uint8_t *)dialog_title,
                    (int64_t)strlen(dialog_title));
    sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 50,
                    (const uint8_t *)cwd, (int64_t)strlen(cwd));
    char qline[SGP_PICK_QUERY_MAX + 16];
    snprintf(qline, sizeof(qline), "Filter: %s", query);
    sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12, 68,
                    (const uint8_t *)qline, (int64_t)strlen(qline));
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
      sgp_window_text(platform, (int64_t)(uintptr_t)dialog, 12,
                      82 + row * 18, (const uint8_t *)line, (int64_t)used);
    }
    XFlush(d);

    XEvent event;
    XNextEvent(d, &event);
    if (event.type == Expose) continue;
    if (event.type == SelectionRequest || event.type == SelectionClear) {
      sgp_serve_selection(d, &event);
      continue;
    }
    if (event.type == ClientMessage) {
      if ((Atom)event.xclient.data.l[0] == wm_delete) { cancelled = 1; done = 1; }
      continue;
    }
    if (event.type == ButtonPress) {
      if (event.xbutton.button == Button1) {
        int mx = (int)event.xbutton.x;
        int my = (int)event.xbutton.y;
        if (mx >= 8 && mx <= width - 8 && my >= 68 &&
            my < 68 + SGP_PICK_ROWS * 18) {
          int row = (my - 68) / 18;
          if (scroll + row < total) {
            selected = scroll + row;
            int mapped = sgp_pick_view_index(selected, matches, match_count);
            if (mapped >= 0 && sgp_pick_activate(cwd, sizeof(cwd), &names,
                                                 &name_count, mapped)) {
              done = 1;
            } else {
              query_len = 0;
              query[0] = 0;
              match_count = sgp_pick_refresh_alloc(names, name_count,
                                                   query, &matches);
              selected = 0;
              scroll = 0;
            }
          }
        }
      }
      continue;
    }
    if (event.type != KeyPress) continue;
    KeySym keysym = 0;
    char keybuf[8];
    int count = XLookupString(&event.xkey, keybuf, sizeof(keybuf), &keysym, 0);
    if (keysym == XK_Escape) { cancelled = 1; done = 1; }
    else if (keysym == XK_Down) { if (selected + 1 < total) selected++; }
    else if (keysym == XK_Up) { if (selected > 0) selected--; }
    else if (keysym == XK_BackSpace) {
      if (query_len > 0) {
        query_len--;
        while (query_len > 0 &&
               ((unsigned char)query[query_len] & 0xC0) == 0x80) {
          query_len--;
        }
        query[query_len] = 0;
        match_count = sgp_pick_refresh(names, name_count, query, matches);
        selected = match_count > 0 ? 2 : 0;
        scroll = 0;
      } else if (strcmp(cwd, "/") != 0) {
        char parent[4096];
        sgp_pick_parent(cwd, parent, sizeof(parent));
        snprintf(cwd, sizeof(cwd), "%s", parent);
        sgp_pick_free(names, name_count);
        name_count = sgp_pick_load(cwd, &names);
        match_count = sgp_pick_refresh_alloc(names, name_count, query, &matches);
        selected = 1;
        scroll = 0;
      }
    } else if (keysym == XK_Return || keysym == XK_KP_Enter) {
      int mapped = sgp_pick_view_index(selected, matches, match_count);
      if (mapped >= 0 && sgp_pick_activate(cwd, sizeof(cwd), &names,
                                           &name_count, mapped)) {
        done = 1;
      } else {
        query_len = 0;
        query[0] = 0;
        match_count = sgp_pick_refresh_alloc(names, name_count, query, &matches);
        selected = 0;
        scroll = 0;
      }
    } else if (count > 0) {
      int changed = 0;
      for (int i = 0; i < count; i++) {
        unsigned char c = (unsigned char)keybuf[i];
        if (c >= 32 && query_len < SGP_PICK_QUERY_MAX - 1) {
          query[query_len++] = (char)c;
          changed = 1;
        }
      }
      if (changed) {
        query[query_len] = 0;
        match_count = sgp_pick_refresh(names, name_count, query, matches);
        selected = match_count > 0 ? 2 : 0;
        scroll = 0;
      }
    }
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
  sgp_pick_free(names, name_count);
  XDestroyWindow(d, dialog);
  XFlush(d);
  return result;
}

#include <sys/syscall.h>
#include <sys/prctl.h>
#include <fcntl.h>
#include <linux/landlock.h>
#ifndef O_PATH
#define O_PATH 010000000
#endif
#ifndef LANDLOCK_ACCESS_FS_REFER
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif
#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif

int64_t sgp_sandbox_confine(const uint8_t *root_utf8,
    const uint8_t *control_utf8, const uint8_t *program_utf8,
    int64_t capabilities) {
  (void)program_utf8;
  if (root_utf8 == 0 || control_utf8 == 0) return -1;
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return -2;
  struct landlock_ruleset_attr attr;
  memset(&attr, 0, sizeof(attr));
  attr.handled_access_fs = LANDLOCK_ACCESS_FS_EXECUTE |
    LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_FILE |
    LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_REMOVE_DIR |
    LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR |
    LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG |
    LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO |
    LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
#ifdef LANDLOCK_ACCESS_FS_REFER
  attr.handled_access_fs |= LANDLOCK_ACCESS_FS_REFER;
#endif
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
  attr.handled_access_fs |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
  int ruleset = (int)syscall(SYS_landlock_create_ruleset, &attr,
    sizeof(attr), 0);
  if (ruleset < 0) return -3;
  int root_fd = open((const char *)root_utf8, O_PATH | O_CLOEXEC);
  int control_fd = open((const char *)control_utf8, O_PATH | O_CLOEXEC);
  if (root_fd < 0 || control_fd < 0) {
    if (root_fd >= 0) close(root_fd);
    if (control_fd >= 0) close(control_fd);
    close(ruleset);
    return -4;
  }
  __u64 read_mask = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
  __u64 write_mask = LANDLOCK_ACCESS_FS_WRITE_FILE |
    LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
    LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG |
    LANDLOCK_ACCESS_FS_MAKE_SYM;
#ifdef LANDLOCK_ACCESS_FS_REFER
  write_mask |= LANDLOCK_ACCESS_FS_REFER;
#endif
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
  write_mask |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
  __u64 control_mask = read_mask | write_mask;
  struct landlock_path_beneath_attr control_rule;
  memset(&control_rule, 0, sizeof(control_rule));
  control_rule.allowed_access = control_mask;
  control_rule.parent_fd = control_fd;
  if (syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH,
        &control_rule, 0) != 0) {
    close(root_fd); close(control_fd); close(ruleset); return -5;
  }
  const char *system_paths[] = {"/usr", "/lib", "/lib64", "/bin", "/sbin", "/etc", "/dev", 0};
  for (int sp = 0; system_paths[sp] != 0; sp++) {
    int sfd = open(system_paths[sp], O_PATH | O_CLOEXEC);
    if (sfd < 0) continue;
    struct landlock_path_beneath_attr sys_rule;
    memset(&sys_rule, 0, sizeof(sys_rule));
    sys_rule.allowed_access = read_mask | LANDLOCK_ACCESS_FS_EXECUTE;
    sys_rule.parent_fd = sfd;
    int sres = (int)syscall(SYS_landlock_add_rule, ruleset,
      LANDLOCK_RULE_PATH_BENEATH, &sys_rule, 0);
    close(sfd);
    if (sres != 0) { close(root_fd); close(control_fd); close(ruleset); return -5; }
  }
  if (program_utf8 != 0) {
    const char *slash = strrchr((const char *)program_utf8, '/');
    if (slash != 0) {
      size_t dlen = (size_t)(slash - (const char *)program_utf8);
      if (dlen == 0) dlen = 1;
      char *pdir = (char *)malloc(dlen + 1);
      if (pdir != 0) {
        memcpy(pdir, program_utf8, dlen);
        pdir[dlen] = 0;
        int pfd = open(pdir, O_PATH | O_CLOEXEC);
        free(pdir);
        if (pfd >= 0) {
          struct landlock_path_beneath_attr prog_rule;
          memset(&prog_rule, 0, sizeof(prog_rule));
          prog_rule.allowed_access = read_mask | LANDLOCK_ACCESS_FS_EXECUTE;
          prog_rule.parent_fd = pfd;
          int pres = (int)syscall(SYS_landlock_add_rule, ruleset,
            LANDLOCK_RULE_PATH_BENEATH, &prog_rule, 0);
          close(pfd);
          if (pres != 0) { close(root_fd); close(control_fd); close(ruleset); return -5; }
        }
      }
    }
  }
  __u64 root_mask = 0;
  if ((capabilities & 1) != 0) root_mask |= read_mask;
  if ((capabilities & 2) != 0) root_mask |= write_mask;
  if (root_mask != 0) {
    struct landlock_path_beneath_attr root_rule;
    memset(&root_rule, 0, sizeof(root_rule));
    root_rule.allowed_access = root_mask;
    root_rule.parent_fd = root_fd;
    if (syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH,
          &root_rule, 0) != 0) {
      close(root_fd); close(control_fd); close(ruleset); return -6;
    }
  }
  int rc = (int)syscall(SYS_landlock_restrict_self, ruleset, 0);
  close(root_fd); close(control_fd); close(ruleset);
  return rc == 0 ? 0 : -7;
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

// POSIX waitpid under a Seed-unique name: the process library also declares
// waitpid, and two externs of the same libc symbol cannot coexist in one
// program.
int sgp_exit(int code) {
  _exit(code);
  return 0;
}

int sgp_kill(int pid, int signal) {
  return kill((pid_t)pid, signal);
}

int sgp_waitpid(int pid, void *status, int options) {
  return (int)waitpid((pid_t)pid, (int *)status, options);
}
