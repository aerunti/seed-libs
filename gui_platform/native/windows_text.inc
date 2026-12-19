/* windows_text.inc — optional Uniscribe shaping for the Windows GDI shim.
 *
 * Loads usp10.dll dynamically so minimal Windows hosts keep the GDI TextOutW
 * fallback. ScriptItemize/ScriptLayout/ScriptShape/ScriptPlace split bidi
 * runs, shape Arabic/Indic/emoji clusters and produce glyph advances; text is
 * drawn with ExtTextOutW(ETO_GLYPH_INDEX) using the current DC font.
 */
#include <windows.h>
#include <dwrite.h>
#include <d2d1.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct SGP_SCRIPT_STATE {
  WORD uBidiLevel : 5;
  WORD fOverrideDirection : 1;
  WORD fInhibitSymSwap : 1;
  WORD fCharShape : 1;
  WORD fDigitSubstitute : 1;
  WORD fInhibitLigate : 1;
  WORD fDisplayZWG : 1;
  WORD fArabicNumContext : 1;
  WORD fGcpClusters : 1;
  WORD fReserved : 1;
  WORD fEngineReserved : 2;
} SGP_SCRIPT_STATE;

typedef struct SGP_SCRIPT_ANALYSIS {
  WORD eScript : 10;
  WORD fRTL : 1;
  WORD fLayoutRTL : 1;
  WORD fLinkBefore : 1;
  WORD fLinkAfter : 1;
  WORD fLogicalOrder : 1;
  WORD fNoGlyphIndex : 1;
  SGP_SCRIPT_STATE s;
} SGP_SCRIPT_ANALYSIS;

typedef struct SGP_SCRIPT_ITEM {
  int iCharPos;
  SGP_SCRIPT_ANALYSIS a;
} SGP_SCRIPT_ITEM;

typedef struct SGP_SCRIPT_VISATTR {
  WORD uJustification : 4;
  WORD fClusterStart : 1;
  WORD fDiacritic : 1;
  WORD fZeroWidth : 1;
  WORD fReserved : 1;
  WORD fShapeReserved : 8;
} SGP_SCRIPT_VISATTR;

typedef struct SGP_GOFFSET {
  LONG du;
  LONG dv;
} SGP_GOFFSET;

#define SGP_TEXT_MAX_ITEMS 256

typedef HRESULT (WINAPI *SGP_ScriptItemizeFn)(const WCHAR *, int, int,
  const void *, const void *, SGP_SCRIPT_ITEM *, int *);
typedef HRESULT (WINAPI *SGP_ScriptLayoutFn)(int, const BYTE *, int *, int *);
typedef HRESULT (WINAPI *SGP_ScriptShapeFn)(HDC, void **, const WCHAR *, int,
  int, SGP_SCRIPT_ANALYSIS *, WORD *, WORD *, SGP_SCRIPT_VISATTR *, int *);
typedef HRESULT (WINAPI *SGP_ScriptPlaceFn)(HDC, void **, const WORD *, int,
  const SGP_SCRIPT_VISATTR *, SGP_SCRIPT_ANALYSIS *, int *, SGP_GOFFSET *,
  ABC *);
typedef HRESULT (WINAPI *SGP_ScriptFreeCacheFn)(void **);

static int g_sgp_text_api_state;
static HMODULE g_sgp_text_usp10;
static SGP_ScriptItemizeFn g_sgp_script_itemize;
static SGP_ScriptLayoutFn g_sgp_script_layout;
static SGP_ScriptShapeFn g_sgp_script_shape;
static SGP_ScriptPlaceFn g_sgp_script_place;
static SGP_ScriptFreeCacheFn g_sgp_script_free_cache;

