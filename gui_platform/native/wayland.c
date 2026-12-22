/* wayland.c — native Wayland client shim for seed-libs/gui_platform (UI3b).
 *
 * Implements the scalar sgpwl_* contract used by the Linux Wayland target:
 * wl_compositor + xdg-shell toplevel surfaces, wl_shm ARGB8888 buffers drawn
 * with cairo (system font config), logical child widgets composited into the
 * parent surface, pointer/keyboard input (xkbcommon), and injected test hooks
 * for headless gates.
 *
 * Build (needs generated xdg-shell-client-protocol.h in the include path):
 *   wayland-scanner client-header xdg-shell.xml xdg-shell-client-protocol.h
 *   wayland-scanner private-code xdg-shell.xml xdg-shell-protocol.c
 *   gcc -O2 -fPIC -shared -Wl,-soname,libseed_gui_wayland.so.1 \
 *       $(pkg-config --cflags wayland-client cairo xkbcommon) \
 *       -o libseed_gui_wayland.so.1 native/wayland.c xdg-shell-protocol.c \
 *       $(pkg-config --libs wayland-client cairo xkbcommon)
 */
#define _GNU_SOURCE
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <cairo.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

#include "xdg-shell-client-protocol.h"
#include "linux_text.inc"

typedef struct SGPWLText {
  char *text;
  int x;
  int y;
  uint32_t rgb;
  int styled;
  char family[64];
  int size;
  int weight;
  int flags;
} SGPWLText;

typedef struct SGPWLRect {
  int x;
  int y;
  int w;
  int h;
  uint32_t rgb;
} SGPWLRect;

typedef struct SGPWLWindow {
  int is_top;
  struct SGPWLWindow *parent;
  struct SGPWLWindow *first_child;
  struct SGPWLWindow *next_sibling;
  struct SGPWLWindow *next_top;
  int x;
  int y;
  int w;
  int h;
  int visible;
  uint32_t bg;
  SGPWLText *texts;
  int text_count;
  int text_capacity;
  SGPWLRect *rects;
  int rect_count;
  int rect_capacity;

  struct wl_surface *surface;
  struct xdg_surface *xdg_surface;
  struct xdg_toplevel *toplevel;
  struct wl_buffer *buffer;
  void *shm_data;
  size_t shm_size;
  int buffer_w;
  int buffer_h;
  int configured;
  int mapped;
  char *title;
} SGPWLWindow;

typedef struct SGPWLEvent {
  int kind;
  int64_t target;
  int x;
  int y;
  int key;
  int character;
} SGPWLEvent;

static struct wl_display *g_display;
static struct wl_registry *g_registry;
static struct wl_compositor *g_compositor;
static struct wl_shm *g_shm;
static struct xdg_wm_base *g_wm_base;
static struct wl_seat *g_seat;
static struct wl_data_device_manager *g_data_manager;
static struct wl_data_device *g_data_device;
static struct wl_data_source *g_clipboard_source;
static struct wl_data_offer *g_clipboard_offer;
static int g_clipboard_offer_text;
static char *g_clipboard_local;
static size_t g_clipboard_local_length;
static uint32_t g_last_serial;
static struct wl_pointer *g_pointer;
static struct wl_keyboard *g_keyboard;
static struct xkb_context *g_xkb_context;
static struct xkb_keymap *g_xkb_keymap;
static struct xkb_state *g_xkb_state;
static SGPWLWindow *g_top_list;
static SGPWLWindow *g_focus;
static SGPWLWindow *g_pointer_top;
static SGPWLWindow *g_pointer_pressed_target;
static int g_pointer_button_down;
static int g_pointer_x;
static int g_pointer_y;
#define WL_TERMINAL_COPY_CHAR 0x110001
#define WL_TERMINAL_PASTE_CHAR 0x110002

static SGPWLEvent g_events[128];
static int g_event_head;
static int g_event_count;

static int64_t g_last_window;
static int64_t g_last_x;
static int64_t g_last_y;
static int64_t g_last_key;
static int64_t g_last_char;

static int64_t wl_value(SGPWLWindow *handle) {
  return (int64_t)(uintptr_t)handle;
}

static SGPWLWindow *wl_handle(int64_t value) {
  return (SGPWLWindow *)(uintptr_t)value;
}

static void wl_push_event(int kind, SGPWLWindow *target, int x, int y,
                          int key, int character) {
  if (g_event_count >= 128) return;
  int index = (g_event_head + g_event_count) % 128;
  g_events[index].kind = kind;
  g_events[index].target = target != 0 ? wl_value(target) : 0;
  g_events[index].x = x;
  g_events[index].y = y;
  g_events[index].key = key;
  g_events[index].character = character;
  g_event_count++;
}

static void wl_absolute_offset(SGPWLWindow *handle, int *out_x, int *out_y);

static void wl_push_pointer_local_event(int kind, SGPWLWindow *target) {
  if (target == 0) return;
  int offset_x = 0;
  int offset_y = 0;
  wl_absolute_offset(target, &offset_x, &offset_y);
  wl_push_event(kind, target, g_pointer_x - offset_x, g_pointer_y - offset_y,
    0, 0);
}

static SGPWLWindow *wl_top_of(SGPWLWindow *handle) {
  while (handle != 0 && !handle->is_top) handle = handle->parent;
  return handle;
}

static void wl_clear_texts(SGPWLWindow *handle) {
  if (handle == 0) return;
  for (int i = 0; i < handle->text_count; i++) free(handle->texts[i].text);
  handle->text_count = 0;
  handle->rect_count = 0;
}

static void wl_redraw(SGPWLWindow *handle);

static void wl_draw_node(cairo_t *cr, SGPWLWindow *node, int offset_x,
                         int offset_y) {
  if (node == 0 || !node->visible || node->w <= 0 || node->h <= 0) return;
  int ax = offset_x + (node->is_top ? 0 : node->x);
  int ay = offset_y + (node->is_top ? 0 : node->y);
  cairo_save(cr);
  cairo_rectangle(cr, ax, ay, node->w, node->h);
  cairo_clip(cr);
  uint32_t bg = node->bg;
  cairo_set_source_rgb(cr, ((bg >> 16) & 255) / 255.0,
                       ((bg >> 8) & 255) / 255.0, (bg & 255) / 255.0);
  cairo_paint(cr);
  for (int i = 0; i < node->rect_count; i++) {
    uint32_t rgb = node->rects[i].rgb;
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0,
                         ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
    cairo_rectangle(cr, ax + node->rects[i].x, ay + node->rects[i].y,
                    node->rects[i].w, node->rects[i].h);
    cairo_fill(cr);
  }
  if (node->text_count > 0) {
    cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
    for (int i = 0; i < node->text_count; i++) {
      if (node->texts[i].text == 0) continue;
      uint32_t rgb = node->texts[i].rgb;
      cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0,
                           ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
      if (node->texts[i].styled) {
        int width = 0;
        int text_length = (int)strlen(node->texts[i].text);
        if (sgp_text_draw_styled_cairo(cr, ax + node->texts[i].x,
              ay + node->texts[i].y, node->texts[i].text, text_length,
              node->texts[i].family, node->texts[i].size,
              node->texts[i].weight, (node->texts[i].flags & 1) != 0,
              (node->texts[i].flags & 2) != 0,
              (node->texts[i].flags & 4) != 0, &width) != 0) {
          cairo_move_to(cr, ax + node->texts[i].x, ay + node->texts[i].y);
          cairo_show_text(cr, node->texts[i].text);
          width = (int)strlen(node->texts[i].text) * 8;
          if ((node->texts[i].flags & 2) != 0)
            cairo_rectangle(cr, ax + node->texts[i].x,
              ay + node->texts[i].y + 2, width, 1);
          if ((node->texts[i].flags & 4) != 0)
            cairo_rectangle(cr, ax + node->texts[i].x,
              ay + node->texts[i].y - 5, width, 1);
          if ((node->texts[i].flags & 6) != 0) cairo_fill(cr);
        }
      } else if (sgp_text_draw_cairo(cr, ax + node->texts[i].x,
            ay + node->texts[i].y, node->texts[i].text, -1) != 0) {
        cairo_move_to(cr, ax + node->texts[i].x, ay + node->texts[i].y);
        cairo_show_text(cr, node->texts[i].text);
      }
    }
  }
  for (SGPWLWindow *child = node->first_child; child != 0;
       child = child->next_sibling) {
    wl_draw_node(cr, child, ax, ay);
  }
  cairo_restore(cr);
}

