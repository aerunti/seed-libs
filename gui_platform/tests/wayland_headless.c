/* wayland_headless.c — minimal headless Wayland compositor for the UI3b gate.
 *
 * Advertises wl_compositor (v4), wl_shm and xdg_wm_base (v2), answers
 * xdg_surface.configure on the first commit, and otherwise holds surfaces
 * without rendering. Enough for a client to create/map xdg-shell toplevels,
 * attach shm buffers and run the Sprout GUI fixture under WAYLAND_DISPLAY.
 *
 * Build:
 *   wayland-scanner server-header xdg-shell.xml xdg-shell-server-protocol.h
 *   wayland-scanner private-code xdg-shell.xml xdg-shell-protocol.c
 *   gcc -O2 -I. -o wayland_headless wayland_headless.c xdg-shell-protocol.c \
 *       $(pkg-config --cflags --libs wayland-server)
 */
#define _GNU_SOURCE
#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "xdg-shell-server-protocol.h"

struct SurfaceState {
  struct wl_resource *resource;
  struct wl_resource *xdg_surface;
  struct wl_resource *toplevel;
  int configured;
  int mapped;
  int has_buffer;
  char *title;
};

static struct wl_display *g_display;
static struct SurfaceState *g_surfaces[64];
static int g_surface_count;

static struct wl_resource *g_keyboards[8];
static int g_keyboard_count;
static struct wl_resource *g_pointers[8];
static int g_pointer_count;
static struct xkb_context *g_xkb_context;
static struct xkb_keymap *g_xkb_keymap;
static char *g_keymap_text;
static size_t g_keymap_size;
static uint32_t g_ctrl_mask;
static uint32_t g_shift_mask;
static uint32_t g_time_ms;
static struct SurfaceState *g_keyboard_focus;
static struct SurfaceState *g_pointer_focus;

static uint32_t next_serial(void) {
  return g_display != 0 ? wl_display_next_serial(g_display) : 1;
}

static struct SurfaceState *top_mapped_surface(void) {
  for (int i = g_surface_count - 1; i >= 0; i--) {
    if (g_surfaces[i] != 0 && g_surfaces[i]->mapped) return g_surfaces[i];
  }
  return 0;
}

static struct SurfaceState *mapped_surface_by_title(const char *title) {
  if (title == 0 || title[0] == 0) return 0;
  for (int i = g_surface_count - 1; i >= 0; i--) {
    if (g_surfaces[i] != 0 && g_surfaces[i]->mapped &&
        g_surfaces[i]->title != 0 && strcmp(g_surfaces[i]->title, title) == 0) {
      return g_surfaces[i];
    }
  }
  return 0;
}

static void send_keyboard_enter(struct SurfaceState *state) {
  if (state == 0 || !state->mapped) return;
  if (g_keyboard_focus != 0 && g_keyboard_focus != state &&
      g_keyboard_focus->resource != 0) {
    for (int i = 0; i < g_keyboard_count; i++) {
      wl_keyboard_send_leave(g_keyboards[i], next_serial(),
                             g_keyboard_focus->resource);
    }
  }
  struct wl_array keys;
  wl_array_init(&keys);
  for (int i = 0; i < g_keyboard_count; i++) {
    wl_keyboard_send_enter(g_keyboards[i], next_serial(), state->resource, &keys);
  }
  wl_array_release(&keys);
  g_keyboard_focus = state;
  if (state->resource != 0) wl_client_flush(wl_resource_get_client(state->resource));
}