static int sgp_text_ensure_api(void) {
  if (g_sgp_text_api_state != 0) return g_sgp_text_api_state == 1;
  g_sgp_text_api_state = -1;
  g_sgp_text_usp10 = LoadLibraryW(L"usp10.dll");
  if (g_sgp_text_usp10 == 0) return 0;
  g_sgp_script_itemize = (SGP_ScriptItemizeFn)(void *)
    GetProcAddress(g_sgp_text_usp10, "ScriptItemize");
  g_sgp_script_layout = (SGP_ScriptLayoutFn)(void *)
    GetProcAddress(g_sgp_text_usp10, "ScriptLayout");
  g_sgp_script_shape = (SGP_ScriptShapeFn)(void *)
    GetProcAddress(g_sgp_text_usp10, "ScriptShape");
  g_sgp_script_place = (SGP_ScriptPlaceFn)(void *)
    GetProcAddress(g_sgp_text_usp10, "ScriptPlace");
  g_sgp_script_free_cache = (SGP_ScriptFreeCacheFn)(void *)
    GetProcAddress(g_sgp_text_usp10, "ScriptFreeCache");
  if (g_sgp_script_itemize == 0 || g_sgp_script_layout == 0 ||
      g_sgp_script_shape == 0 || g_sgp_script_place == 0 ||
      g_sgp_script_free_cache == 0) {
    return 0;
  }
  g_sgp_text_api_state = 1;
  return 1;
}

static int sgp_text_uniscribe_available(void) {
  return sgp_text_ensure_api() ? 1 : 0;
}

/* DirectWrite/Direct2D fallback: dynamically loads dwrite.dll and d2d1.dll
 * so minimal hosts still use Uniscribe/GDI. DirectWrite lays out bidi and
 * font fallback (including Segoe UI Emoji); ID2D1DCRenderTarget draws the
 * layout with ENABLE_COLOR_FONT so COLR/CPAL glyphs keep color on the GDI DC. */
typedef HRESULT (WINAPI *SGP_DWriteCreateFactoryFn)(DWRITE_FACTORY_TYPE,
  REFIID, IUnknown **);
typedef HRESULT (WINAPI *SGP_D2D1CreateFactoryFn)(D2D1_FACTORY_TYPE, REFIID,
  const D2D1_FACTORY_OPTIONS *, void **);

static const GUID SGP_IID_IDWriteFactory = {
  0xb859ee5a, 0xd838, 0x4b5b,
  { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 }
};
static const GUID SGP_IID_ID2D1Factory = {
  0x06152247, 0x6f50, 0x465a,
  { 0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07 }
};

static int g_sgp_dw_state;
static HMODULE g_sgp_dwrite_dll;
static HMODULE g_sgp_d2d1_dll;
static IDWriteFactory *g_sgp_dwrite_factory;
static ID2D1Factory *g_sgp_d2d1_factory;

static int sgp_text_directwrite_ready(void) {
  if (g_sgp_dw_state != 0) return g_sgp_dw_state == 1;
  g_sgp_dw_state = -1;
  g_sgp_dwrite_dll = LoadLibraryW(L"dwrite.dll");
  g_sgp_d2d1_dll = LoadLibraryW(L"d2d1.dll");
  if (g_sgp_dwrite_dll == 0 || g_sgp_d2d1_dll == 0) return 0;
  SGP_DWriteCreateFactoryFn create_dwrite =
    (SGP_DWriteCreateFactoryFn)(void *)GetProcAddress(g_sgp_dwrite_dll,
      "DWriteCreateFactory");
  SGP_D2D1CreateFactoryFn create_d2d1 =
    (SGP_D2D1CreateFactoryFn)(void *)GetProcAddress(g_sgp_d2d1_dll,
      "D2D1CreateFactory");
  if (create_dwrite == 0 || create_d2d1 == 0) return 0;
  HRESULT hr = create_dwrite(DWRITE_FACTORY_TYPE_SHARED,
    &SGP_IID_IDWriteFactory, (IUnknown **)&g_sgp_dwrite_factory);
  if (FAILED(hr) || g_sgp_dwrite_factory == 0) return 0;
  hr = create_d2d1(D2D1_FACTORY_TYPE_SINGLE_THREADED, &SGP_IID_ID2D1Factory,
    0, (void **)&g_sgp_d2d1_factory);
  if (FAILED(hr) || g_sgp_d2d1_factory == 0) {
    g_sgp_dwrite_factory->lpVtbl->Release(g_sgp_dwrite_factory);
    g_sgp_dwrite_factory = 0;
    return 0;
  }
  g_sgp_dw_state = 1;
  return 1;
}