static int wl_ensure_buffer(SGPWLWindow *top, int width, int height) {
  if (top->buffer != 0 && top->buffer_w == width && top->buffer_h == height) {
    return 0;
  }
  if (top->buffer != 0) {
    wl_buffer_destroy(top->buffer);
    top->buffer = 0;
  }
  if (top->shm_data != 0) {
    munmap(top->shm_data, top->shm_size);
    top->shm_data = 0;
  }
  size_t stride = (size_t)width * 4;
  size_t size = stride * (size_t)height;
  int fd = memfd_create("seed-gui-wayland", MFD_CLOEXEC);
  if (fd < 0) return -1;
  if (ftruncate(fd, (off_t)size) != 0) {
    close(fd);
    return -1;
  }
  void *data = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    close(fd);
    return -1;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(g_shm, fd, (int32_t)size);
  if (pool == 0) {
    munmap(data, size);
    close(fd);
    return -1;
  }
  struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
      (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
  wl_shm_pool_destroy(pool);
  close(fd);
  if (buffer == 0) {
    munmap(data, size);
    return -1;
  }
  top->buffer = buffer;
  top->shm_data = data;
  top->shm_size = size;
  top->buffer_w = width;
  top->buffer_h = height;
  return 0;
}

static void wl_redraw(SGPWLWindow *handle) {
  SGPWLWindow *top = wl_top_of(handle);
  if (top == 0 || top->surface == 0 || !top->configured) return;
  int width = top->w > 0 ? top->w : 1;
  int height = top->h > 0 ? top->h : 1;
  if (wl_ensure_buffer(top, width, height) != 0) return;
  cairo_surface_t *surface = cairo_image_surface_create_for_data(
      (unsigned char *)top->shm_data, CAIRO_FORMAT_ARGB32, width, height,
      width * 4);
  if (surface == 0) return;
  cairo_t *cr = cairo_create(surface);
  if (cr != 0) {
    wl_draw_node(cr, top, 0, 0);
    cairo_destroy(cr);
  }
  cairo_surface_destroy(surface);
  if (top->visible) {
    wl_surface_attach(top->surface, top->buffer, 0, 0);
    wl_surface_damage(top->surface, 0, 0, width, height);
    wl_surface_commit(top->surface);
    top->mapped = 1;
    if (g_display != 0) wl_display_flush(g_display);
  }
}

static SGPWLWindow *wl_hit_node(SGPWLWindow *node, int px, int py) {
  SGPWLWindow *found = 0;
  for (SGPWLWindow *child = node->first_child; child != 0;
       child = child->next_sibling) {
    if (!child->visible) continue;
    if (px >= child->x && py >= child->y && px < child->x + child->w &&
        py < child->y + child->h) {
      SGPWLWindow *deeper = wl_hit_node(child, px - child->x, py - child->y);
      found = deeper != 0 ? deeper : child;
    }
  }
  return found;
}

static SGPWLWindow *wl_hit_test(SGPWLWindow *top, int x, int y) {
  if (top == 0) return 0;
  SGPWLWindow *hit = wl_hit_node(top, x, y);
  return hit != 0 ? hit : top;
}

static void wl_toplevel_configure(void *data, struct xdg_toplevel *toplevel,
                                  int32_t width, int32_t height,
                                  struct wl_array *states) {
  (void)toplevel;
  (void)states;
  SGPWLWindow *handle = (SGPWLWindow *)data;
  if (handle == 0 || width <= 0 || height <= 0) return;
  if (handle->w == width && handle->h == height) return;
  handle->w = width;
  handle->h = height;
  wl_push_event(2, handle, width, height, 0, 0);
  if (handle->configured) wl_redraw(handle);
}

static void wl_toplevel_close(void *data, struct xdg_toplevel *toplevel) {
  SGPWLWindow *handle = (SGPWLWindow *)data;
  (void)toplevel;
  wl_push_event(3, handle, 0, 0, 0, 0);
}

static const struct xdg_toplevel_listener wl_toplevel_listener = {
  .configure = wl_toplevel_configure,
  .close = wl_toplevel_close,
};

static void wl_xdg_surface_configure(void *data,
                                     struct xdg_surface *xdg_surface,
                                     uint32_t serial) {
  SGPWLWindow *handle = (SGPWLWindow *)data;
  xdg_surface_ack_configure(xdg_surface, serial);
  handle->configured = 1;
}

static const struct xdg_surface_listener wl_xdg_surface_listener = {
  .configure = wl_xdg_surface_configure,
};

static void wl_pointer_enter(void *data, struct wl_pointer *pointer,
                             uint32_t serial, struct wl_surface *surface,
                             wl_fixed_t sx, wl_fixed_t sy) {
  (void)data;
  (void)pointer;
  g_last_serial = serial;
  g_pointer_top = g_top_list;
  while (g_pointer_top != 0 && g_pointer_top->surface != surface) {
    g_pointer_top = g_pointer_top->next_top;
  }
  g_pointer_x = wl_fixed_to_int(sx);
  g_pointer_y = wl_fixed_to_int(sy);
}

static void wl_pointer_leave(void *data, struct wl_pointer *pointer,
                             uint32_t serial, struct wl_surface *surface) {
  (void)data;
  (void)pointer;
  (void)serial;
  (void)surface;
  g_pointer_top = 0;
}

static void wl_pointer_motion(void *data, struct wl_pointer *pointer,
                              uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
  (void)data;
  (void)pointer;
  (void)time;
  g_pointer_x = wl_fixed_to_int(sx);
  g_pointer_y = wl_fixed_to_int(sy);
  if (g_pointer_button_down != 0 && g_pointer_pressed_target != 0) {
    wl_push_pointer_local_event(7, g_pointer_pressed_target);
  }
}

static void wl_pointer_button(void *data, struct wl_pointer *pointer,
                              uint32_t serial, uint32_t time, uint32_t button,
                              uint32_t state) {
  (void)data;
  g_last_serial = serial;
  (void)time;
  (void)button;
  if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
    if (g_pointer_top == 0) return;
    SGPWLWindow *target = wl_hit_test(g_pointer_top, g_pointer_x, g_pointer_y);
    g_pointer_pressed_target = target;
    g_pointer_button_down = 1;
    wl_push_pointer_local_event(1, target);
  } else if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
    if (g_pointer_button_down == 0) return;
    SGPWLWindow *target = g_pointer_pressed_target;
    if (target == 0 && g_pointer_top != 0) {
      target = wl_hit_test(g_pointer_top, g_pointer_x, g_pointer_y);
    }
    wl_push_pointer_local_event(8, target);
    g_pointer_pressed_target = 0;
    g_pointer_button_down = 0;
  }
}

static void wl_pointer_axis(void *data, struct wl_pointer *pointer,
                            uint32_t time, uint32_t axis, wl_fixed_t value) {
  (void)data;
  (void)pointer;
  (void)time;
  (void)axis;
  (void)value;
}

static const struct wl_pointer_listener wl_pointer_listener = {
  .enter = wl_pointer_enter,
  .leave = wl_pointer_leave,
  .motion = wl_pointer_motion,
  .button = wl_pointer_button,
  .axis = wl_pointer_axis,
};

static void wl_keyboard_keymap(void *data, struct wl_keyboard *keyboard,
                               uint32_t format, int32_t fd, uint32_t size) {
  (void)data;
  (void)keyboard;
  if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
    close(fd);
    return;
  }
  void *map = mmap(0, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED) return;
  if (g_xkb_context == 0) {
    g_xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  }
  if (g_xkb_context == 0) {
    munmap(map, size);
    return;
  }
  struct xkb_keymap *keymap = xkb_keymap_new_from_string(g_xkb_context,
      (const char *)map, XKB_KEYMAP_FORMAT_TEXT_V1,
      XKB_KEYMAP_COMPILE_NO_FLAGS);
  munmap(map, size);
  if (keymap == 0) return;
  if (g_xkb_keymap != 0) xkb_keymap_unref(g_xkb_keymap);
  g_xkb_keymap = keymap;
  if (g_xkb_state != 0) xkb_state_unref(g_xkb_state);
  g_xkb_state = xkb_state_new(g_xkb_keymap);
}

static void wl_keyboard_enter(void *data, struct wl_keyboard *keyboard,
                              uint32_t serial, struct wl_surface *surface,
                              struct wl_array *keys) {
  (void)data;
  (void)keyboard;
  g_last_serial = serial;
  (void)keys;
  SGPWLWindow *top = g_top_list;
  while (top != 0 && top->surface != surface) top = top->next_top;
  if (top != 0) g_focus = top;
}

static void wl_keyboard_leave(void *data, struct wl_keyboard *keyboard,
                              uint32_t serial, struct wl_surface *surface) {
  (void)data;
  (void)keyboard;
  (void)serial;
  (void)surface;
}

