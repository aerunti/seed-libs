/* linux_text.inc — optional PangoCairo shaping for Linux X11/Wayland shims.
 *
 * PangoCairo/HarfBuzz are loaded dynamically so minimal Linux hosts keep the
 * existing Xft/cairo text fallback; when the runtime libraries are present,
 * text is shaped with the same Pango layout in both X11 and Wayland shims and
 * bidi/emoji/ligature clusters come from the system text stack.
 */
#include <dlfcn.h>

typedef struct SGPTextPangoApi {
  int state;
  void *pango_cairo;
  void *pango;
  void *gobject;
  void *font_description;
  void *(*create_layout)(void *cr);
  void (*layout_set_text)(void *layout, const char *text, int length);
  void (*layout_set_font_description)(void *layout, void *desc);
  void *(*font_description_from_string)(const char *text);
  void (*font_description_free)(void *desc);
  void (*layout_get_pixel_size)(void *layout, int *width, int *height);
  int (*layout_get_baseline)(void *layout);
  void (*show_layout)(void *cr, void *layout);
  void (*object_unref)(void *object);
} SGPTextPangoApi;

static SGPTextPangoApi g_sgp_text_pango;

static int sgp_text_load_symbol(void *handle, const char *name, void **out) {
  *out = dlsym(handle, name);
  return *out != 0;
}

static void sgp_text_init(void) {
  if (g_sgp_text_pango.state != 0) return;
  g_sgp_text_pango.state = -1;
  void *pc = dlopen("libpangocairo-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
  void *pa = dlopen("libpango-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
  void *go = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!pc || !pa || !go) return;
  if (!sgp_text_load_symbol(pc, "pango_cairo_create_layout",
        (void **)&g_sgp_text_pango.create_layout) ||
      !sgp_text_load_symbol(pc, "pango_cairo_show_layout",
        (void **)&g_sgp_text_pango.show_layout) ||
      !sgp_text_load_symbol(pa, "pango_layout_set_text",
        (void **)&g_sgp_text_pango.layout_set_text) ||
      !sgp_text_load_symbol(pa, "pango_layout_set_font_description",
        (void **)&g_sgp_text_pango.layout_set_font_description) ||
      !sgp_text_load_symbol(pa, "pango_font_description_from_string",
        (void **)&g_sgp_text_pango.font_description_from_string) ||
      !sgp_text_load_symbol(pa, "pango_font_description_free",
        (void **)&g_sgp_text_pango.font_description_free) ||
      !sgp_text_load_symbol(pa, "pango_layout_get_pixel_size",
        (void **)&g_sgp_text_pango.layout_get_pixel_size) ||
      !sgp_text_load_symbol(pa, "pango_layout_get_baseline",
        (void **)&g_sgp_text_pango.layout_get_baseline) ||
      !sgp_text_load_symbol(go, "g_object_unref",
        (void **)&g_sgp_text_pango.object_unref)) {
    return;
  }
  g_sgp_text_pango.pango_cairo = pc;
  g_sgp_text_pango.pango = pa;
  g_sgp_text_pango.gobject = go;
  g_sgp_text_pango.font_description =
    g_sgp_text_pango.font_description_from_string("DejaVu Sans 9");
  if (!g_sgp_text_pango.font_description) {
    g_sgp_text_pango.font_description =
      g_sgp_text_pango.font_description_from_string("Sans 9");
  }
  if (!g_sgp_text_pango.font_description) return;
  g_sgp_text_pango.state = 1;
}

static int sgp_text_ready(void) {
  sgp_text_init();
  return g_sgp_text_pango.state == 1;
}

static void sgp_text_layout_configure(void *layout, const char *text,
                                      int length) {
  if (layout == 0) return;
  g_sgp_text_pango.layout_set_text(layout, text, length);
  if (g_sgp_text_pango.font_description != 0) {
    g_sgp_text_pango.layout_set_font_description(layout,
      g_sgp_text_pango.font_description);
  }
}

static int sgp_text_width_px(const char *text, int length, int *height_out) {
  if (!sgp_text_ready() || text == 0 || length < 0) return -1;
  cairo_surface_t *surface =
    cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
  if (surface == 0) return -1;
  cairo_t *cr = cairo_create(surface);
  if (cr == 0) {
    cairo_surface_destroy(surface);
    return -1;
  }
  void *layout = g_sgp_text_pango.create_layout(cr);
  int width = -1;
  if (layout != 0) {
    sgp_text_layout_configure(layout, text, length);
    int height = 0;
    g_sgp_text_pango.layout_get_pixel_size(layout, &width, &height);
    if (height_out != 0) *height_out = height;
    g_sgp_text_pango.object_unref(layout);
  }
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  return width;
}

/* Draws text at baseline (x, baseline_y) when PangoCairo is available.
 * Returns 0 when drawn, -1 when the caller should use its legacy fallback. */
static int sgp_text_draw_cairo(cairo_t *cr, int x, int baseline_y,
                               const char *text, int length) {
  if (cr == 0 || text == 0 || length <= 0 || !sgp_text_ready()) return -1;
  void *layout = g_sgp_text_pango.create_layout(cr);
  if (layout == 0) return -1;
  sgp_text_layout_configure(layout, text, length);
  int baseline = g_sgp_text_pango.layout_get_baseline(layout);
  cairo_save(cr);
  cairo_move_to(cr, (double)x, (double)baseline_y - (double)baseline / 1024.0);
  g_sgp_text_pango.show_layout(cr, layout);
  cairo_restore(cr);
  g_sgp_text_pango.object_unref(layout);
  return 0;
}