static int sgp_text_directwrite_layout(HDC dc, const WCHAR *text, int length,
    int draw, int x, int y, int *out_width, int *out_height) {
  if (!sgp_text_directwrite_ready() || dc == 0 || text == 0 || length <= 0) {
    return -1;
  }
  WCHAR face[LF_FACESIZE];
  face[0] = 0;
  int weight = DWRITE_FONT_WEIGHT_NORMAL;
  int style = DWRITE_FONT_STYLE_NORMAL;
  int font_height = 0;
  HFONT font = (HFONT)GetCurrentObject(dc, OBJ_FONT);
  LOGFONTW lf;
  if (font != 0 && GetObjectW(font, (int)sizeof(lf), &lf) != 0) {
    int i = 0;
    while (i < LF_FACESIZE - 1 && lf.lfFaceName[i] != 0) {
      face[i] = lf.lfFaceName[i];
      i = i + 1;
    }
    face[i] = 0;
    if (lf.lfWeight > 0) weight = lf.lfWeight;
    if (lf.lfItalic != 0) style = DWRITE_FONT_STYLE_ITALIC;
    font_height = lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight;
  }
  if (face[0] == 0) GetTextFaceW(dc, LF_FACESIZE, face);
  if (face[0] == 0) {
    static const WCHAR fallback_face[] = L"Segoe UI";
    int i = 0;
    while (i < LF_FACESIZE - 1 && fallback_face[i] != 0) {
      face[i] = fallback_face[i];
      i = i + 1;
    }
    face[i] = 0;
  }
  if (font_height <= 0) {
    TEXTMETRICW metrics;
    if (GetTextMetricsW(dc, &metrics)) {
      font_height = (int)metrics.tmHeight - (int)metrics.tmInternalLeading;
      if (font_height <= 0) font_height = (int)metrics.tmHeight;
    }
  }
  if (font_height <= 0) font_height = 12;
  int dpi = (int)GetDeviceCaps(dc, LOGPIXELSY);
  if (dpi <= 0) dpi = 96;
  float font_size = (float)font_height * 96.0f / (float)dpi;
  IDWriteTextFormat *format = 0;
  HRESULT hr = g_sgp_dwrite_factory->lpVtbl->CreateTextFormat(
    g_sgp_dwrite_factory, face, 0, (DWRITE_FONT_WEIGHT)weight,
    (DWRITE_FONT_STYLE)style, DWRITE_FONT_STRETCH_NORMAL, font_size,
    L"en-us", &format);
  if (FAILED(hr) || format == 0) return -1;
  IDWriteTextLayout *layout = 0;
  hr = g_sgp_dwrite_factory->lpVtbl->CreateTextLayout(
    g_sgp_dwrite_factory, text, (UINT32)length, format, 100000.0f,
    100000.0f, &layout);
  format->lpVtbl->Release(format);
  if (FAILED(hr) || layout == 0) return -1;
  DWRITE_TEXT_METRICS text_metrics;
  ZeroMemory(&text_metrics, sizeof(text_metrics));
  hr = layout->lpVtbl->GetMetrics(layout, &text_metrics);
  if (FAILED(hr)) {
    layout->lpVtbl->Release(layout);
    return -1;
  }
  int width = (int)(text_metrics.widthIncludingTrailingWhitespace + 0.999f);
  int height = (int)(text_metrics.height + 0.999f);
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  if (draw) {
    D2D1_RENDER_TARGET_PROPERTIES props;
    ZeroMemory(&props, sizeof(props));
    props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
    props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
    ID2D1DCRenderTarget *target = 0;
    hr = g_sgp_d2d1_factory->lpVtbl->CreateDCRenderTarget(g_sgp_d2d1_factory,
      &props, &target);
    if (FAILED(hr) || target == 0) {
      layout->lpVtbl->Release(layout);
      return -1;
    }
    RECT clip;
    if (GetClipBox(dc, &clip) == ERROR || clip.right <= clip.left ||
        clip.bottom <= clip.top) {
      clip.left = 0;
      clip.top = 0;
      clip.right = (LONG)GetDeviceCaps(dc, HORZRES);
      clip.bottom = (LONG)GetDeviceCaps(dc, VERTRES);
      if (clip.right <= clip.left) clip.right = clip.left + 16384;
      if (clip.bottom <= clip.top) clip.bottom = clip.top + 16384;
    }
    hr = target->lpVtbl->BindDC(target, dc, &clip);
    if (FAILED(hr)) {
      ID2D1DCRenderTarget_Release(target);
      layout->lpVtbl->Release(layout);
      return -1;
    }
    COLORREF color = GetTextColor(dc);
    D2D1_COLOR_F brush_color;
    brush_color.r = (FLOAT)GetRValue(color) / 255.0f;
    brush_color.g = (FLOAT)GetGValue(color) / 255.0f;
    brush_color.b = (FLOAT)GetBValue(color) / 255.0f;
    brush_color.a = 1.0f;
    ID2D1SolidColorBrush *brush = 0;
    hr = ID2D1DCRenderTarget_CreateSolidColorBrush(target, &brush_color,
      0, &brush);
    if (FAILED(hr) || brush == 0) {
      ID2D1DCRenderTarget_Release(target);
      layout->lpVtbl->Release(layout);
      return -1;
    }
    ID2D1DCRenderTarget_SetTextAntialiasMode(target,
      D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    ID2D1DCRenderTarget_BeginDraw(target);
    D2D1_POINT_2F origin;
    origin.x = (FLOAT)x;
    origin.y = (FLOAT)y;
    ID2D1DCRenderTarget_DrawTextLayout(target, origin, layout,
      (ID2D1Brush *)brush, (D2D1_DRAW_TEXT_OPTIONS)4);
    hr = ID2D1DCRenderTarget_EndDraw(target, 0, 0);
    ID2D1SolidColorBrush_Release(brush);
    ID2D1DCRenderTarget_Release(target);
    if (FAILED(hr)) {
      layout->lpVtbl->Release(layout);
      return -1;
    }
  }
  if (out_width != 0) *out_width = width;
  if (out_height != 0) *out_height = height;
  layout->lpVtbl->Release(layout);
  return 0;
}

/* Shapes text with the font selected in dc. When draw != 0 it draws at (x, y)
 * using glyph indices; otherwise it only returns the shaped width/height.
 * Returns 0 on success and -1 when the caller should use the GDI fallback. */
static int sgp_text_uniscribe_layout(HDC dc, const WCHAR *text, int length,
    int draw, int x, int y, int *out_width, int *out_height) {
  if (!sgp_text_ensure_api() || dc == 0 || text == 0 || length <= 0) return -1;
  SGP_SCRIPT_ITEM items[SGP_TEXT_MAX_ITEMS];
  int item_count = 0;
  HRESULT hr = g_sgp_script_itemize(text, length, SGP_TEXT_MAX_ITEMS, 0, 0,
    items, &item_count);
  if (FAILED(hr) || item_count <= 0) return -1;
  BYTE levels[SGP_TEXT_MAX_ITEMS];
  int visual_to_logical[SGP_TEXT_MAX_ITEMS];
  int logical_to_visual[SGP_TEXT_MAX_ITEMS];
  for (int i = 0; i < item_count; i++) {
    levels[i] = (BYTE)items[i].a.s.uBidiLevel;
  }
  hr = g_sgp_script_layout(item_count, levels, visual_to_logical,
    logical_to_visual);
  if (FAILED(hr)) return -1;
  void *cache = 0;
  int cursor = draw ? (int)x : 0;
  int total_width = 0;
  int text_height = 0;
  TEXTMETRICW metrics;
  if (GetTextMetricsW(dc, &metrics)) text_height = (int)metrics.tmHeight;
  int status = 0;
  for (int visual = 0; visual < item_count && status == 0; visual++) {
    int logical = visual_to_logical[visual];
    if (logical < 0 || logical >= item_count) { status = -1; break; }
    int start = items[logical].iCharPos;
    int end = logical + 1 < item_count ? items[logical + 1].iCharPos : length;
    if (start < 0 || start > length || end < start || end > length) {
      status = -1;
      break;
    }
    int count = end - start;
    if (count <= 0) continue;
    int capacity = count * 4 + 32;
    WORD *glyphs = (WORD *)malloc((size_t)capacity * sizeof(WORD));
    WORD *clusters = (WORD *)malloc((size_t)capacity * sizeof(WORD));
    SGP_SCRIPT_VISATTR *visattr = (SGP_SCRIPT_VISATTR *)malloc(
      (size_t)capacity * sizeof(SGP_SCRIPT_VISATTR));
    int *advances = (int *)malloc((size_t)capacity * sizeof(int));
    SGP_GOFFSET *offsets = (SGP_GOFFSET *)malloc(
      (size_t)capacity * sizeof(SGP_GOFFSET));
    if (glyphs == 0 || clusters == 0 || visattr == 0 || advances == 0 ||
        offsets == 0) {
      free(glyphs); free(clusters); free(visattr); free(advances);
      free(offsets);
      status = -1;
      break;
    }
    SGP_SCRIPT_ANALYSIS analysis = items[logical].a;
    int glyph_count = 0;
    hr = g_sgp_script_shape(dc, &cache, text + start, count, capacity,
      &analysis, glyphs, clusters, visattr, &glyph_count);
    if (FAILED(hr) || glyph_count <= 0) {
      free(glyphs); free(clusters); free(visattr); free(advances);
      free(offsets);
      status = -1;
      break;
    }
    ABC abc;
    memset(&abc, 0, sizeof(abc));
    hr = g_sgp_script_place(dc, &cache, glyphs, glyph_count, visattr,
      &analysis, advances, offsets, &abc);
    if (FAILED(hr)) {
      free(glyphs); free(clusters); free(visattr); free(advances);
      free(offsets);
      status = -1;
      break;
    }
    int run_width = (int)abc.abcA + (int)abc.abcB + (int)abc.abcC;
    if (run_width <= 0) {
      for (int glyph = 0; glyph < glyph_count; glyph++) {
        if (advances[glyph] > 0) run_width += advances[glyph];
      }
    }
    if (draw) {
      ExtTextOutW(dc, cursor, (int)y, ETO_GLYPH_INDEX, 0, (LPCWSTR)glyphs,
        (UINT)glyph_count, advances);
    }
    cursor += run_width;
    total_width += run_width;
    free(glyphs);
    free(clusters);
    free(visattr);
    free(advances);
    free(offsets);
  }
  if (cache != 0) g_sgp_script_free_cache(&cache);
  if (status != 0) return -1;
  if (text_height <= 0) text_height = 16;
  if (out_width != 0) *out_width = total_width;
  if (out_height != 0) *out_height = text_height;
  return 0;
}

static int sgp_text_draw(HDC dc, int x, int y, const WCHAR *text,
    int length) {
  if (sgp_text_directwrite_layout(dc, text, length, 1, x, y, 0, 0) == 0) {
    return 0;
  }
  return sgp_text_uniscribe_layout(dc, text, length, 1, x, y, 0, 0);
}

static int sgp_text_measure(HDC dc, const WCHAR *text, int length,
    int *out_width, int *out_height) {
  if (sgp_text_directwrite_layout(dc, text, length, 0, 0, 0, out_width,
        out_height) == 0) {
    return 0;
  }
  return sgp_text_uniscribe_layout(dc, text, length, 0, 0, 0, out_width,
    out_height);
}