static void wl_keyboard_key(void *data, struct wl_keyboard *keyboard,
                            uint32_t serial, uint32_t time, uint32_t key,
                            uint32_t state) {
  (void)data;
  (void)keyboard;
  g_last_serial = serial;
  (void)time;
  if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
  int character = 0;
  if (g_xkb_state != 0) {
    xkb_keycode_t xkey = (xkb_keycode_t)(key + 8);
    xkb_keysym_t sym = xkb_state_key_get_one_sym(g_xkb_state, xkey);
    if (sym == XKB_KEY_Control_L || sym == XKB_KEY_Control_R ||
        sym == XKB_KEY_Shift_L || sym == XKB_KEY_Shift_R ||
        sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R ||
        sym == XKB_KEY_Meta_L || sym == XKB_KEY_Meta_R ||
        sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R ||
        sym == XKB_KEY_Caps_Lock || sym == XKB_KEY_Num_Lock ||
        sym == XKB_KEY_ISO_Level3_Shift) return;
    int ctrl = xkb_state_mod_name_is_active(g_xkb_state, XKB_MOD_NAME_CTRL,
        XKB_STATE_MODS_EFFECTIVE) > 0;
    int shift = xkb_state_mod_name_is_active(g_xkb_state, XKB_MOD_NAME_SHIFT,
        XKB_STATE_MODS_EFFECTIVE) > 0;
    if (ctrl && shift && (sym == XKB_KEY_c || sym == XKB_KEY_C)) {
      character = WL_TERMINAL_COPY_CHAR;
    } else if (ctrl && shift && (sym == XKB_KEY_v || sym == XKB_KEY_V)) {
      character = WL_TERMINAL_PASTE_CHAR;
    } else if (ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) character = 3;
    else if (ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) character = 22;
    else if (ctrl && (sym == XKB_KEY_x || sym == XKB_KEY_X)) character = 24;
    else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) character = 13;
    else if (sym == XKB_KEY_Escape) character = 27;
    else if (sym == XKB_KEY_BackSpace) character = 8;
    else if (sym == XKB_KEY_Tab) character = 9;
    else if (sym == XKB_KEY_Up) character = 0xFF52;
    else if (sym == XKB_KEY_Down) character = 0xFF54;
    else if (sym == XKB_KEY_Left) character = 0xFF51;
    else if (sym == XKB_KEY_Right) character = 0xFF53;
    else if (!ctrl) {
      uint32_t utf32 = xkb_state_key_get_utf32(g_xkb_state, xkey);
      if (utf32 > 0) character = (int)utf32;
    }
  }
  if (character == 0) return;
  SGPWLWindow *target = g_focus != 0 ? g_focus : g_top_list;
  wl_push_event(4, target, 0, 0, (int)key, character);
}

static void wl_keyboard_modifiers(void *data, struct wl_keyboard *keyboard,
                                  uint32_t serial, uint32_t depressed,
                                  uint32_t latched, uint32_t locked,
                                  uint32_t group) {
  (void)data;
  (void)keyboard;
  g_last_serial = serial;
  if (g_xkb_state != 0) {
    xkb_state_update_mask(g_xkb_state, depressed, latched, locked, 0, 0, group);
  }
}

static void wl_keyboard_repeat_info(void *data, struct wl_keyboard *keyboard,
                                    int32_t rate, int32_t delay) {
  (void)data;
  (void)keyboard;
  (void)rate;
  (void)delay;
}

static const struct wl_keyboard_listener wl_keyboard_listener = {
  .keymap = wl_keyboard_keymap,
  .enter = wl_keyboard_enter,
  .leave = wl_keyboard_leave,
  .key = wl_keyboard_key,
  .modifiers = wl_keyboard_modifiers,
  .repeat_info = wl_keyboard_repeat_info,
};

static void wl_seat_capabilities(void *data, struct wl_seat *seat,
                                 uint32_t capabilities) {
  (void)data;
  if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0 && g_pointer == 0) {
    g_pointer = wl_seat_get_pointer(seat);
    if (g_pointer != 0) wl_pointer_add_listener(g_pointer, &wl_pointer_listener, 0);
  }
  if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && g_keyboard == 0) {
    g_keyboard = wl_seat_get_keyboard(seat);
    if (g_keyboard != 0) wl_keyboard_add_listener(g_keyboard, &wl_keyboard_listener, 0);
  }
}

static void wl_seat_name(void *data, struct wl_seat *seat, const char *name) {
  (void)data;
  (void)seat;
  (void)name;
}

static const struct wl_seat_listener wl_seat_listener = {
  .capabilities = wl_seat_capabilities,
  .name = wl_seat_name,
};

static void wl_wm_base_ping(void *data, struct xdg_wm_base *wm_base,
                            uint32_t serial) {
  (void)data;
  xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wl_wm_base_listener = {
  .ping = wl_wm_base_ping,
};

static void wl_clipboard_offer_event(void *data,
    struct wl_data_offer *offer, const char *mime_type) {
  (void)data; (void)offer;
  if (mime_type == 0) return;
  if (strcmp(mime_type, "text/plain;charset=utf-8") == 0 ||
      strcmp(mime_type, "text/plain;charset=utf8") == 0 ||
      strcmp(mime_type, "text/plain") == 0) {
    g_clipboard_offer_text = 1;
  }
}

static void wl_clipboard_offer_source_actions(void *data,
    struct wl_data_offer *offer, uint32_t actions) {
  (void)data; (void)offer; (void)actions;
}

static void wl_clipboard_offer_action(void *data,
    struct wl_data_offer *offer, uint32_t action) {
  (void)data; (void)offer; (void)action;
}

static const struct wl_data_offer_listener wl_clipboard_offer_listener = {
  .offer = wl_clipboard_offer_event,
  .source_actions = wl_clipboard_offer_source_actions,
  .action = wl_clipboard_offer_action,
};

static void wl_clipboard_source_target(void *data,
    struct wl_data_source *source, const char *mime_type) {
  (void)data; (void)source; (void)mime_type;
}

static void wl_clipboard_source_send(void *data,
    struct wl_data_source *source, const char *mime_type, int32_t fd) {
  (void)data; (void)source; (void)mime_type;
  if (fd >= 0) {
    size_t offset = 0;
    while (offset < g_clipboard_local_length) {
      ssize_t written = write(fd, g_clipboard_local + offset,
                              g_clipboard_local_length - offset);
      if (written <= 0) break;
      offset += (size_t)written;
    }
    close(fd);
  }
}

static void wl_clipboard_source_cancelled(void *data,
    struct wl_data_source *source) {
  (void)data; (void)source;
}

static void wl_clipboard_source_dnd_drop_performed(void *data,
    struct wl_data_source *source) {
  (void)data; (void)source;
}
static void wl_clipboard_source_dnd_finished(void *data,
    struct wl_data_source *source) {
  (void)data; (void)source;
}
static void wl_clipboard_source_action(void *data,
    struct wl_data_source *source, uint32_t action) {
  (void)data; (void)source; (void)action;
}

static const struct wl_data_source_listener wl_clipboard_source_listener = {
  .target = wl_clipboard_source_target,
  .send = wl_clipboard_source_send,
  .cancelled = wl_clipboard_source_cancelled,
  .dnd_drop_performed = wl_clipboard_source_dnd_drop_performed,
  .dnd_finished = wl_clipboard_source_dnd_finished,
  .action = wl_clipboard_source_action,
};

static void wl_clipboard_device_data_offer(void *data,
    struct wl_data_device *device, struct wl_data_offer *offer) {
  (void)data; (void)device;
  if (g_clipboard_offer != 0 && g_clipboard_offer != offer) {
    wl_data_offer_destroy(g_clipboard_offer);
  }
  g_clipboard_offer = offer;
  g_clipboard_offer_text = 0;
  wl_data_offer_add_listener(offer, &wl_clipboard_offer_listener, 0);
}

static void wl_clipboard_device_enter(void *data,
    struct wl_data_device *device, uint32_t serial,
    struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
    struct wl_data_offer *offer) {
  (void)data; (void)device; (void)surface; (void)x; (void)y; (void)offer;
  g_last_serial = serial;
}
static void wl_clipboard_device_leave(void *data,
    struct wl_data_device *device) {
  (void)data; (void)device;
}
static void wl_clipboard_device_motion(void *data,
    struct wl_data_device *device, uint32_t time, wl_fixed_t x,
    wl_fixed_t y) {
  (void)data; (void)device; (void)time; (void)x; (void)y;
}
static void wl_clipboard_device_drop(void *data,
    struct wl_data_device *device) {
  (void)data; (void)device;
}
static void wl_clipboard_device_selection(void *data,
    struct wl_data_device *device, struct wl_data_offer *offer) {
  (void)data; (void)device;
  if (offer == 0) {
    if (g_clipboard_offer != 0) {
      wl_data_offer_destroy(g_clipboard_offer);
      g_clipboard_offer = 0;
    }
    g_clipboard_offer_text = 0;
  } else if (g_clipboard_offer != offer) {
    if (g_clipboard_offer != 0) wl_data_offer_destroy(g_clipboard_offer);
    g_clipboard_offer = offer;
    g_clipboard_offer_text = 0;
    wl_data_offer_add_listener(offer, &wl_clipboard_offer_listener, 0);
  }
}

static const struct wl_data_device_listener wl_clipboard_device_listener = {
  .data_offer = wl_clipboard_device_data_offer,
  .enter = wl_clipboard_device_enter,
  .leave = wl_clipboard_device_leave,
  .motion = wl_clipboard_device_motion,
  .drop = wl_clipboard_device_drop,
  .selection = wl_clipboard_device_selection,
};

static void wl_registry_global(void *data, struct wl_registry *registry,
                               uint32_t name, const char *interface,
                               uint32_t version) {
  (void)data;
  if (strcmp(interface, wl_compositor_interface.name) == 0) {
    uint32_t bind_version = version < 4 ? version : 4;
    g_compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                    bind_version);
  } else if (strcmp(interface, wl_shm_interface.name) == 0) {
    g_shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
    g_wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    xdg_wm_base_add_listener(g_wm_base, &wl_wm_base_listener, 0);
  } else if (strcmp(interface, wl_seat_interface.name) == 0) {
    uint32_t bind_version = version < 4 ? version : 4;
    g_seat = wl_registry_bind(registry, name, &wl_seat_interface, bind_version);
    wl_seat_add_listener(g_seat, &wl_seat_listener, 0);
  } else if (strcmp(interface, wl_data_device_manager_interface.name) == 0) {
    uint32_t bind_version = version < 3 ? version : 3;
    g_data_manager = wl_registry_bind(registry, name,
      &wl_data_device_manager_interface, bind_version);
  }
}