static void surface_destroy(struct wl_client *client, struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void surface_attach(struct wl_client *client, struct wl_resource *resource,
                           struct wl_resource *buffer, int32_t x, int32_t y) {
  (void)client; (void)x; (void)y;
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(resource);
  if (state != 0) state->has_buffer = buffer != 0;
}
static void surface_damage(struct wl_client *client, struct wl_resource *resource,
                           int32_t x, int32_t y, int32_t width, int32_t height) {
  (void)client; (void)resource; (void)x; (void)y; (void)width; (void)height;
}
static void surface_frame(struct wl_client *client, struct wl_resource *resource,
                          uint32_t callback) {
  (void)client; (void)resource; (void)callback;
}
static void surface_set_opaque_region(struct wl_client *client,
                                      struct wl_resource *resource,
                                      struct wl_resource *region) {
  (void)client; (void)resource; (void)region;
}
static void surface_set_input_region(struct wl_client *client,
                                     struct wl_resource *resource,
                                     struct wl_resource *region) {
  (void)client; (void)resource; (void)region;
}
static void surface_commit(struct wl_client *client, struct wl_resource *resource) {
  (void)client;
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(resource);
  if (state == 0) return;
  if (state->xdg_surface != 0 && !state->configured) {
    state->configured = 1;
    if (state->toplevel != 0) {
      struct wl_array states;
      wl_array_init(&states);
      xdg_toplevel_send_configure(state->toplevel, 0, 0, &states);
      wl_array_release(&states);
    }
    xdg_surface_send_configure(state->xdg_surface, next_serial());
    wl_client_flush(wl_resource_get_client(resource));
  }
  if (state->has_buffer) {
    if (!state->mapped) {
      state->mapped = 1;
      int index = -1;
      for (int i = 0; i < g_surface_count; i++) {
        if (g_surfaces[i] == state) { index = i; break; }
      }
      if (index >= 0) {
        for (int i = index; i + 1 < g_surface_count; i++) {
          g_surfaces[i] = g_surfaces[i + 1];
        }
        g_surfaces[g_surface_count - 1] = state;
      }
      send_keyboard_enter(state);
    }
  } else {
    state->mapped = 0;
  }
}
static void surface_set_buffer_transform(struct wl_client *client,
                                         struct wl_resource *resource,
                                         int32_t transform) {
  (void)client; (void)resource; (void)transform;
}
static void surface_set_buffer_scale(struct wl_client *client,
                                     struct wl_resource *resource,
                                     int32_t scale) {
  (void)client; (void)resource; (void)scale;
}
static void surface_damage_buffer(struct wl_client *client,
                                  struct wl_resource *resource,
                                  int32_t x, int32_t y, int32_t width,
                                  int32_t height) {
  (void)client; (void)resource; (void)x; (void)y; (void)width; (void)height;
}
static void surface_offset(struct wl_client *client, struct wl_resource *resource,
                           int32_t x, int32_t y) {
  (void)client; (void)resource; (void)x; (void)y;
}

static const struct wl_surface_interface surface_impl = {
  .destroy = surface_destroy,
  .attach = surface_attach,
  .damage = surface_damage,
  .frame = surface_frame,
  .set_opaque_region = surface_set_opaque_region,
  .set_input_region = surface_set_input_region,
  .commit = surface_commit,
  .set_buffer_transform = surface_set_buffer_transform,
  .set_buffer_scale = surface_set_buffer_scale,
  .damage_buffer = surface_damage_buffer,
  .offset = surface_offset,
};

static void surface_resource_destroy(struct wl_resource *resource) {
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(resource);
  if (state == 0) return;
  for (int i = 0; i < g_surface_count; i++) {
    if (g_surfaces[i] == state) {
      for (int j = i + 1; j < g_surface_count; j++) {
        g_surfaces[j - 1] = g_surfaces[j];
      }
      g_surface_count--;
      break;
    }
  }
  if (g_keyboard_focus == state) g_keyboard_focus = 0;
  if (g_pointer_focus == state) g_pointer_focus = 0;
  free(state->title);
  free(state);
}

static void compositor_create_surface(struct wl_client *client,
                                      struct wl_resource *resource,
                                      uint32_t id) {
  if (g_surface_count >= 64) {
    wl_resource_post_no_memory(resource);
    return;
  }
  struct SurfaceState *state = (struct SurfaceState *)calloc(1, sizeof(*state));
  if (state == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  struct wl_resource *surface = wl_resource_create(client, &wl_surface_interface,
      wl_resource_get_version(resource), id);
  if (surface == 0) {
    free(state);
    wl_resource_post_no_memory(resource);
    return;
  }
  state->resource = surface;
  g_surfaces[g_surface_count++] = state;
  wl_resource_set_implementation(surface, &surface_impl, state,
                                 surface_resource_destroy);
}
static void region_destroy(struct wl_client *client, struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void region_add(struct wl_client *client, struct wl_resource *resource,
                       int32_t x, int32_t y, int32_t width, int32_t height) {
  (void)client; (void)resource; (void)x; (void)y; (void)width; (void)height;
}
static void region_subtract(struct wl_client *client, struct wl_resource *resource,
                            int32_t x, int32_t y, int32_t width, int32_t height) {
  (void)client; (void)resource; (void)x; (void)y; (void)width; (void)height;
}
static const struct wl_region_interface region_impl = {
  .destroy = region_destroy,
  .add = region_add,
  .subtract = region_subtract,
};
static void compositor_create_region(struct wl_client *client,
                                     struct wl_resource *resource, uint32_t id) {
  struct wl_resource *region = wl_resource_create(client, &wl_region_interface,
      wl_resource_get_version(resource), id);
  if (region == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  wl_resource_set_implementation(region, &region_impl, 0, 0);
}
static const struct wl_compositor_interface compositor_impl = {
  .create_surface = compositor_create_surface,
  .create_region = compositor_create_region,
};
static void compositor_bind(struct wl_client *client, void *data,
                            uint32_t version, uint32_t id) {
  (void)data;
  struct wl_resource *resource = wl_resource_create(client, &wl_compositor_interface,
      version, id);
  if (resource == 0) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &compositor_impl, 0, 0);
}

/* --- xdg-shell ---------------------------------------------------------- */
static const struct xdg_toplevel_interface xdg_toplevel_impl;
static void xdg_surface_destroy_cb(struct wl_resource *resource) {
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(resource);
  if (state != 0) state->xdg_surface = 0;
}
static void xdg_surface_destroy(struct wl_client *client,
                                struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void toplevel_destroy_cb(struct wl_resource *resource) {
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(resource);
  if (state != 0) state->toplevel = 0;
}
static void xdg_surface_get_toplevel(struct wl_client *client,
                                     struct wl_resource *resource, uint32_t id) {
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(resource);
  struct wl_resource *toplevel = wl_resource_create(client, &xdg_toplevel_interface,
      wl_resource_get_version(resource), id);
  if (toplevel == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  wl_resource_set_implementation(toplevel, &xdg_toplevel_impl, state,
                                 toplevel_destroy_cb);
  if (state != 0) state->toplevel = toplevel;
}
static void xdg_surface_get_popup(struct wl_client *client,
                                  struct wl_resource *resource, uint32_t id,
                                  struct wl_resource *parent,
                                  struct wl_resource *positioner) {
  (void)client; (void)resource; (void)id; (void)parent; (void)positioner;
}
static void xdg_surface_set_window_geometry(struct wl_client *client,
                                            struct wl_resource *resource,
                                            int32_t x, int32_t y,
                                            int32_t width, int32_t height) {
  (void)client; (void)resource; (void)x; (void)y; (void)width; (void)height;
}
static void xdg_surface_ack_configure(struct wl_client *client,
                                      struct wl_resource *resource,
                                      uint32_t serial) {
  (void)client; (void)resource; (void)serial;
}
static const struct xdg_surface_interface xdg_surface_impl = {
  .destroy = xdg_surface_destroy,
  .get_toplevel = xdg_surface_get_toplevel,
  .get_popup = xdg_surface_get_popup,
  .set_window_geometry = xdg_surface_set_window_geometry,
  .ack_configure = xdg_surface_ack_configure,
};

static void xdg_toplevel_destroy(struct wl_client *client,
                                 struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void toplevel_set_parent(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) { (void)c; (void)r; (void)p; }
static void toplevel_set_title(struct wl_client *c, struct wl_resource *r, const char *t) {
  (void)c;
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(r);
  if (state == 0) return;
  char *copy = 0;
  if (t != 0) {
    size_t length = strlen(t);
    copy = (char *)malloc(length + 1);
    if (copy == 0) return;
    memcpy(copy, t, length + 1);
  }
  free(state->title);
  state->title = copy;
}
static void toplevel_set_app_id(struct wl_client *c, struct wl_resource *r, const char *a) { (void)c; (void)r; (void)a; }
static void toplevel_show_window_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t serial, int32_t x, int32_t y) { (void)c; (void)r; (void)s; (void)serial; (void)x; (void)y; }
static void toplevel_move(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t serial) { (void)c; (void)r; (void)s; (void)serial; }
static void toplevel_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t serial, uint32_t edges) { (void)c; (void)r; (void)s; (void)serial; (void)edges; }
static void toplevel_set_max_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void toplevel_set_min_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void toplevel_set_maximized(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void toplevel_unset_maximized(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void toplevel_set_fullscreen(struct wl_client *c, struct wl_resource *r, struct wl_resource *o) { (void)c; (void)r; (void)o; }
static void toplevel_unset_fullscreen(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void toplevel_set_minimized(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static const struct xdg_toplevel_interface xdg_toplevel_impl = {
  .destroy = xdg_toplevel_destroy,
  .set_parent = toplevel_set_parent,
  .set_title = toplevel_set_title,
  .set_app_id = toplevel_set_app_id,
  .show_window_menu = toplevel_show_window_menu,
  .move = toplevel_move,
  .resize = toplevel_resize,
  .set_max_size = toplevel_set_max_size,
  .set_min_size = toplevel_set_min_size,
  .set_maximized = toplevel_set_maximized,
  .unset_maximized = toplevel_unset_maximized,
  .set_fullscreen = toplevel_set_fullscreen,
  .unset_fullscreen = toplevel_unset_fullscreen,
  .set_minimized = toplevel_set_minimized,
};

static void wm_base_destroy(struct wl_client *client, struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void wm_base_create_positioner(struct wl_client *client,
                                      struct wl_resource *resource, uint32_t id) {
  struct wl_resource *positioner = wl_resource_create(client,
      &xdg_positioner_interface, wl_resource_get_version(resource), id);
  if (positioner == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  wl_resource_set_implementation(positioner, 0, 0, 0);
}
static void wm_base_get_xdg_surface(struct wl_client *client,
                                    struct wl_resource *resource, uint32_t id,
                                    struct wl_resource *surface) {
  struct SurfaceState *state = (struct SurfaceState *)wl_resource_get_user_data(surface);
  struct wl_resource *xdg_surface = wl_resource_create(client,
      &xdg_surface_interface, wl_resource_get_version(resource), id);
  if (xdg_surface == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  wl_resource_set_implementation(xdg_surface, &xdg_surface_impl, state,
                                 xdg_surface_destroy_cb);
  if (state != 0) state->xdg_surface = xdg_surface;
}
static void wm_base_pong(struct wl_client *client, struct wl_resource *resource,
                         uint32_t serial) {
  (void)client; (void)resource; (void)serial;
}
static const struct xdg_wm_base_interface wm_base_impl = {
  .destroy = wm_base_destroy,
  .create_positioner = wm_base_create_positioner,
  .get_xdg_surface = wm_base_get_xdg_surface,
  .pong = wm_base_pong,
};
static void wm_base_bind(struct wl_client *client, void *data,
                         uint32_t version, uint32_t id) {
  (void)data;
  struct wl_resource *resource = wl_resource_create(client, &xdg_wm_base_interface,
      version, id);
  if (resource == 0) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &wm_base_impl, 0, 0);
}


/* --- Minimal seat + clipboard data device ------------------------------- */
static struct wl_resource *g_selection_source;

struct DataOfferState {
  struct wl_resource *resource;
  struct wl_resource *device;
};
struct DataDeviceState {
  struct wl_resource *resource;
};
static struct DataDeviceState *g_data_devices[8];
static int g_data_device_count;

static void data_offer_destroy_cb(struct wl_resource *resource) {
  struct DataOfferState *state =
    (struct DataOfferState *)wl_resource_get_user_data(resource);
  if (state != 0) free(state);
}

static void data_offer_accept(struct wl_client *client,
                              struct wl_resource *resource,
                              uint32_t serial, const char *mime_type) {
  (void)client; (void)resource; (void)serial; (void)mime_type;
}
static void data_offer_receive(struct wl_client *client,
                               struct wl_resource *resource,
                               const char *mime_type, int32_t fd) {
  (void)client; (void)resource;
  if (g_selection_source != 0 && mime_type != 0) {
    wl_data_source_send_send(g_selection_source, mime_type, fd);
  }
  close(fd);
}
static void data_offer_destroy(struct wl_client *client,
                               struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void data_offer_finish(struct wl_client *client,
                              struct wl_resource *resource) {
  (void)client; (void)resource;
}
static void data_offer_set_actions(struct wl_client *client,
                                   struct wl_resource *resource,
                                   uint32_t actions, uint32_t preferred) {
  (void)client; (void)resource; (void)actions; (void)preferred;
}
static const struct wl_data_offer_interface data_offer_impl = {
  .accept = data_offer_accept,
  .receive = data_offer_receive,
  .destroy = data_offer_destroy,
  .finish = data_offer_finish,
  .set_actions = data_offer_set_actions,
};

static void data_source_offer(struct wl_client *client,
                              struct wl_resource *resource,
                              const char *mime_type) {
  (void)client; (void)resource; (void)mime_type;
}
static void data_source_destroy_cb(struct wl_resource *resource) {
  if (g_selection_source == resource) g_selection_source = 0;
}
static void data_source_destroy(struct wl_client *client,
                                struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static void data_source_set_actions(struct wl_client *client,
                                    struct wl_resource *resource,
                                    uint32_t actions) {
  (void)client; (void)resource; (void)actions;
}
static const struct wl_data_source_interface data_source_impl = {
  .offer = data_source_offer,
  .destroy = data_source_destroy,
  .set_actions = data_source_set_actions,
};

static void send_selection_to_device(struct DataDeviceState *device) {
  if (device == 0 || device->resource == 0) return;
  if (g_selection_source == 0) {
    wl_data_device_send_selection(device->resource, 0);
    return;
  }
  struct wl_client *client = wl_resource_get_client(device->resource);
  struct wl_resource *offer = wl_resource_create(client, &wl_data_offer_interface,
      wl_resource_get_version(device->resource), 0);
  if (offer == 0) return;
  struct DataOfferState *state = (struct DataOfferState *)calloc(1, sizeof(*state));
  if (state == 0) {
    wl_resource_destroy(offer);
    return;
  }
  state->resource = offer;
  state->device = device->resource;
  wl_resource_set_implementation(offer, &data_offer_impl, state,
                                 data_offer_destroy_cb);
  wl_data_device_send_data_offer(device->resource, offer);
  wl_data_offer_send_offer(offer, "text/plain;charset=utf-8");
  wl_data_offer_send_offer(offer, "text/plain;charset=utf8");
  wl_data_offer_send_offer(offer, "text/plain");
  wl_data_device_send_selection(device->resource, offer);
}

static void data_device_start_drag(struct wl_client *client,
                                   struct wl_resource *resource,
                                   struct wl_resource *source,
                                   struct wl_resource *origin,
                                   struct wl_resource *icon, uint32_t serial) {
  (void)client; (void)resource; (void)source; (void)origin; (void)icon;
  (void)serial;
}
static void data_device_set_selection(struct wl_client *client,
                                      struct wl_resource *resource,
                                      struct wl_resource *source,
                                      uint32_t serial) {
  (void)client; (void)resource; (void)serial;
  struct wl_resource *previous = g_selection_source;
  g_selection_source = source;
  if (previous != 0 && previous != source) {
    wl_data_source_send_cancelled(previous);
  }
  for (int i = 0; i < g_data_device_count; i++) {
    send_selection_to_device(g_data_devices[i]);
  }
}
static void data_device_release(struct wl_client *client,
                                struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static const struct wl_data_device_interface data_device_impl = {
  .start_drag = data_device_start_drag,
  .set_selection = data_device_set_selection,
  .release = data_device_release,
};
static void data_device_destroy_cb(struct wl_resource *resource) {
  struct DataDeviceState *state =
    (struct DataDeviceState *)wl_resource_get_user_data(resource);
  if (state == 0) return;
  for (int i = 0; i < g_data_device_count; i++) {
    if (g_data_devices[i] == state) {
      for (int j = i + 1; j < g_data_device_count; j++)
        g_data_devices[j - 1] = g_data_devices[j];
      g_data_device_count--;
      break;
    }
  }
  free(state);
}
static void data_manager_create_source(struct wl_client *client,
                                       struct wl_resource *resource,
                                       uint32_t id) {
  struct wl_resource *source = wl_resource_create(client,
      &wl_data_source_interface, wl_resource_get_version(resource), id);
  if (source == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  wl_resource_set_implementation(source, &data_source_impl, 0,
                                 data_source_destroy_cb);
}
static void data_manager_get_device(struct wl_client *client,
                                    struct wl_resource *resource,
                                    uint32_t id,
                                    struct wl_resource *seat) {
  (void)seat;
  if (g_data_device_count >= 8) {
    wl_resource_post_no_memory(resource);
    return;
  }
  struct wl_resource *device = wl_resource_create(client,
      &wl_data_device_interface, wl_resource_get_version(resource), id);
  if (device == 0) {
    wl_resource_post_no_memory(resource);
    return;
  }
  struct DataDeviceState *state =
    (struct DataDeviceState *)calloc(1, sizeof(*state));
  if (state == 0) {
    wl_resource_destroy(device);
    wl_resource_post_no_memory(resource);
    return;
  }
  state->resource = device;
  g_data_devices[g_data_device_count++] = state;
  wl_resource_set_implementation(device, &data_device_impl, state,
                                 data_device_destroy_cb);
}
static void data_manager_release(struct wl_client *client,
                                 struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static const struct wl_data_device_manager_interface data_manager_impl = {
  .create_data_source = data_manager_create_source,
  .get_data_device = data_manager_get_device,
  .release = data_manager_release,
};
static void data_manager_bind(struct wl_client *client, void *data,
                              uint32_t version, uint32_t id) {
  (void)data;
  struct wl_resource *resource = wl_resource_create(client,
      &wl_data_device_manager_interface, version, id);
  if (resource == 0) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &data_manager_impl, 0, 0);
}

static void keyboard_destroy_cb(struct wl_resource *resource) {
  for (int i = 0; i < g_keyboard_count; i++) {
    if (g_keyboards[i] == resource) {
      for (int j = i + 1; j < g_keyboard_count; j++) {
        g_keyboards[j - 1] = g_keyboards[j];
      }
      g_keyboard_count--;
      break;
    }
  }
}
static void keyboard_release(struct wl_client *client,
                             struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static const struct wl_keyboard_interface keyboard_impl = {
  .release = keyboard_release,
};

static void pointer_destroy_cb(struct wl_resource *resource) {
  for (int i = 0; i < g_pointer_count; i++) {
    if (g_pointers[i] == resource) {
      for (int j = i + 1; j < g_pointer_count; j++) {
        g_pointers[j - 1] = g_pointers[j];
      }
      g_pointer_count--;
      break;
    }
  }
}
static void pointer_set_cursor(struct wl_client *client,
                               struct wl_resource *resource,
                               uint32_t serial, struct wl_resource *surface,
                               int32_t hotspot_x, int32_t hotspot_y) {
  (void)client; (void)resource; (void)serial; (void)surface;
  (void)hotspot_x; (void)hotspot_y;
}
static void pointer_release(struct wl_client *client,
                            struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static const struct wl_pointer_interface pointer_impl = {
  .set_cursor = pointer_set_cursor,
  .release = pointer_release,
};

static int send_keymap_to(struct wl_resource *keyboard) {
  if (g_keymap_text == 0 || g_keymap_size == 0) return -1;
  int fd = memfd_create("seed-wl-keymap", MFD_CLOEXEC);
  if (fd < 0) return -1;
  if (ftruncate(fd, (off_t)g_keymap_size) != 0) {
    close(fd);
    return -1;
  }
  size_t written = 0;
  while (written < g_keymap_size) {
    ssize_t n = write(fd, g_keymap_text + written, g_keymap_size - written);
    if (n <= 0) {
      close(fd);
      return -1;
    }
    written += (size_t)n;
  }
  lseek(fd, 0, SEEK_SET);
  wl_keyboard_send_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                          (uint32_t)g_keymap_size);
  close(fd);
  return 0;
}

static void seat_get_pointer(struct wl_client *client,
                             struct wl_resource *resource, uint32_t id) {
  if (g_pointer_count >= 8) {
    wl_client_post_no_memory(client);
    return;
  }
  struct wl_resource *pointer = wl_resource_create(client,
      &wl_pointer_interface, wl_resource_get_version(resource), id);
  if (pointer == 0) {
    wl_client_post_no_memory(client);
    return;
  }
  g_pointers[g_pointer_count++] = pointer;
  wl_resource_set_implementation(pointer, &pointer_impl, 0,
                                 pointer_destroy_cb);
}
static void seat_get_keyboard(struct wl_client *client,
                              struct wl_resource *resource, uint32_t id) {
  if (g_keyboard_count >= 8) {
    wl_client_post_no_memory(client);
    return;
  }
  struct wl_resource *keyboard = wl_resource_create(client,
      &wl_keyboard_interface, wl_resource_get_version(resource), id);
  if (keyboard == 0) {
    wl_client_post_no_memory(client);
    return;
  }
  g_keyboards[g_keyboard_count++] = keyboard;
  wl_resource_set_implementation(keyboard, &keyboard_impl, 0,
                                 keyboard_destroy_cb);
  send_keymap_to(keyboard);
  struct SurfaceState *top = top_mapped_surface();
  if (top != 0) send_keyboard_enter(top);
  wl_keyboard_send_modifiers(keyboard, next_serial(), 0, 0, 0, 0);
}
static void seat_get_touch(struct wl_client *client,
                           struct wl_resource *resource, uint32_t id) {
  (void)client; (void)resource; (void)id;
  wl_resource_post_error(resource, WL_SEAT_ERROR_MISSING_CAPABILITY,
                         "seat has no touch");
}
static void seat_release(struct wl_client *client,
                         struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}
static const struct wl_seat_interface seat_impl = {
  .get_pointer = seat_get_pointer,
  .get_keyboard = seat_get_keyboard,
  .get_touch = seat_get_touch,
  .release = seat_release,
};
static void seat_bind(struct wl_client *client, void *data,
                      uint32_t version, uint32_t id) {
  (void)data;
  struct wl_resource *resource = wl_resource_create(client,
      &wl_seat_interface, version, id);
  if (resource == 0) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &seat_impl, 0, 0);
  wl_seat_send_capabilities(resource,
      WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
}

/* --- Virtual input driving the real wl_seat ----------------------------- */
static uint32_t mod_mask(int index) {
  if (index < 0 || index >= 32) return 0;
  return (uint32_t)1u << (uint32_t)index;
}

static int find_keysym(uint32_t keysym, uint32_t *evdev_out, int *level_out) {
  if (g_xkb_keymap == 0) return 0;
  xkb_keycode_t min = xkb_keymap_min_keycode(g_xkb_keymap);
  xkb_keycode_t max = xkb_keymap_max_keycode(g_xkb_keymap);
  for (xkb_keycode_t kc = min; kc <= max; kc++) {
    for (uint32_t level = 0; level < 2; level++) {
      const xkb_keysym_t *syms = 0;
      int count = xkb_keymap_key_get_syms_by_level(g_xkb_keymap, kc, 0,
                                                   level, &syms);
      for (int i = 0; i < count; i++) {
        if (syms[i] == keysym) {
          *evdev_out = (uint32_t)(kc - 8);
          *level_out = (int)level;
          return 1;
        }
      }
    }
  }
  return 0;
}

static void send_key_event(uint32_t evdev, int pressed) {
  uint32_t serial = next_serial();
  g_time_ms += 10;
  uint32_t state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                           : WL_KEYBOARD_KEY_STATE_RELEASED;
  for (int i = 0; i < g_keyboard_count; i++) {
    wl_keyboard_send_key(g_keyboards[i], serial, g_time_ms, evdev, state);
  }
}

static void send_modifiers(uint32_t depressed) {
  uint32_t serial = next_serial();
  for (int i = 0; i < g_keyboard_count; i++) {
    wl_keyboard_send_modifiers(g_keyboards[i], serial, depressed, 0, 0, 0);
  }
}

static void send_keysym_with_mods(uint32_t keysym, int ctrl, int force_shift) {
  uint32_t evdev = 0;
  int level = 0;
  if (!find_keysym(keysym, &evdev, &level)) return;
  int need_shift = ((level & 1) != 0) || force_shift != 0;
  uint32_t ctrl_evdev = 0;
  uint32_t shift_evdev = 0;
  int dummy = 0;
  if (ctrl) find_keysym(XKB_KEY_Control_L, &ctrl_evdev, &dummy);
  if (need_shift) find_keysym(XKB_KEY_Shift_L, &shift_evdev, &dummy);
  uint32_t mods = 0;
  if (ctrl && ctrl_evdev != 0) {
    send_key_event(ctrl_evdev, 1);
    mods |= g_ctrl_mask;
  }
  if (need_shift && shift_evdev != 0) {
    send_key_event(shift_evdev, 1);
    mods |= g_shift_mask;
  }
  if (ctrl || need_shift) send_modifiers(mods);
  send_key_event(evdev, 1);
  send_key_event(evdev, 0);
  if (need_shift && shift_evdev != 0) send_key_event(shift_evdev, 0);
  if (ctrl && ctrl_evdev != 0) send_key_event(ctrl_evdev, 0);
  if (ctrl || need_shift) send_modifiers(0);
}

static void type_text(const char *text) {
  const unsigned char *p = (const unsigned char *)text;
  while (p != 0 && *p != 0) {
    uint32_t codepoint = 0;
    int advance = 1;
    if (*p < 0x80) {
      codepoint = *p;
      advance = 1;
    } else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
      codepoint = ((uint32_t)(*p & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
      advance = 2;
    } else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 &&
               (p[2] & 0xC0) == 0x80) {
      codepoint = ((uint32_t)(*p & 0x0F) << 12) |
                  ((uint32_t)(p[1] & 0x3F) << 6) | (uint32_t)(p[2] & 0x3F);
      advance = 3;
    } else if ((*p & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
               (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
      codepoint = ((uint32_t)(*p & 0x07) << 18) |
                  ((uint32_t)(p[1] & 0x3F) << 12) |
                  ((uint32_t)(p[2] & 0x3F) << 6) | (uint32_t)(p[3] & 0x3F);
      advance = 4;
    } else {
      p++;
      continue;
    }
    uint32_t sym = codepoint == '\n' ? XKB_KEY_Return
                                     : xkb_utf32_to_keysym(codepoint);
    if (sym != XKB_KEY_NoSymbol) send_keysym_with_mods(sym, 0, 0);
    p += advance;
  }
}

static void key_command(const char *arg) {
  int ctrl = 0;
  int shift = 0;
  const char *name = arg;
  for (;;) {
    if (strncmp(name, "ctrl+", 5) == 0) {
      ctrl = 1;
      name += 5;
      continue;
    }
    if (strncmp(name, "shift+", 6) == 0) {
      shift = 1;
      name += 6;
      continue;
    }
    break;
  }
  if (strcmp(name, "enter") == 0) name = "Return";
  else if (strcmp(name, "esc") == 0) name = "Escape";
  else if (strcmp(name, "down") == 0) name = "Down";
  else if (strcmp(name, "up") == 0) name = "Up";
  else if (strcmp(name, "backspace") == 0) name = "BackSpace";
  else if (strcmp(name, "tab") == 0) name = "Tab";
  uint32_t sym = xkb_keysym_from_name(name, XKB_KEYSYM_NO_FLAGS);
  if (sym == XKB_KEY_NoSymbol && strlen(name) == 1) {
    sym = xkb_utf32_to_keysym((unsigned char)name[0]);
  }
  if (sym == XKB_KEY_NoSymbol) return;
  send_keysym_with_mods(sym, ctrl, shift);
}

static void pointer_enter_and_motion_on(struct SurfaceState *target,
                                        int x, int y) {
  if (target == 0 || !target->mapped) return;
  if (g_pointer_focus != 0 && g_pointer_focus != target &&
      g_pointer_focus->resource != 0) {
    for (int i = 0; i < g_pointer_count; i++) {
      wl_pointer_send_leave(g_pointers[i], next_serial(),
                            g_pointer_focus->resource);
    }
  }
  for (int i = 0; i < g_pointer_count; i++) {
    uint32_t serial = next_serial();
    wl_pointer_send_enter(g_pointers[i], serial, target->resource,
                          wl_fixed_from_int(x), wl_fixed_from_int(y));
    g_time_ms += 10;
    wl_pointer_send_motion(g_pointers[i], g_time_ms,
                           wl_fixed_from_int(x), wl_fixed_from_int(y));
  }
  g_pointer_focus = target;
  if (target->resource != 0) wl_client_flush(wl_resource_get_client(target->resource));
}

static void pointer_enter_and_motion(int x, int y) {
  pointer_enter_and_motion_on(top_mapped_surface(), x, y);
}

static void pointer_motion(int x, int y) {
  g_time_ms += 10;
  for (int i = 0; i < g_pointer_count; i++) {
    wl_pointer_send_motion(g_pointers[i], g_time_ms,
                           wl_fixed_from_int(x), wl_fixed_from_int(y));
  }
}

static void pointer_button(uint32_t state) {
  g_time_ms += 10;
  uint32_t serial = next_serial();
  for (int i = 0; i < g_pointer_count; i++) {
    wl_pointer_send_button(g_pointers[i], serial, g_time_ms, 0x110, state);
  }
}

static void pointer_click_on(struct SurfaceState *target, int x, int y) {
  pointer_enter_and_motion_on(target, x, y);
  pointer_button(WL_POINTER_BUTTON_STATE_PRESSED);
  pointer_button(WL_POINTER_BUTTON_STATE_RELEASED);
}

static void pointer_click(int x, int y) {
  pointer_click_on(top_mapped_surface(), x, y);
}

static void pointer_down(int x, int y) {
  pointer_enter_and_motion(x, y);
  pointer_button(WL_POINTER_BUTTON_STATE_PRESSED);
}

static void pointer_up(int x, int y) {
  pointer_motion(x, y);
  pointer_button(WL_POINTER_BUTTON_STATE_RELEASED);
}

static void resize_surface_on(struct SurfaceState *top, int width, int height) {
  if (top == 0 || top->toplevel == 0 || top->xdg_surface == 0) return;
  struct wl_array states;
  wl_array_init(&states);
  xdg_toplevel_send_configure(top->toplevel, width, height, &states);
  wl_array_release(&states);
  xdg_surface_send_configure(top->xdg_surface, next_serial());
  if (top->resource != 0) wl_client_flush(wl_resource_get_client(top->resource));
}

static void resize_surface(int width, int height) {
  resize_surface_on(top_mapped_surface(), width, height);
}

/* Parse "[title] <a> <b>" where the last two tokens are integers. An empty
 * title selects the most recently mapped surface (legacy top-window form). */
static int parse_two_ints_with_title(const char *text, char *title,
                                     size_t title_cap, int *a, int *b) {
  const char *end = text + strlen(text);
  while (end > text && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
    end--;
  const char *p = end;
  while (p > text && p[-1] != ' ' && p[-1] != '\t') p--;
  if (p == end) return 0;
  char *ep = 0;
  long vb = strtol(p, &ep, 10);
  if (ep != end) return 0;
  const char *q = p;
  while (q > text && (q[-1] == ' ' || q[-1] == '\t')) q--;
  const char *r = q;
  while (r > text && r[-1] != ' ' && r[-1] != '\t') r--;
  if (r == q) return 0;
  ep = 0;
  long va = strtol(r, &ep, 10);
  if (ep != q) return 0;
  size_t len = (size_t)(r - text);
  while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) len--;
  if (len >= title_cap) len = title_cap - 1;
  memcpy(title, text, len);
  title[len] = 0;
  *a = (int)va;
  *b = (int)vb;
  return 1;
}

static void handle_control_line(char *line) {
  if (strncmp(line, "type ", 5) == 0) {
    type_text(line + 5);
  } else if (strncmp(line, "key ", 4) == 0) {
    key_command(line + 4);
  } else if (strncmp(line, "focus ", 6) == 0) {
    send_keyboard_enter(mapped_surface_by_title(line + 6));
  } else if (strncmp(line, "pointer_down ", 13) == 0) {
    int x = 0, y = 0;
    if (sscanf(line + 13, "%d %d", &x, &y) == 2) pointer_down(x, y);
  } else if (strncmp(line, "pointer_move ", 13) == 0) {
    int x = 0, y = 0;
    if (sscanf(line + 13, "%d %d", &x, &y) == 2) pointer_motion(x, y);
  } else if (strncmp(line, "pointer_up ", 11) == 0) {
    int x = 0, y = 0;
    if (sscanf(line + 11, "%d %d", &x, &y) == 2) pointer_up(x, y);
  } else if (strncmp(line, "pointer ", 8) == 0) {
    char title[256];
    int x = 0, y = 0;
    if (parse_two_ints_with_title(line + 8, title, sizeof(title), &x, &y)) {
      struct SurfaceState *target = title[0] != 0
        ? mapped_surface_by_title(title) : top_mapped_surface();
      pointer_click_on(target, x, y);
    }
  } else if (strncmp(line, "resize ", 7) == 0) {
    char title[256];
    int width = 0, height = 0;
    if (parse_two_ints_with_title(line + 7, title, sizeof(title), &width,
                                  &height) && width > 0 && height > 0) {
      struct SurfaceState *target = title[0] != 0
        ? mapped_surface_by_title(title) : top_mapped_surface();
      resize_surface_on(target, width, height);
    }
  }
}

static char g_control_buf[4096];
static size_t g_control_len;

static int control_readable(int fd, uint32_t mask, void *data) {
  (void)mask;
  (void)data;
  char temp[1024];
  ssize_t got = read(fd, temp, sizeof(temp));
  if (got <= 0) return 0;
  if (g_control_len + (size_t)got >= sizeof(g_control_buf)) g_control_len = 0;
  memcpy(g_control_buf + g_control_len, temp, (size_t)got);
  g_control_len += (size_t)got;
  g_control_buf[g_control_len] = 0;
  char *start = g_control_buf;
  for (;;) {
    char *newline = strchr(start, '\n');
    if (newline == 0) break;
    *newline = 0;
    if (newline > start && newline[-1] == '\r') newline[-1] = 0;
    handle_control_line(start);
    start = newline + 1;
  }
  size_t remain = (size_t)(g_control_buf + g_control_len - start);
  if (remain > 0 && start != g_control_buf) memmove(g_control_buf, start, remain);
  g_control_len = remain;
  return 0;
}

static int init_keymap(void) {
  g_xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (g_xkb_context == 0) return -1;
  struct xkb_rule_names names = {
    .rules = "evdev",
    .model = "pc105",
    .layout = "us",
    .variant = "",
    .options = "",
  };
  g_xkb_keymap = xkb_keymap_new_from_names(g_xkb_context, &names,
                                           XKB_KEYMAP_COMPILE_NO_FLAGS);
  if (g_xkb_keymap == 0) return -1;
  g_keymap_text = xkb_keymap_get_as_string(g_xkb_keymap,
                                            XKB_KEYMAP_FORMAT_TEXT_V1);
  if (g_keymap_text == 0) return -1;
  g_keymap_size = strlen(g_keymap_text) + 1;
  g_ctrl_mask = mod_mask(xkb_keymap_mod_get_index(g_xkb_keymap,
                                                  XKB_MOD_NAME_CTRL));
  g_shift_mask = mod_mask(xkb_keymap_mod_get_index(g_xkb_keymap,
                                                   XKB_MOD_NAME_SHIFT));
  return 0;
}

int main(int argc, char **argv) {
  const char *socket_name = argc > 1 ? argv[1] : "wayland-seed";
  const char *control_path = argc > 2 ? argv[2] : 0;
  struct wl_display *display = wl_display_create();
  if (display == 0) {
    fprintf(stderr, "wayland_headless: could not create display\n");
    return 1;
  }
  g_display = display;
  if (init_keymap() != 0) {
    fprintf(stderr, "wayland_headless: could not create xkb keymap\n");
    return 1;
  }
  wl_display_init_shm(display);
  if (wl_global_create(display, &wl_compositor_interface, 4, 0,
                       compositor_bind) == 0 ||
      wl_global_create(display, &xdg_wm_base_interface, 2, 0,
                       wm_base_bind) == 0 ||
      wl_global_create(display, &wl_seat_interface, 4, 0,
                       seat_bind) == 0 ||
      wl_global_create(display, &wl_data_device_manager_interface, 3, 0,
                       data_manager_bind) == 0) {
    fprintf(stderr, "wayland_headless: could not create globals\n");
    return 1;
  }
  if (wl_display_add_socket(display, socket_name) != 0) {
    fprintf(stderr, "wayland_headless: could not add socket %s\n", socket_name);
    return 1;
  }
  if (control_path != 0) {
    int control_fd = open(control_path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (control_fd < 0) {
      fprintf(stderr, "wayland_headless: could not open control %s: %s\n",
              control_path, strerror(errno));
      return 1;
    }
    struct wl_event_loop *loop = wl_display_get_event_loop(display);
    wl_event_loop_add_fd(loop, control_fd, WL_EVENT_READABLE,
                         control_readable, 0);
  }
  printf("READY\n");
  fflush(stdout);
  wl_display_run(display);
  wl_display_destroy(display);
  return 0;
}