static void wl_registry_global_remove(void *data, struct wl_registry *registry,
                                      uint32_t name) {
  (void)data;
  (void)registry;
  (void)name;
}

static const struct wl_registry_listener wl_registry_listener = {
  .global = wl_registry_global,
  .global_remove = wl_registry_global_remove,
};

int64_t sgpwl_open(void) {
  g_display = wl_display_connect(0);
  if (g_display == 0) return 0;
  g_registry = wl_display_get_registry(g_display);
  if (g_registry == 0) {
    wl_display_disconnect(g_display);
    g_display = 0;
    return 0;
  }
  wl_registry_add_listener(g_registry, &wl_registry_listener, 0);
  wl_display_roundtrip(g_display);
  if (g_compositor == 0 || g_shm == 0 || g_wm_base == 0) {
    wl_display_disconnect(g_display);
    g_display = 0;
    return 0;
  }
  if (g_data_manager != 0 && g_seat != 0) {
    g_data_device = wl_data_device_manager_get_data_device(g_data_manager,
      g_seat);
    if (g_data_device != 0) {
      wl_data_device_add_listener(g_data_device, &wl_clipboard_device_listener,
        0);
    }
  }
  if (g_seat != 0) wl_display_roundtrip(g_display);
  return (int64_t)(uintptr_t)g_display;
}

int64_t sgpwl_close(int64_t platform) {
  (void)platform;
  if (g_clipboard_source != 0) {
    wl_data_source_destroy(g_clipboard_source);
    g_clipboard_source = 0;
  }
  if (g_clipboard_offer != 0) {
    wl_data_offer_destroy(g_clipboard_offer);
    g_clipboard_offer = 0;
  }
  if (g_data_device != 0) {
    wl_data_device_release(g_data_device);
    g_data_device = 0;
  }
  if (g_display != 0) {
    wl_display_flush(g_display);
    wl_display_disconnect(g_display);
    g_display = 0;
  }
  free(g_clipboard_local);
  g_clipboard_local = 0;
  g_clipboard_local_length = 0;
  return 0;
}

int64_t sgpwl_clipboard_set(int64_t platform, const uint8_t *text,
                            int64_t length) {
  (void)platform;
  if (length < 0 || length > 65536 || (length > 0 && text == 0)) return -1;
  if (g_data_manager == 0 || g_data_device == 0) return -1;
  char *copy = (char *)malloc((size_t)length + 1);
  if (copy == 0) return -1;
  if (length > 0) memcpy(copy, text, (size_t)length);
  copy[length] = 0;
  free(g_clipboard_local);
  g_clipboard_local = copy;
  g_clipboard_local_length = (size_t)length;
  if (g_clipboard_source != 0) {
    wl_data_source_destroy(g_clipboard_source);
    g_clipboard_source = 0;
  }
  g_clipboard_source = wl_data_device_manager_create_data_source(g_data_manager);
  if (g_clipboard_source == 0) return -1;
  wl_data_source_add_listener(g_clipboard_source,
    &wl_clipboard_source_listener, 0);
  wl_data_source_offer(g_clipboard_source, "text/plain;charset=utf-8");
  wl_data_source_offer(g_clipboard_source, "text/plain;charset=utf8");
  wl_data_source_offer(g_clipboard_source, "text/plain");
  wl_data_device_set_selection(g_data_device, g_clipboard_source,
    g_last_serial);
  if (g_display != 0) wl_display_flush(g_display);
  return 0;
}

int64_t sgpwl_clipboard_get(int64_t platform, uint8_t *out,
                            int64_t capacity) {
  (void)platform;
  if (out == 0 || capacity <= 0) return -1;
  if (g_display != 0 && g_data_manager != 0) {
    wl_display_roundtrip(g_display);
  }
  if (g_clipboard_offer != 0 && g_clipboard_offer_text) {
    int fds[2];
    if (pipe(fds) == 0) {
      wl_data_offer_receive(g_clipboard_offer, "text/plain;charset=utf-8",
        fds[1]);
      wl_display_flush(g_display);
      close(fds[1]);
      size_t total = 0;
      int too_large = 0;
      int eof = 0;
      int dpy_fd = wl_display_get_fd(g_display);
      while (!eof) {
        wl_display_dispatch_pending(g_display);
        int prepared = 0;
        if (wl_display_prepare_read(g_display) == 0) {
          wl_display_flush(g_display);
          prepared = 1;
        }
        struct pollfd pfds[2];
        pfds[0].fd = dpy_fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd = fds[0];
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;
        int ready = poll(pfds, 2, 2000);
        if (ready <= 0) {
          if (prepared) wl_display_cancel_read(g_display);
          break;
        }
        if (prepared) {
          if ((pfds[0].revents & POLLIN) != 0) {
            if (wl_display_read_events(g_display) != 0) break;
          } else {
            wl_display_cancel_read(g_display);
          }
        }
        if ((pfds[1].revents & (POLLIN | POLLHUP)) != 0) {
          char buffer[4096];
          ssize_t got = read(fds[0], buffer, sizeof(buffer));
          if (got > 0) {
            if (total + (size_t)got > (size_t)capacity) {
              too_large = 1;
            } else {
              memcpy(out + total, buffer, (size_t)got);
              total += (size_t)got;
            }
          } else if (got == 0 || (got < 0 && errno != EINTR)) {
            eof = 1;
          }
        }
      }
      close(fds[0]);
      if (too_large) return -2;
      if (total > 0) return (int64_t)total;
    }
  }
  if (g_clipboard_local != 0) {
    if (g_clipboard_local_length > (size_t)capacity) return -2;
    if (g_clipboard_local_length > 0)
      memcpy(out, g_clipboard_local, g_clipboard_local_length);
    return (int64_t)g_clipboard_local_length;
  }
  return 0;
}

int64_t sgpwl_flush(int64_t platform) {
  (void)platform;
  if (g_display != 0) wl_display_flush(g_display);
  return 0;
}

int64_t sgpwl_dpi(int64_t platform) {
  (void)platform;
  return 96;
}

int64_t sgpwl_window_create(int64_t platform, int64_t parent, int64_t x,
                            int64_t y, int64_t width, int64_t height) {
  (void)platform;
  if (g_compositor == 0 || g_shm == 0 || g_wm_base == 0) return 0;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  SGPWLWindow *handle = (SGPWLWindow *)calloc(1, sizeof(SGPWLWindow));
  if (handle == 0) return 0;
  handle->w = (int)width;
  handle->h = (int)height;
  handle->bg = 0xFFFFFF;
  if (parent == 0) {
    handle->is_top = 1;
    handle->visible = 0;
    handle->surface = wl_compositor_create_surface(g_compositor);
    if (handle->surface == 0) {
      free(handle);
      return 0;
    }
    handle->xdg_surface = xdg_wm_base_get_xdg_surface(g_wm_base, handle->surface);
    if (handle->xdg_surface == 0) {
      wl_surface_destroy(handle->surface);
      free(handle);
      return 0;
    }
    xdg_surface_add_listener(handle->xdg_surface, &wl_xdg_surface_listener, handle);
    handle->toplevel = xdg_surface_get_toplevel(handle->xdg_surface);
    if (handle->toplevel == 0) {
      xdg_surface_destroy(handle->xdg_surface);
      wl_surface_destroy(handle->surface);
      free(handle);
      return 0;
    }
    xdg_toplevel_add_listener(handle->toplevel, &wl_toplevel_listener, handle);
    wl_surface_commit(handle->surface);
    wl_display_roundtrip(g_display);
    handle->next_top = g_top_list;
    g_top_list = handle;
    return wl_value(handle);
  }
  SGPWLWindow *owner = wl_handle(parent);
  if (owner == 0) {
    free(handle);
    return 0;
  }
  handle->parent = owner;
  handle->x = (int)x;
  handle->y = (int)y;
  handle->visible = 1;
  handle->next_sibling = owner->first_child;
  owner->first_child = handle;
  return wl_value(handle);
}

int64_t sgpwl_window_destroy(int64_t platform, int64_t window) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return 0;
  if (handle->is_top) {
    if (g_top_list == handle) {
      g_top_list = handle->next_top;
    } else {
      SGPWLWindow *prev = g_top_list;
      while (prev != 0 && prev->next_top != handle) prev = prev->next_top;
      if (prev != 0) prev->next_top = handle->next_top;
    }
    if (g_focus != 0 && wl_top_of(g_focus) == handle) g_focus = 0;
    if (handle->buffer != 0) wl_buffer_destroy(handle->buffer);
    if (handle->shm_data != 0) munmap(handle->shm_data, handle->shm_size);
    if (handle->toplevel != 0) xdg_toplevel_destroy(handle->toplevel);
    if (handle->xdg_surface != 0) xdg_surface_destroy(handle->xdg_surface);
    if (handle->surface != 0) wl_surface_destroy(handle->surface);
    wl_clear_texts(handle);
    free(handle->texts);
    free(handle->rects);
    free(handle->title);
    free(handle);
  } else {
    SGPWLWindow *owner = handle->parent;
    if (owner != 0) {
      if (owner->first_child == handle) {
        owner->first_child = handle->next_sibling;
      } else {
        SGPWLWindow *prev = owner->first_child;
        while (prev != 0 && prev->next_sibling != handle) prev = prev->next_sibling;
        if (prev != 0) prev->next_sibling = handle->next_sibling;
      }
    }
    if (g_focus == handle) g_focus = 0;
    wl_clear_texts(handle);
    free(handle->texts);
    free(handle->rects);
    free(handle->title);
    free(handle);
  }
  return 0;
}

int64_t sgpwl_window_show(int64_t platform, int64_t window, int64_t visible) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  handle->visible = visible ? 1 : 0;
  if (handle->is_top && !visible && handle->surface != 0) {
    wl_surface_attach(handle->surface, 0, 0, 0);
    wl_surface_commit(handle->surface);
    if (g_display != 0) wl_display_flush(g_display);
    handle->mapped = 0;
    return 0;
  }
  wl_redraw(handle);
  return 0;
}

int64_t sgpwl_window_move(int64_t platform, int64_t window, int64_t x,
                          int64_t y, int64_t width, int64_t height) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  handle->x = (int)x;
  handle->y = (int)y;
  handle->w = (int)width;
  handle->h = (int)height;
  wl_redraw(handle);
  return 0;
}

static int64_t wl_unpack_i32(const uint8_t *data) {
  uint32_t value = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
    ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
  return (int64_t)(int32_t)value;
}

int64_t sgpwl_window_fill_rect(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  (void)platform;
  if (packed == 0 || length != 20) return -1;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  int x = (int)wl_unpack_i32(packed + 0);
  int y = (int)wl_unpack_i32(packed + 4);
  int width = (int)wl_unpack_i32(packed + 8);
  int height = (int)wl_unpack_i32(packed + 12);
  int64_t rgb = wl_unpack_i32(packed + 16) & 0xFFFFFF;
  if (width < 1 || height < 1 || width > 32768 || height > 32768) return -1;
  if (handle->rect_count == handle->rect_capacity) {
    int capacity = handle->rect_capacity == 0 ? 16 : handle->rect_capacity * 2;
    SGPWLRect *grown = (SGPWLRect *)realloc(handle->rects,
      (size_t)capacity * sizeof(SGPWLRect));
    if (grown == 0) return -1;
    handle->rects = grown;
    handle->rect_capacity = capacity;
  }
  SGPWLRect *rect = &handle->rects[handle->rect_count++];
  rect->x = x;
  rect->y = y;
  rect->w = width;
  rect->h = height;
  rect->rgb = (uint32_t)rgb;
  wl_redraw(handle);
  return 0;
}

int64_t sgpwl_window_fill(int64_t platform, int64_t window, int64_t rgb) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  handle->bg = (uint32_t)(rgb & 0xFFFFFF);
  wl_clear_texts(handle);
  wl_redraw(handle);
  return 0;
}

int64_t sgpwl_window_text(int64_t platform, int64_t window, int64_t x,
                          int64_t y, const uint8_t *text, int64_t length) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0 || text == 0 || length <= 0) return 0;
  if (handle->text_count == handle->text_capacity) {
    int capacity = handle->text_capacity == 0 ? 8 : handle->text_capacity * 2;
    SGPWLText *grown = (SGPWLText *)realloc(handle->texts,
        (size_t)capacity * sizeof(SGPWLText));
    if (grown == 0) return -1;
    handle->texts = grown;
    handle->text_capacity = capacity;
  }
  char *copy = (char *)malloc((size_t)length + 1);
  if (copy == 0) return -1;
  memcpy(copy, text, (size_t)length);
  copy[length] = 0;
  handle->texts[handle->text_count].text = copy;
  handle->texts[handle->text_count].x = (int)x;
  handle->texts[handle->text_count].y = (int)y;
  handle->texts[handle->text_count].rgb = 0;
  handle->texts[handle->text_count].styled = 0;
  handle->texts[handle->text_count].family[0] = 0;
  handle->texts[handle->text_count].size = 12;
  handle->texts[handle->text_count].weight = 400;
  handle->texts[handle->text_count].flags = 0;
  handle->text_count++;
  wl_redraw(handle);
  return 0;
}

int64_t sgpwl_window_text_rgb(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  if (packed == 0 || length < 12) return -1;
  int x = (int)wl_unpack_i32(packed + 0);
  int y = (int)wl_unpack_i32(packed + 4);
  uint32_t rgb = (uint32_t)(wl_unpack_i32(packed + 8) & 0xFFFFFF);
  int64_t text_length = length - 12;
  if (text_length <= 0) return 0;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  if (handle->text_count == handle->text_capacity) {
    int capacity = handle->text_capacity == 0 ? 8 : handle->text_capacity * 2;
    SGPWLText *grown = (SGPWLText *)realloc(handle->texts,
        (size_t)capacity * sizeof(SGPWLText));
    if (grown == 0) return -1;
    handle->texts = grown;
    handle->text_capacity = capacity;
  }
  char *copy = (char *)malloc((size_t)text_length + 1);
  if (copy == 0) return -1;
  memcpy(copy, packed + 12, (size_t)text_length);
  copy[text_length] = 0;
  handle->texts[handle->text_count].text = copy;
  handle->texts[handle->text_count].x = x;
  handle->texts[handle->text_count].y = y;
  handle->texts[handle->text_count].rgb = rgb;
  handle->texts[handle->text_count].styled = 0;
  handle->texts[handle->text_count].family[0] = 0;
  handle->texts[handle->text_count].size = 12;
  handle->texts[handle->text_count].weight = 400;
  handle->texts[handle->text_count].flags = 0;
  handle->text_count++;
  wl_redraw(handle);
  return 0;
}

static int sgpwl_extract_run(const uint8_t *packed, int64_t length,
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

int64_t sgpwl_text_run_width(int64_t platform, const uint8_t *packed,
                             int64_t length) {
  (void)platform;
  if (packed == 0 || length < 12 + 2) return -1;
  int size = (int)wl_unpack_i32(packed + 0);
  int weight = (int)wl_unpack_i32(packed + 4);
  int flags = (int)wl_unpack_i32(packed + 8);
  const char *family = 0;
  const char *text = 0;
  int text_length = 0;
  if (size < 1 || size > 256 || weight < 1 || weight > 1000 ||
      flags < 0 || flags > 7 ||
      !sgpwl_extract_run(packed, length, 12, &family, &text,
        &text_length)) return -1;
  int width = sgp_text_styled_width_px(text, text_length, family, size,
    weight, (flags & 1) != 0);
  if (width < 0) width = text_length * 8;
  return (int64_t)width;
}

int64_t sgpwl_window_text_run(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  (void)platform;
  if (packed == 0 || length < 24 + 2) return -1;
  int x = (int)wl_unpack_i32(packed + 0);
  int y = (int)wl_unpack_i32(packed + 4);
  uint32_t rgb = (uint32_t)(wl_unpack_i32(packed + 8) & 0xFFFFFF);
  int size = (int)wl_unpack_i32(packed + 12);
  int weight = (int)wl_unpack_i32(packed + 16);
  int flags = (int)wl_unpack_i32(packed + 20);
  const char *family = 0;
  const char *text = 0;
  int text_length = 0;
  if (size < 1 || size > 256 || weight < 1 || weight > 1000 ||
      flags < 0 || flags > 7 ||
      !sgpwl_extract_run(packed, length, 24, &family, &text,
        &text_length)) return -1;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  if (handle->text_count == handle->text_capacity) {
    int capacity = handle->text_capacity == 0 ? 8 : handle->text_capacity * 2;
    SGPWLText *grown = (SGPWLText *)realloc(handle->texts,
        (size_t)capacity * sizeof(SGPWLText));
    if (grown == 0) return -1;
    handle->texts = grown;
    handle->text_capacity = capacity;
  }
  char *copy = (char *)malloc((size_t)text_length + 1);
  if (copy == 0) return -1;
  memcpy(copy, text, (size_t)text_length);
  copy[text_length] = 0;
  SGPWLText *entry = &handle->texts[handle->text_count];
  entry->text = copy;
  entry->x = x;
  entry->y = y;
  entry->rgb = rgb;
  entry->styled = 1;
  snprintf(entry->family, sizeof(entry->family), "%s", family);
  entry->size = size;
  entry->weight = weight;
  entry->flags = flags;
  handle->text_count++;
  wl_redraw(handle);
  return 0;
}

int64_t sgpwl_window_title(int64_t platform, int64_t window,
                           const uint8_t *title, int64_t length) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0 || title == 0 || length < 0) return -1;
  char *copy = (char *)malloc((size_t)length + 1);
  if (copy == 0) return -1;
  memcpy(copy, title, (size_t)length);
  copy[length] = 0;
  free(handle->title);
  handle->title = copy;
  if (handle->is_top && handle->toplevel != 0) {
    xdg_toplevel_set_title(handle->toplevel, copy);
  }
  return 0;
}

int64_t sgpwl_window_focus(int64_t platform, int64_t window) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  if (handle == 0) return -1;
  g_focus = handle;
  return 0;
}

int64_t sgpwl_window_close_protocol(int64_t platform, int64_t window) {
  (void)platform;
  (void)window;
  return 0;
}

static void wl_absolute_offset(SGPWLWindow *handle, int *out_x, int *out_y) {
  int x = 0;
  int y = 0;
  SGPWLWindow *node = handle;
  while (node != 0 && !node->is_top) {
    x += node->x;
    y += node->y;
    node = node->parent;
  }
  *out_x = x;
  *out_y = y;
}

int64_t sgpwl_window_pixel(int64_t platform, int64_t window, int64_t x,
                           int64_t y) {
  (void)platform;
  SGPWLWindow *handle = wl_handle(window);
  SGPWLWindow *top = wl_top_of(handle);
  if (handle == 0 || top == 0 || top->shm_data == 0 || top->buffer == 0) return -1;
  int ox = 0;
  int oy = 0;
  wl_absolute_offset(handle, &ox, &oy);
  int px = ox + (int)x;
  int py = oy + (int)y;
  if (px < 0 || py < 0 || px >= top->buffer_w || py >= top->buffer_h) return -1;
  unsigned char *pixel = (unsigned char *)top->shm_data +
      ((size_t)py * (size_t)top->buffer_w + (size_t)px) * 4;
  return ((int64_t)pixel[2] << 16) | ((int64_t)pixel[1] << 8) | pixel[0];
}

int64_t sgpwl_next_event(int64_t platform) {
  (void)platform;
  for (;;) {
    if (g_event_count > 0) {
      SGPWLEvent *event = &g_events[g_event_head];
      g_event_head = (g_event_head + 1) % 128;
      g_event_count--;
      if (event->kind == 4 && event->target == 0) {
        SGPWLWindow *key_target = g_focus != 0 ? g_focus : g_top_list;
        g_last_window = key_target != 0 ? wl_value(key_target) : 0;
      } else {
        g_last_window = event->target;
      }
      g_last_x = event->x;
      g_last_y = event->y;
      g_last_key = event->key;
      g_last_char = event->character;
      return event->kind;
    }
    if (g_display == 0) return -1;
    if (wl_display_prepare_read(g_display) != 0) {
      wl_display_dispatch_pending(g_display);
      continue;
    }
    wl_display_flush(g_display);
    struct pollfd descriptor;
    descriptor.fd = wl_display_get_fd(g_display);
    descriptor.events = POLLIN;
    descriptor.revents = 0;
    if (poll(&descriptor, 1, -1) <= 0) {
      wl_display_cancel_read(g_display);
      continue;
    }
    if (wl_display_read_events(g_display) != 0) {
      return -1;
    }
    wl_display_dispatch_pending(g_display);
  }
}

int64_t sgpwl_event_window(int64_t platform) {
  (void)platform;
  return g_last_window;
}

int64_t sgpwl_event_x(int64_t platform) {
  (void)platform;
  return g_last_x;
}

int64_t sgpwl_event_y(int64_t platform) {
  (void)platform;
  return g_last_y;
}

int64_t sgpwl_event_key(int64_t platform) {
  (void)platform;
  return g_last_key;
}

int64_t sgpwl_event_char(int64_t platform) {
  (void)platform;
  return g_last_char;
}

/* --- Native Wayland modal dialogs and folder picker --------------------- */
static int wl_pop_raw_event(SGPWLEvent *out) {
  if (g_event_count <= 0) return 0;
  *out = g_events[g_event_head];
  g_event_head = (g_event_head + 1) % 128;
  g_event_count--;
  return 1;
}

static int wl_modal_next_event(SGPWLEvent *out) {
  for (;;) {
    if (wl_pop_raw_event(out)) return 1;
    if (g_display == 0) return 0;
    if (wl_display_prepare_read(g_display) != 0) {
      wl_display_dispatch_pending(g_display);
      continue;
    }
    wl_display_flush(g_display);
    struct pollfd pfd;
    pfd.fd = wl_display_get_fd(g_display);
    pfd.events = POLLIN;
    pfd.revents = 0;
    int ready = poll(&pfd, 1, -1);
    if (ready <= 0) {
      wl_display_cancel_read(g_display);
      if (ready < 0 && errno == EINTR) continue;
      return 0;
    }
    if (wl_display_read_events(g_display) != 0) return 0;
    wl_display_dispatch_pending(g_display);
  }
}

static int wl_dialog_key(const SGPWLEvent *event) {
  if (event->kind != 4) return 0;
  int character = event->character != 0 ? event->character : event->key;
  if (character == 13 || character == 10) return 13;
  if (character == 27) return 27;
  if (character == 8 || character == 127) return 8;
  if (character == 0xF701 || character == 0xFF54 ||
      (character == 0 && event->key == 108))
    return 1001;
  if (character == 0xF700 || character == 0xFF52 ||
      (character == 0 && event->key == 103))
    return 1002;
  if (character >= 32 && character != 0x7f) return character;
  return 0;
}

static int wl_utf8_append(char *buffer, int length, int capacity, int codepoint) {
  unsigned char bytes[4];
  int count = 0;
  if (codepoint < 0x80) {
    bytes[0] = (unsigned char)codepoint;
    count = 1;
  } else if (codepoint < 0x800) {
    bytes[0] = (unsigned char)(0xC0 | (codepoint >> 6));
    bytes[1] = (unsigned char)(0x80 | (codepoint & 0x3F));
    count = 2;
  } else if (codepoint < 0x10000) {
    bytes[0] = (unsigned char)(0xE0 | (codepoint >> 12));
    bytes[1] = (unsigned char)(0x80 | ((codepoint >> 6) & 0x3F));
    bytes[2] = (unsigned char)(0x80 | (codepoint & 0x3F));
    count = 3;
  } else {
    bytes[0] = (unsigned char)(0xF0 | (codepoint >> 18));
    bytes[1] = (unsigned char)(0x80 | ((codepoint >> 12) & 0x3F));
    bytes[2] = (unsigned char)(0x80 | ((codepoint >> 6) & 0x3F));
    bytes[3] = (unsigned char)(0x80 | (codepoint & 0x3F));
    count = 4;
  }
  if (length + count >= capacity) return length;
  memcpy(buffer + length, bytes, (size_t)count);
  return length + count;
}

static int wl_drop_last_utf8(char *buffer, int length) {
  if (length <= 0) return 0;
  int index = length - 1;
  while (index > 0 && (((unsigned char)buffer[index]) & 0xC0) == 0x80) index--;
  buffer[index] = 0;
  return index;
}

static int wl_dialog_matches(const char *text, const char *query) {
  size_t query_len = strlen(query);
  if (query_len == 0) return 1;
  size_t matched = 0;
  for (size_t i = 0; text[i] != 0 && matched < query_len; i++) {
    unsigned char c = (unsigned char)text[i];
    unsigned char q = (unsigned char)query[matched];
    if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
    if (q >= 'A' && q <= 'Z') q = (unsigned char)(q - 'A' + 'a');
    if (c == q) matched++;
  }
  return matched == query_len;
}

static int wl_dialog_refresh(char **items, int item_count, const char *query,
                             int *matches) {
  int count = 0;
  for (int i = 0; i < item_count; i++) {
    if (wl_dialog_matches(items[i], query)) matches[count++] = i;
  }
  return count;
}

static int wl_dialog_field(const char *packed, size_t total, size_t *pos,
                           char *dst, size_t capacity) {
  size_t out = 0;
  while (*pos < total && packed[*pos] != 0) {
    if (out + 1 < capacity) dst[out++] = packed[*pos];
    (*pos)++;
  }
  dst[out] = 0;
  if (*pos < total && packed[*pos] == 0) (*pos)++;
  return (int)out;
}

static void wl_dialog_draw_text(int64_t dialog, int y, const char *text) {
  sgpwl_window_text(0, dialog, 12, y, (const uint8_t *)text,
    (int64_t)strlen(text));
}

static char **wl_split_items(const char *items, int length, int *out_count) {
  *out_count = 0;
  int capacity = 8;
  char **lines = (char **)malloc((size_t)capacity * sizeof(char *));
  if (lines == 0) return 0;
  int start = 0;
  for (int i = 0; i <= length; i++) {
    if (i == length || items[i] == 10) {
      int end = i;
      if (end > start && items[end - 1] == 13) end--;
      if (end > start) {
        if (*out_count == capacity) {
          capacity *= 2;
          char **grown = (char **)realloc(lines, (size_t)capacity * sizeof(char *));
          if (grown == 0) break;
          lines = grown;
        }
        int size = end - start;
        char *line = (char *)malloc((size_t)size + 1);
        if (line == 0) break;
        memcpy(line, items + start, (size_t)size);
        line[size] = 0;
        lines[(*out_count)++] = line;
      }
      start = i + 1;
    }
  }
  return lines;
}

static void wl_free_items(char **items, int count) {
  if (items == 0) return;
  for (int i = 0; i < count; i++) free(items[i]);
  free(items);
}

static int wl_pick_compare(const void *a, const void *b) {
  const char *const *left = (const char *const *)a;
  const char *const *right = (const char *const *)b;
  return strcmp(*left, *right);
}

static int wl_pick_load(const char *directory, char ***names_out) {
  *names_out = 0;
  DIR *dir = opendir(directory);
  if (dir == 0) return 0;
  int capacity = 16;
  int count = 0;
  char **names = (char **)malloc((size_t)capacity * sizeof(char *));
  if (names == 0) { closedir(dir); return 0; }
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
  if (count > 1) qsort(names, (size_t)count, sizeof(char *), wl_pick_compare);
  *names_out = names;
  return count;
}

static void wl_pick_free(char **names, int count) {
  if (names == 0) return;
  for (int i = 0; i < count; i++) free(names[i]);
  free(names);
}

static void wl_pick_parent(const char *directory, char *out, size_t capacity) {
  size_t length = strlen(directory);
  while (length > 1 && directory[length - 1] == '/') length--;
  if (length <= 1) { snprintf(out, capacity, "%s", "/"); return; }
  size_t end = length;
  while (end > 0 && directory[end - 1] != '/') end--;
  if (end == 0) { snprintf(out, capacity, "%s", directory); return; }
  while (end > 1 && directory[end - 1] == '/') end--;
  if (end == 0) end = 1;
  size_t copy = end < capacity - 1 ? end : capacity - 1;
  memcpy(out, directory, copy);
  out[copy] = 0;
}

int64_t sgpwl_dialog_run(int64_t platform, int64_t kind, const uint8_t *packed,
                         int64_t packed_len, uint8_t *out, int64_t capacity) {
  (void)platform;
  if (packed == 0 || packed_len <= 0 || out == 0 || capacity <= 0 ||
      kind < 0 || kind > 3) return -3;
  const char *data = (const char *)packed;
  size_t total = (size_t)packed_len;
  size_t pos = 0;
  char title[256], prompt[2048], action[256];
  action[0] = 0;
  wl_dialog_field(data, total, &pos, title, sizeof(title));
  wl_dialog_field(data, total, &pos, prompt, sizeof(prompt));
  if (kind == 0) wl_dialog_field(data, total, &pos, action, sizeof(action));
  const char *items_data = pos < total ? data + pos : "";
  int items_length = pos < total ? (int)(total - pos) : 0;

  int dialog_kind = (kind == 0 || kind == 1) ? 1 : 2;
  int width = dialog_kind == 1 ? 480 : 520;
  int item_count = 0;
  char **items = 0;
  if (kind == 2 || kind == 3) {
    items = wl_split_items(items_data, items_length, &item_count);
    if (items == 0 || item_count == 0) {
      wl_free_items(items, item_count);
      return -3;
    }
  }
  int rows = item_count < 12 ? item_count : 12;
  if (rows < 1) rows = 1;
  int height = dialog_kind == 1 ? 180 : 80 + rows * 18 + 28;
  int *matches = 0;
  int match_count = item_count;
  if (dialog_kind == 2) {
    matches = (int *)malloc((size_t)(item_count > 0 ? item_count : 1) *
                            sizeof(int));
    if (matches == 0) {
      wl_free_items(items, item_count);
      return -3;
    }
    for (int i = 0; i < item_count; i++) matches[i] = i;
  }
  int64_t dialog = sgpwl_window_create(0, 0, 0, 0, width, height);
  if (dialog == 0) {
    free(matches);
    wl_free_items(items, item_count);
    return -3;
  }
  SGPWLWindow *previous_focus = g_focus;
  sgpwl_window_title(0, dialog, (const uint8_t *)title, (int64_t)strlen(title));
  sgpwl_window_show(0, dialog, 1);
  sgpwl_window_focus(0, dialog);

  char field[2049];
  int field_length = 0;
  field[0] = 0;
  char query[256];
  int query_len = 0;
  query[0] = 0;
  int selected = 0;
  int scroll = 0;
  int done = 0;
  int cancelled = 0;
  while (!done) {
    sgpwl_window_fill(0, dialog, 0xFFFFFF);
    wl_dialog_draw_text(dialog, 24, title);
    wl_dialog_draw_text(dialog, 52, prompt);
    if (dialog_kind == 1) {
      if (kind == 1) {
        char masked[2049];
        int stars = 0;
        for (int i = 0; i < field_length; i++) {
          if ((((unsigned char)field[i]) & 0xC0) != 0x80 && stars + 1 < (int)sizeof(masked))
            masked[stars++] = '*';
        }
        masked[stars] = 0;
        wl_dialog_draw_text(dialog, 84, masked);
      } else {
        wl_dialog_draw_text(dialog, 84, field);
      }
      wl_dialog_draw_text(dialog, 132, strlen(action) > 0 ? action : "");
    } else {
      char qline[272];
      snprintf(qline, sizeof(qline), "Filter: %s", query);
      wl_dialog_draw_text(dialog, 70, qline);
      if (match_count == 0) selected = 0;
      else if (selected >= match_count) selected = match_count - 1;
      if (selected < scroll) scroll = selected;
      if (selected >= scroll + 12) scroll = selected - 12 + 1;
      if (scroll < 0) scroll = 0;
      for (int row = 0; row < 12 && scroll + row < match_count; row++) {
        int filtered_index = scroll + row;
        int index = matches[filtered_index];
        char line[2048];
        int used = 0;
        if (filtered_index == selected) { line[used++] = '>'; line[used++] = ' '; }
        const char *item = items[index];
        size_t item_len = strlen(item);
        if (item_len > sizeof(line) - (size_t)used - 1)
          item_len = sizeof(line) - (size_t)used - 1;
        memcpy(line + used, item, item_len);
        used += (int)item_len;
        line[used] = 0;
        wl_dialog_draw_text(dialog, 84 + row * 18, line);
      }
    }
    sgpwl_flush(0);
    SGPWLEvent event;
    if (!wl_modal_next_event(&event)) { cancelled = 1; break; }
    if (event.kind == 1 && dialog_kind == 2 && match_count > 0) {
      int mx = event.x;
      int my = event.y;
      if (mx >= 8 && mx <= width - 8 && my >= 70 && my < 70 + 12 * 18) {
        int row = (my - 70) / 18;
        if (scroll + row < match_count) {
          selected = scroll + row;
          done = 1;
        }
      }
      continue;
    }
    if (event.kind == 3) { cancelled = 1; done = 1; break; }
    int key = wl_dialog_key(&event);
    if (key == 0) continue;
    if (key == 27) { cancelled = 1; done = 1; break; }
    if (dialog_kind == 1) {
      if (key == 13) { done = 1; break; }
      if (key == 8) {
        field_length = wl_drop_last_utf8(field, field_length);
      } else if (key >= 32) {
        field_length = wl_utf8_append(field, field_length, (int)sizeof(field), key);
        field[field_length] = 0;
      }
    } else {
      if (key == 1001) { if (match_count > 0 && selected + 1 < match_count) selected++; }
      else if (key == 1002) { if (match_count > 0 && selected > 0) selected--; }
      else if (key == 13) { if (match_count > 0) done = 1; }
      else if (key == 8) {
        if (query_len > 0) {
          query_len = wl_drop_last_utf8(query, query_len);
          query[query_len] = 0;
          match_count = wl_dialog_refresh(items, item_count, query, matches);
          selected = 0;
          scroll = 0;
        }
      } else if (key >= 32) {
        query_len = wl_utf8_append(query, query_len, (int)sizeof(query), key);
        query[query_len] = 0;
        match_count = wl_dialog_refresh(items, item_count, query, matches);
        selected = 0;
        scroll = 0;
      }
    }
  }
  int64_t result = -1;
  if (!cancelled) {
    const char *value = "";
    if (dialog_kind == 1) value = field;
    else if (match_count > 0 && selected >= 0 && selected < match_count)
      value = items[matches[selected]];
    size_t length = strlen(value);
    if ((int64_t)length > capacity) result = -2;
    else {
      memcpy(out, value, length);
      result = (int64_t)length;
    }
  }
  free(matches);
  wl_free_items(items, item_count);
  sgpwl_window_destroy(0, dialog);
  if (previous_focus != 0) g_focus = previous_focus;
  return result;
}

static int wl_pick_activate(char *cwd, size_t cwd_capacity,
                            char ***names_ptr, int *name_count_ptr,
                            int selected) {
  if (selected == 0) return 1;
  if (selected == 1) {
    if (strcmp(cwd, "/") != 0) {
      char parent[4096];
      wl_pick_parent(cwd, parent, sizeof(parent));
      snprintf(cwd, cwd_capacity, "%s", parent);
      wl_pick_free(*names_ptr, *name_count_ptr);
      *name_count_ptr = wl_pick_load(cwd, names_ptr);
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
        wl_pick_free(*names_ptr, *name_count_ptr);
        *name_count_ptr = wl_pick_load(cwd, names_ptr);
      }
    }
  }
  return 0;
}

#define WL_PICK_QUERY_MAX 256

static int wl_pick_refresh(char **names, int name_count, const char *query,
                           int *matches) {
  int count = 0;
  for (int i = 0; i < name_count; i++) {
    if (wl_dialog_matches(names[i], query)) matches[count++] = i;
  }
  return count;
}

static int wl_pick_refresh_alloc(char **names, int name_count,
                                 const char *query, int **matches_ptr) {
  int capacity = name_count > 0 ? name_count : 1;
  int *grown = (int *)realloc(*matches_ptr, (size_t)capacity * sizeof(int));
  if (grown == 0) return 0;
  *matches_ptr = grown;
  return wl_pick_refresh(names, name_count, query, grown);
}

static int wl_pick_view_index(int selected, const int *matches,
                              int match_count) {
  if (selected < 0) return -1;
  if (selected < 2) return selected;
  if (selected - 2 < match_count) return matches[selected - 2] + 2;
  return -1;
}

int64_t sgpwl_pick_folder(int64_t platform, const uint8_t *title,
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
  int height = 80 + 14 * 18 + 28;
  int64_t dialog = sgpwl_window_create(0, 0, 0, 0, width, height);
  if (dialog == 0) return -3;
  SGPWLWindow *previous_focus = g_focus;
  sgpwl_window_title(0, dialog, (const uint8_t *)dialog_title,
    (int64_t)strlen(dialog_title));
  sgpwl_window_show(0, dialog, 1);
  sgpwl_window_focus(0, dialog);
  char **names = 0;
  int name_count = wl_pick_load(cwd, &names);
  char query[WL_PICK_QUERY_MAX];
  int query_len = 0;
  query[0] = 0;
  int *matches = 0;
  int match_count = wl_pick_refresh_alloc(names, name_count, query, &matches);
  int selected = 0;
  int scroll = 0;
  int done = 0;
  int cancelled = 0;
  while (!done) {
    sgpwl_window_fill(0, dialog, 0xFFFFFF);
    wl_dialog_draw_text(dialog, 24, dialog_title);
    wl_dialog_draw_text(dialog, 50, cwd);
    char qline[WL_PICK_QUERY_MAX + 16];
    snprintf(qline, sizeof(qline), "Filter: %s", query);
    wl_dialog_draw_text(dialog, 68, qline);
    int total = match_count + 2;
    if (selected >= total) selected = total - 1;
    if (selected < scroll) scroll = selected;
    if (selected >= scroll + 14) scroll = selected - 14 + 1;
    if (scroll < 0) scroll = 0;
    for (int row = 0; row < 14 && scroll + row < total; row++) {
      int index = scroll + row;
      const char *label = "";
      if (index == 0) label = "[ Select this folder ]";
      else if (index == 1) label = "..";
      else label = names[matches[index - 2]];
      char line[2048];
      int used = 0;
      if (index == selected) { line[used++] = '>'; line[used++] = ' '; }
      size_t label_len = strlen(label);
      if (label_len > sizeof(line) - (size_t)used - 1)
        label_len = sizeof(line) - (size_t)used - 1;
      memcpy(line + used, label, label_len);
      used += (int)label_len;
      line[used] = 0;
      wl_dialog_draw_text(dialog, 82 + row * 18, line);
    }
    sgpwl_flush(0);
    SGPWLEvent event;
    if (!wl_modal_next_event(&event)) { cancelled = 1; break; }
    if (event.kind == 1) {
      int mx = event.x;
      int my = event.y;
      int total = match_count + 2;
      if (mx >= 8 && mx <= width - 8 && my >= 68 &&
          my < 68 + 14 * 18) {
        int row = (my - 68) / 18;
        if (scroll + row < total) {
          selected = scroll + row;
          int mapped = wl_pick_view_index(selected, matches, match_count);
          if (mapped >= 0 && wl_pick_activate(cwd, sizeof(cwd), &names,
                                              &name_count, mapped)) {
            done = 1;
          } else {
            query_len = 0;
            query[0] = 0;
            match_count = wl_pick_refresh_alloc(names, name_count, query,
                                                &matches);
            selected = 0;
            scroll = 0;
          }
        }
      }
      continue;
    }
    if (event.kind == 3) { cancelled = 1; done = 1; break; }
    int key = wl_dialog_key(&event);
    if (key == 27) { cancelled = 1; done = 1; break; }
    if (key == 1001) { if (selected + 1 < total) selected++; }
    else if (key == 1002) { if (selected > 0) selected--; }
    else if (key == 8) {
      if (query_len > 0) {
        query_len = wl_drop_last_utf8(query, query_len);
        query[query_len] = 0;
        match_count = wl_pick_refresh(names, name_count, query, matches);
        selected = match_count > 0 ? 2 : 0;
        scroll = 0;
      } else if (strcmp(cwd, "/") != 0) {
        char parent[4096];
        wl_pick_parent(cwd, parent, sizeof(parent));
        snprintf(cwd, sizeof(cwd), "%s", parent);
        wl_pick_free(names, name_count);
        name_count = wl_pick_load(cwd, &names);
        match_count = wl_pick_refresh_alloc(names, name_count, query, &matches);
        selected = 1;
        scroll = 0;
      }
    } else if (key == 13) {
      int mapped = wl_pick_view_index(selected, matches, match_count);
      if (mapped >= 0 && wl_pick_activate(cwd, sizeof(cwd), &names,
                                          &name_count, mapped)) {
        done = 1;
      } else {
        query_len = 0;
        query[0] = 0;
        match_count = wl_pick_refresh_alloc(names, name_count, query, &matches);
        selected = 0;
        scroll = 0;
      }
    } else if (key >= 32) {
      query_len = wl_utf8_append(query, query_len, (int)sizeof(query), key);
      query[query_len] = 0;
      match_count = wl_pick_refresh(names, name_count, query, matches);
      selected = match_count > 0 ? 2 : 0;
      scroll = 0;
    }
  }
  int64_t result = -1;
  if (!cancelled) {
    size_t length = strlen(cwd);
    if ((int64_t)length > capacity) result = -2;
    else {
      memcpy(out, cwd, length);
      result = (int64_t)length;
    }
  }
  free(matches);
  wl_pick_free(names, name_count);
  sgpwl_window_destroy(0, dialog);
  if (previous_focus != 0) g_focus = previous_focus;
  return result;
}

int64_t sgpwl_text_shaping_available(void) {
  return sgp_text_ready() ? 1 : 0;
}

int64_t sgpwl_text_width(int64_t platform, const uint8_t *text,
                         int64_t length) {
  (void)platform;
  if (text == 0 || length < 0) return -1;
  return (int64_t)sgp_text_width_px((const char *)text, (int)length, 0);
}
