/* windows.c — GDI neutral shim for seed-libs/gui_platform on Windows.
 *
 * Provides the same scalar sgp_* contract as native/linux.c and native/macos.m
 * so target-independent code can use the neutral window/surface contract on
 * Windows. Sprout's rich Win32 workbench controls still use the legacy
 * sprout_win32.dll adapter through gui_platform/windows.sd extension wrappers.
 *
 * Build (MinGW-w64):
 *   gcc -shared -O2 -o libseed_gui_windows.dll native/windows.c -luser32 -lgdi32
 */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <wchar.h>
#include <ole2.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#include <uiautomationclient.h>

#include "windows_text.inc"
#include "windows_terminal.inc"

typedef struct SGPLine {
  wchar_t *text;
  int x;
  int y;
  COLORREF color;
} SGPLine;

typedef struct SGPRect {
  int x;
  int y;
  int width;
  int height;
  COLORREF color;
} SGPRect;

// Accessibility metadata pushed from the Seed semantic model. The flag bits
// follow gui_core's A11Y_STATE_* values.
typedef struct SGPAccessible {
  char role[32];
  char *label;
  int64_t flags;
  int64_t actions;
} SGPAccessible;

typedef struct SGPProvider SGPProvider;
typedef struct SGPTextRange SGPTextRange;

typedef struct SGPProvider {
  IRawElementProviderSimple simple;
  IInvokeProvider invoke;
  ITextProvider text;
  ITextProvider2 text2;
  IValueProvider value;
  IRawElementProviderFragment fragment;
  IRawElementProviderFragmentRoot fragment_root;
  IMarshal *marshal;
  ITextRangeProvider *selection;
  LONG refs;
  HWND hwnd;
} SGPProvider;

typedef struct SGPTextRange {
  ITextRangeProvider iface;
  LONG refs;
  SGPProvider *owner;
  IMarshal *marshal;
  int start;
  int end;
} SGPTextRange;

typedef struct SGPWindow {
  HWND hwnd;
  SGPAccessible *accessible;
  SGPProvider *provider;
  wchar_t *ime_composition;
  int ime_length;
  int is_top;
  struct SGPWindow *parent;
  COLORREF background;
  SGPLine *lines;
  int line_count;
  int line_capacity;
  SGPRect *rects;
  int rect_count;
  int rect_capacity;
  int last_w;
  int last_h;
} SGPWindow;

static SGPWindow *sgp_window_from_hwnd(HWND hwnd);
static ITextProviderVtbl g_sgp_text_vtbl;
static ITextProvider2Vtbl g_sgp_text2_vtbl;
static IValueProviderVtbl g_sgp_value_vtbl;
static HRESULT STDMETHODCALLTYPE sgp_text_get_document_range(
  ITextProvider *self, ITextRangeProvider **out);
static IRawElementProviderFragmentVtbl g_sgp_fragment_vtbl;
static IRawElementProviderFragmentRootVtbl g_sgp_fragment_root_vtbl;

static const GUID SGP_GUID_IUnknown =
  {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID SGP_GUID_ProviderSimple =
  {0xD6DD68D1, 0x86FD, 0x4332, {0x86, 0x66, 0x9A, 0xBE, 0xDE, 0xA2, 0xD2, 0x4C}};
static const GUID SGP_GUID_InvokeProvider =
  {0x54FCB24B, 0xE18E, 0x47A2, {0xB4, 0xD3, 0xEC, 0xCB, 0xE7, 0x75, 0x99, 0xA2}};
static const GUID SGP_GUID_TextProvider =
  {0x3589c92c, 0x63f3, 0x4367, {0x99, 0xbb, 0xad, 0xa6, 0x53, 0xb7, 0x7c, 0xf2}};
static const GUID SGP_GUID_TextProvider2 =
  {0x0dc5e6ed, 0x3e16, 0x4bf1, {0x8f, 0x9a, 0xa9, 0x79, 0x87, 0x8b, 0xc1, 0x95}};
static const GUID SGP_GUID_TextRangeProvider =
  {0x5347ad7b, 0xc355, 0x46f8, {0xaf, 0xf5, 0x90, 0x90, 0x33, 0x58, 0x2f, 0x63}};
// IAgileObject (a marker interface): objects that are free-threaded can be
// passed across apartments without a registered proxy/stub.
static const GUID SGP_GUID_IMarshal =
  {0x00000003, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
// Cached free-threaded marshaler: lets the proxy hand our in-proc objects to
// another apartment without a registered proxy/stub.
// One free-threaded marshaler per object: it is bound to the identity it was
// created for, so it cannot be shared between providers and ranges.
static void sgp_provide_marshal(IUnknown *identity, IMarshal **slot,
    void **out) {
  if (*slot == 0) {
    IUnknown *created = 0;
    if (SUCCEEDED(CoCreateFreeThreadedMarshaler(identity, &created)) &&
        created != 0) {
      if (FAILED(created->lpVtbl->QueryInterface(created, &SGP_GUID_IMarshal,
            (void **)slot))) {
        *slot = 0;
      }
      created->lpVtbl->Release(created);
    }
  }
  if (*slot != 0) {
    (*slot)->lpVtbl->AddRef(*slot);
    *out = *slot;
  }
}
static const GUID SGP_GUID_AgileObject =
  {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID SGP_GUID_ValueProvider =
  {0xc3544adc, 0x1d6a, 0x4fd8, {0xb0, 0x1d, 0x1f, 0x2b, 0x2a, 0x6e, 0x5c, 0x8e}};
static const GUID SGP_GUID_Fragment =
  {0xf7063da8, 0x8359, 0x439c, {0x92, 0x97, 0xbb, 0xc5, 0x29, 0x9a, 0x7d, 0x87}};
static const GUID SGP_GUID_FragmentRoot =
  {0x620ce2a5, 0xab8f, 0x40a9, {0x86, 0xcb, 0xde, 0x3c, 0x75, 0x59, 0x9b, 0x58}};

// gui_core semantic state bits mirrored from the Seed model.
#define SGP_A11Y_FOCUSABLE 1
#define SGP_A11Y_FOCUSED 2
#define SGP_A11Y_VISIBLE 4
#define SGP_A11Y_DISABLED 64

static const wchar_t *SGP_CLASS = L"SeedGuiNeutralWindow";
static HINSTANCE g_instance;
static int g_class_registered;
static int g_pending_event;
static int64_t g_last_window;
static int64_t g_last_x;
static int64_t g_last_y;
static int64_t g_last_key;
static int64_t g_last_char;

static wchar_t *sgp_wide_from_utf8(const uint8_t *text, int length) {
  if (length < 0 || (length > 0 && text == 0)) return 0;
  int count = MultiByteToWideChar(CP_UTF8, 0, (const char *)text, length, 0, 0);
  if (count < 0) return 0;
  wchar_t *wide = (wchar_t *)malloc(((size_t)count + 1) * sizeof(wchar_t));
  if (wide == 0) return 0;
  if (count > 0) {
    MultiByteToWideChar(CP_UTF8, 0, (const char *)text, length, wide, count);
  }
  wide[count] = 0;
  return wide;
}

static SGPWindow *sgp_handle(int64_t value) {
  return (SGPWindow *)(uintptr_t)value;
}

#include "webview_windows.inc"

static int64_t sgp_value(SGPWindow *handle) {
  return (int64_t)(uintptr_t)handle;
}

static void sgp_clear_lines(SGPWindow *handle) {
  if (handle == 0) return;
  for (int i = 0; i < handle->line_count; i++) free(handle->lines[i].text);
  handle->line_count = 0;
  handle->rect_count = 0;
}

static SGPProvider *sgp_provider_from_simple(IRawElementProviderSimple *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, simple));
}

static ULONG STDMETHODCALLTYPE sgp_provider_add_ref(
    IRawElementProviderSimple *self) {
  SGPProvider *provider = sgp_provider_from_simple(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_provider_release(
    IRawElementProviderSimple *self) {
  SGPProvider *provider = sgp_provider_from_simple(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_provider_query_interface(
    IRawElementProviderSimple *self, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_provider_from_simple(self);
  if (IsEqualGUID(riid, &SGP_GUID_AgileObject)) {
    *out = self;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  if (IsEqualGUID(riid, &SGP_GUID_IMarshal)) {
    sgp_provide_marshal((IUnknown *)self, &provider->marshal, out);
    return *out != NULL ? S_OK : E_NOINTERFACE;
  }
  if (IsEqualGUID(riid, &SGP_GUID_IUnknown) ||
      IsEqualGUID(riid, &SGP_GUID_ProviderSimple)) {
    *out = self;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  SGPWindow *handle = sgp_window_from_hwnd(provider->hwnd);
  if (handle != 0 && handle->accessible != 0 &&
      strcmp(handle->accessible->role, "button") == 0 &&
      IsEqualGUID(riid, &SGP_GUID_InvokeProvider)) {
    *out = &provider->invoke;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  if (handle != 0 && handle->accessible != 0 &&
      (strcmp(handle->accessible->role, "textbox") == 0 ||
       strcmp(handle->accessible->role, "password") == 0) &&
      IsEqualGUID(riid, &SGP_GUID_TextProvider2)) {
    *out = &provider->text2;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  if (IsEqualGUID(riid, &SGP_GUID_Fragment)) {
    *out = &provider->fragment;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  if (GetParent(provider->hwnd) == 0 &&
      IsEqualGUID(riid, &SGP_GUID_FragmentRoot)) {
    *out = &provider->fragment_root;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  if (handle != 0 && handle->accessible != 0 &&
      (strcmp(handle->accessible->role, "textbox") == 0 ||
       strcmp(handle->accessible->role, "password") == 0) &&
      IsEqualGUID(riid, &SGP_GUID_ValueProvider)) {
    *out = &provider->value;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  if (handle != 0 && handle->accessible != 0 &&
      (strcmp(handle->accessible->role, "textbox") == 0 ||
       strcmp(handle->accessible->role, "password") == 0) &&
      IsEqualGUID(riid, &SGP_GUID_TextProvider)) {
    *out = &provider->text;
    sgp_provider_add_ref(self);
    return S_OK;
  }
  return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE sgp_provider_options(
    IRawElementProviderSimple *self, enum ProviderOptions *options) {
  (void)self;
  if (!options) return E_POINTER;
  *options = (enum ProviderOptions)(ProviderOptions_ServerSideProvider |
    ProviderOptions_UseComThreading);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_provider_get_pattern(
    IRawElementProviderSimple *self, PATTERNID pattern_id, IUnknown **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_provider_from_simple(self);
  SGPWindow *handle = sgp_window_from_hwnd(provider->hwnd);
  if (handle == 0 || handle->accessible == 0) return S_OK;
  if (pattern_id == UIA_InvokePatternId &&
      strcmp(handle->accessible->role, "button") == 0) {
    *out = (IUnknown *)&provider->invoke;
    sgp_provider_add_ref(self);
  } else if (pattern_id == UIA_TextPatternId &&
             (strcmp(handle->accessible->role, "textbox") == 0 ||
              strcmp(handle->accessible->role, "password") == 0)) {
    *out = (IUnknown *)&provider->text;
    sgp_provider_add_ref(self);
  } else if (pattern_id == UIA_TextPattern2Id &&
             (strcmp(handle->accessible->role, "textbox") == 0 ||
              strcmp(handle->accessible->role, "password") == 0)) {
    *out = (IUnknown *)&provider->text2;
    sgp_provider_add_ref(self);
  }
  return S_OK;
}

static SGPWindow *sgp_window_from_hwnd(HWND hwnd) {
  if (hwnd == 0) return 0;
  wchar_t name[64];
  if (GetClassNameW(hwnd, name, 64) <= 0) return 0;
  if (wcscmp(name, SGP_CLASS) != 0) return 0;
  SGPWindow *handle =
    (SGPWindow *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (handle == 0 || handle->hwnd != hwnd) return 0;
  return handle;
}

static BSTR sgp_bstr_from_utf8(const char *text) {
  if (text == 0) return SysAllocString(L"");
  int count = MultiByteToWideChar(CP_UTF8, 0, text, -1, 0, 0);
  if (count <= 0) return SysAllocString(L"");
  wchar_t *wide = (wchar_t *)malloc((size_t)count * sizeof(wchar_t));
  if (wide == 0) return SysAllocString(L"");
  MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, count);
  BSTR out = SysAllocString(wide);
  free(wide);
  return out;
}

// Seed semantic role -> UIA control type.
static int sgp_control_type(const char *role) {
  if (strcmp(role, "button") == 0) return UIA_ButtonControlTypeId;
  if (strcmp(role, "textbox") == 0) return UIA_EditControlTypeId;
  if (strcmp(role, "password") == 0) return UIA_EditControlTypeId;
  if (strcmp(role, "list") == 0) return UIA_ListControlTypeId;
  if (strcmp(role, "tabs") == 0) return UIA_TabControlTypeId;
  if (strcmp(role, "label") == 0) return UIA_TextControlTypeId;
  if (strcmp(role, "status") == 0) return UIA_StatusBarControlTypeId;
  if (strcmp(role, "image") == 0) return UIA_ImageControlTypeId;
  if (strcmp(role, "check_box") == 0) return UIA_CheckBoxControlTypeId;
  return UIA_PaneControlTypeId;
}

static HRESULT STDMETHODCALLTYPE sgp_provider_get_property(
    IRawElementProviderSimple *self, PROPERTYID property_id, VARIANT *out) {
  if (!out) return E_POINTER;
  VariantInit(out);
  SGPProvider *provider = sgp_provider_from_simple(self);
  SGPWindow *handle = sgp_window_from_hwnd(provider->hwnd);
  SGPAccessible *data = handle != 0 ? handle->accessible : 0;
  const char *label = data != 0 && data->label != 0 ? data->label : "";
  const char *role = data != 0 ? data->role : "";
  int64_t flags = data != 0 ? data->flags : 0;
  if (property_id == UIA_NamePropertyId) {
    out->vt = VT_BSTR;
    out->bstrVal = sgp_bstr_from_utf8(label);
    return S_OK;
  }
  if (property_id == UIA_ControlTypePropertyId) {
    out->vt = VT_I4;
    out->lVal = sgp_control_type(role);
    return S_OK;
  }
  if (property_id == UIA_AutomationIdPropertyId) {
    out->vt = VT_BSTR;
    out->bstrVal = sgp_bstr_from_utf8(role);
    return S_OK;
  }
  if (property_id == UIA_IsEnabledPropertyId) {
    out->vt = VT_BOOL;
    out->boolVal = (flags & SGP_A11Y_DISABLED) != 0 ? VARIANT_FALSE :
      VARIANT_TRUE;
    return S_OK;
  }
  if (property_id == UIA_IsKeyboardFocusablePropertyId) {
    out->vt = VT_BOOL;
    out->boolVal = (flags & SGP_A11Y_FOCUSABLE) != 0 ? VARIANT_TRUE :
      VARIANT_FALSE;
    return S_OK;
  }
  if (property_id == UIA_HasKeyboardFocusPropertyId) {
    out->vt = VT_BOOL;
    out->boolVal = (flags & SGP_A11Y_FOCUSED) != 0 ? VARIANT_TRUE :
      VARIANT_FALSE;
    return S_OK;
  }
  if (property_id == UIA_IsOffscreenPropertyId) {
    out->vt = VT_BOOL;
    out->boolVal = (flags & SGP_A11Y_VISIBLE) != 0 ? VARIANT_FALSE :
      VARIANT_TRUE;
    return S_OK;
  }
  if (property_id == UIA_IsControlElementPropertyId ||
      property_id == UIA_IsContentElementPropertyId) {
    out->vt = VT_BOOL;
    out->boolVal = VARIANT_TRUE;
    return S_OK;
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_provider_host_provider(
    IRawElementProviderSimple *self, IRawElementProviderSimple **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_provider_from_simple(self);
  return UiaHostProviderFromHwnd(provider->hwnd, out);
}

static SGPProvider *sgp_provider_from_invoke(IInvokeProvider *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, invoke));
}

static HRESULT STDMETHODCALLTYPE sgp_invoke_query_interface(
    IInvokeProvider *self, REFIID riid, void **out) {
  SGPProvider *provider = sgp_provider_from_invoke(self);
  return sgp_provider_query_interface(&provider->simple, riid, out);
}

static ULONG STDMETHODCALLTYPE sgp_invoke_add_ref(IInvokeProvider *self) {
  SGPProvider *provider = sgp_provider_from_invoke(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_invoke_release(IInvokeProvider *self) {
  SGPProvider *provider = sgp_provider_from_invoke(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_invoke_invoke(IInvokeProvider *self) {
  SGPProvider *provider = sgp_provider_from_invoke(self);
  PostMessageW(provider->hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 2));
  PostMessageW(provider->hwnd, WM_LBUTTONUP, 0, MAKELPARAM(2, 2));
  return S_OK;
}

static IInvokeProviderVtbl g_sgp_invoke_vtbl = {
  sgp_invoke_query_interface,
  sgp_invoke_add_ref,
  sgp_invoke_release,
  sgp_invoke_invoke
};

static IRawElementProviderSimpleVtbl g_sgp_provider_vtbl = {
  sgp_provider_query_interface,
  sgp_provider_add_ref,
  sgp_provider_release,
  sgp_provider_options,
  sgp_provider_get_pattern,
  sgp_provider_get_property,
  sgp_provider_host_provider
};

static SGPProvider *sgp_provider_for(SGPWindow *handle) {
  if (handle == 0 || handle->hwnd == 0) return 0;
  if (handle->provider != 0) return handle->provider;
  SGPProvider *provider = (SGPProvider *)calloc(1, sizeof(SGPProvider));
  if (provider == 0) return 0;
  provider->simple.lpVtbl = &g_sgp_provider_vtbl;
  provider->invoke.lpVtbl = &g_sgp_invoke_vtbl;
  provider->text.lpVtbl = &g_sgp_text_vtbl;
  provider->text2.lpVtbl = &g_sgp_text2_vtbl;
  provider->value.lpVtbl = &g_sgp_value_vtbl;
  provider->fragment.lpVtbl = &g_sgp_fragment_vtbl;
  provider->fragment_root.lpVtbl = &g_sgp_fragment_root_vtbl;
  provider->refs = 1;
  provider->hwnd = handle->hwnd;
  handle->provider = provider;
  return provider;
}

static LRESULT CALLBACK sgp_window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam) {
  SGPWindow *handle = (SGPWindow *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  switch (message) {
    case WM_PAINT: {
      PAINTSTRUCT paint;
      HDC dc = BeginPaint(hwnd, &paint);
      RECT rc;
      GetClientRect(hwnd, &rc);
      COLORREF color = handle != 0 ? handle->background : RGB(255, 255, 255);
      HBRUSH brush = CreateSolidBrush(color);
      FillRect(dc, &rc, brush);
      DeleteObject(brush);
      if (handle != 0) {
        SetBkMode(dc, TRANSPARENT);
        for (int i = 0; i < handle->rect_count; i++) {
          RECT area;
          area.left = handle->rects[i].x;
          area.top = handle->rects[i].y;
          area.right = area.left + handle->rects[i].width;
          area.bottom = area.top + handle->rects[i].height;
          HBRUSH brush = CreateSolidBrush(handle->rects[i].color);
          FillRect(dc, &area, brush);
          DeleteObject(brush);
        }
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HGDIOBJ old = SelectObject(dc, font);
        for (int i = 0; i < handle->line_count; i++) {
          if (handle->lines[i].text == 0) continue;
          SetTextColor(dc, handle->lines[i].color);
          int text_len = (int)wcslen(handle->lines[i].text);
          if (sgp_text_draw(dc, handle->lines[i].x,
                handle->lines[i].y, handle->lines[i].text, text_len) != 0) {
            TextOutW(dc, handle->lines[i].x, handle->lines[i].y,
                     handle->lines[i].text, text_len);
          }
        }
        SelectObject(dc, old);
      }
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_LBUTTONDOWN:
      if (g_pending_event == 0 && handle != 0) {
        g_pending_event = 1;
        g_last_window = sgp_value(handle);
        g_last_x = (int16_t)LOWORD(lparam);
        g_last_y = (int16_t)HIWORD(lparam);
      }
      return 0;
    case WM_CHAR:
      if (g_pending_event == 0 && handle != 0) {
        g_pending_event = 4;
        g_last_window = sgp_value(handle);
        g_last_char = (wchar_t)wparam;
        g_last_key = (wchar_t)wparam;
      }
      return 0;
    case WM_SIZE:
      if (handle != 0 && handle->is_top) {
        int width = LOWORD(lparam);
        int height = HIWORD(lparam);
        if (width > 0 && height > 0 &&
            (width != handle->last_w || height != handle->last_h)) {
          handle->last_w = width;
          handle->last_h = height;
          if (g_pending_event == 0) {
            g_pending_event = 2;
            g_last_window = sgp_value(handle);
            g_last_x = width;
            g_last_y = height;
          }
        }
      }
      return 0;
    case WM_IME_STARTCOMPOSITION:
      if (handle != 0) {
        free(handle->ime_composition);
        handle->ime_composition = 0;
        handle->ime_length = 0;
      }
      return 0;
    case WM_IME_COMPOSITION: {
      if (handle == 0) break;
      HIMC context = ImmGetContext(hwnd);
      if (context == 0) break;
      if ((lparam & GCS_COMPSTR) != 0) {
        LONG size = ImmGetCompositionStringW(context, GCS_COMPSTR, 0, 0);
        free(handle->ime_composition);
        handle->ime_composition = 0;
        handle->ime_length = 0;
        if (size > 0) {
          handle->ime_composition =
            (wchar_t *)malloc(((size_t)size + sizeof(wchar_t)));
          if (handle->ime_composition != 0) {
            ImmGetCompositionStringW(context, GCS_COMPSTR,
              handle->ime_composition, (DWORD)size);
            handle->ime_length = (int)(size / (LONG)sizeof(wchar_t));
            handle->ime_composition[handle->ime_length] = 0;
          }
        }
      }
      if ((lparam & GCS_RESULTSTR) != 0) {
        LONG size = ImmGetCompositionStringW(context, GCS_RESULTSTR, 0, 0);
        if (size > 0) {
          wchar_t *result = (wchar_t *)malloc((size_t)size + sizeof(wchar_t));
          if (result != 0) {
            ImmGetCompositionStringW(context, GCS_RESULTSTR, result,
              (DWORD)size);
            int count = (int)(size / (LONG)sizeof(wchar_t));
            result[count] = 0;
            for (int i = 0; i < count; i++) {
              PostMessageW(hwnd, WM_CHAR, (WPARAM)result[i], 0);
            }
            free(result);
          }
        }
        free(handle->ime_composition);
        handle->ime_composition = 0;
        handle->ime_length = 0;
      }
      ImmReleaseContext(hwnd, context);
      return 0;
    }
    case WM_IME_ENDCOMPOSITION:
      if (handle != 0) {
        free(handle->ime_composition);
        handle->ime_composition = 0;
        handle->ime_length = 0;
      }
      return 0;
    case WM_GETOBJECT:
      if ((LONG)lparam == UiaRootObjectId && handle != 0) {
        SGPProvider *provider = sgp_provider_for(handle);
        if (provider != 0) {
          return (LRESULT)UiaReturnRawElementProvider(hwnd, wparam, lparam,
            &provider->simple);
        }
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (handle != 0 && handle->is_top && g_pending_event == 0) {
        g_pending_event = 3;
        g_last_window = sgp_value(handle);
      }
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

static int sgp_register_class(void) {
  if (g_class_registered) return 1;
  g_instance = GetModuleHandleW(0);
  WNDCLASSEXW klass;
  memset(&klass, 0, sizeof(klass));
  klass.cbSize = sizeof(klass);
  klass.lpfnWndProc = sgp_window_proc;
  klass.hInstance = g_instance;
  klass.hCursor = LoadCursorW(0, (LPCWSTR)IDC_ARROW);
  klass.lpszClassName = SGP_CLASS;
  if (!RegisterClassExW(&klass)) return 0;
  g_class_registered = 1;
  return 1;
}

int64_t sgp_open(void) {
  if (!sgp_register_class()) return 0;
  return 1;
}

int64_t sgp_close(int64_t platform) {
  (void)platform;
  return 0;
}

int64_t sgp_flush(int64_t platform) {
  (void)platform;
  return 0;
}

int64_t sgp_dpi(int64_t platform) {
  (void)platform;
  HDC dc = GetDC(0);
  if (dc == 0) return 96;
  int dpi = GetDeviceCaps(dc, LOGPIXELSX);
  ReleaseDC(0, dc);
  return dpi > 0 ? dpi : 96;
}

int64_t sgp_window_create(int64_t platform, int64_t parent, int64_t x,
                          int64_t y, int64_t width, int64_t height) {
  (void)platform;
  if (!sgp_register_class()) return 0;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  SGPWindow *handle = (SGPWindow *)calloc(1, sizeof(SGPWindow));
  if (handle == 0) return 0;
  handle->background = RGB(255, 255, 255);
  SGPWindow *owner = sgp_handle(parent);
  HWND hwnd = 0;
  if (parent == 0) {
    RECT rc = { 0, 0, (LONG)width, (LONG)height };
    DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    hwnd = CreateWindowExW(0, SGP_CLASS, L"", style, CW_USEDEFAULT,
                           CW_USEDEFAULT, rc.right - rc.left,
                           rc.bottom - rc.top, 0, 0, g_instance, 0);
    if (hwnd != 0) {
      handle->is_top = 1;
      handle->last_w = (int)width;
      handle->last_h = (int)height;
    }
  } else {
    if (owner == 0 || owner->hwnd == 0) {
      free(handle);
      return 0;
    }
    hwnd = CreateWindowExW(0, SGP_CLASS, L"", WS_CHILD | WS_VISIBLE,
                           (int)x, (int)y, (int)width, (int)height,
                           owner->hwnd, 0, g_instance, 0);
    if (hwnd != 0) handle->parent = owner;
  }
  if (hwnd == 0) {
    free(handle);
    return 0;
  }
  handle->hwnd = hwnd;
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)handle);
  return sgp_value(handle);
}

int64_t sgp_window_destroy(int64_t platform, int64_t window) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0) return 0;
  if (handle->hwnd != 0 && IsWindow(handle->hwnd)) {
    SetWindowLongPtrW(handle->hwnd, GWLP_USERDATA, 0);
    DestroyWindow(handle->hwnd);
  }
  sgp_clear_lines(handle);
  free(handle->lines);
  free(handle->rects);
  free(handle);
  if (g_last_window == window) g_last_window = 0;
  return 0;
}

int64_t sgp_window_show(int64_t platform, int64_t window, int64_t visible) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0) return -1;
  ShowWindow(handle->hwnd, visible ? SW_SHOW : SW_HIDE);
  if (visible) UpdateWindow(handle->hwnd);
  return 0;
}

// Client extent of a raw Win32 window handle, packed as width | height << 16.
// The legacy shim owns the main window during the layout migration, so its
// HWND is measured here without adding anything to the frozen shim.
int64_t sgp_window_client_extent(int64_t window_handle) {
  HWND handle = (HWND)(intptr_t)window_handle;
  RECT client;
  if (!handle || !IsWindow(handle) || !GetClientRect(handle, &client)) return -1;
  int64_t width = client.right - client.left;
  int64_t height = client.bottom - client.top;
  if (width < 0) width = 0;
  if (height < 0) height = 0;
  return width | (height << 16);
}

int64_t sgp_window_move(int64_t platform, int64_t window, int64_t x, int64_t y,
                        int64_t width, int64_t height) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0) return -1;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  if (handle->is_top) {
    handle->last_w = (int)width;
    handle->last_h = (int)height;
  }
  MoveWindow(handle->hwnd, (int)x, (int)y, (int)width, (int)height, TRUE);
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
  if (handle == 0 || handle->hwnd == 0) return -1;
  int x = (int)sgp_unpack_i32(packed + 0);
  int y = (int)sgp_unpack_i32(packed + 4);
  int width = (int)sgp_unpack_i32(packed + 8);
  int height = (int)sgp_unpack_i32(packed + 12);
  int64_t rgb = sgp_unpack_i32(packed + 16) & 0xFFFFFF;
  if (width < 1 || height < 1 || width > 32768 || height > 32768) return -1;
  if (handle->rect_count == handle->rect_capacity) {
    int capacity = handle->rect_capacity == 0 ? 16 : handle->rect_capacity * 2;
    SGPRect *grown = (SGPRect *)realloc(handle->rects,
      (size_t)capacity * sizeof(SGPRect));
    if (grown == 0) return -1;
    handle->rects = grown;
    handle->rect_capacity = capacity;
  }
  SGPRect *rect = &handle->rects[handle->rect_count++];
  rect->x = x;
  rect->y = y;
  rect->width = width;
  rect->height = height;
  rect->color = RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
  InvalidateRect(handle->hwnd, 0, TRUE);
  UpdateWindow(handle->hwnd);
  return 0;
}

int64_t sgp_window_fill(int64_t platform, int64_t window, int64_t rgb) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0) return -1;
  handle->background = RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
  sgp_clear_lines(handle);
  InvalidateRect(handle->hwnd, 0, TRUE);
  UpdateWindow(handle->hwnd);
  return 0;
}

static int64_t sgp_window_add_text(SGPWindow *handle, int64_t x, int64_t y,
    COLORREF color, const uint8_t *text, int64_t length) {
  if (handle == 0 || handle->hwnd == 0 || text == 0 || length <= 0) return 0;
  wchar_t *wide = sgp_wide_from_utf8(text, (int)length);
  if (wide == 0) return -1;
  if (handle->line_count == handle->line_capacity) {
    int capacity = handle->line_capacity == 0 ? 8 : handle->line_capacity * 2;
    SGPLine *grown = (SGPLine *)realloc(handle->lines,
                                        (size_t)capacity * sizeof(SGPLine));
    if (grown == 0) {
      free(wide);
      return -1;
    }
    handle->lines = grown;
    handle->line_capacity = capacity;
  }
  handle->lines[handle->line_count].text = wide;
  handle->lines[handle->line_count].x = (int)x;
  handle->lines[handle->line_count].y = (int)y;
  handle->lines[handle->line_count].color = color;
  handle->line_count++;
  InvalidateRect(handle->hwnd, 0, TRUE);
  UpdateWindow(handle->hwnd);
  return 0;
}

int64_t sgp_window_text(int64_t platform, int64_t window, int64_t x, int64_t y,
                        const uint8_t *text, int64_t length) {
  (void)platform;
  return sgp_window_add_text(sgp_handle(window), x, y, RGB(0, 0, 0), text,
    length);
}

int64_t sgp_window_text_rgb(int64_t platform, int64_t window,
    const uint8_t *packed, int64_t length) {
  (void)platform;
  if (packed == 0 || length < 12) return -1;
  int64_t x = sgp_unpack_i32(packed + 0);
  int64_t y = sgp_unpack_i32(packed + 4);
  int64_t rgb = sgp_unpack_i32(packed + 8) & 0xFFFFFF;
  if (length == 12) return 0;
  return sgp_window_add_text(sgp_handle(window), x, y,
    RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255),
    packed + 12, length - 12);
}

int64_t sgp_window_title(int64_t platform, int64_t window,
                         const uint8_t *title, int64_t length) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0 || title == 0 || length < 0) return -1;
  wchar_t *wide = sgp_wide_from_utf8(title, (int)length);
  if (wide == 0) return -1;
  SetWindowTextW(handle->hwnd, wide);
  free(wide);
  return 0;
}

int64_t sgp_window_focus(int64_t platform, int64_t window) {
  (void)platform;
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0) return -1;
  SetFocus(handle->hwnd);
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
  if (handle == 0 || handle->hwnd == 0) return -1;
  HDC dc = GetDC(handle->hwnd);
  if (dc == 0) return -1;
  COLORREF color = GetPixel(dc, (int)x, (int)y);
  ReleaseDC(handle->hwnd, dc);
  if (color == CLR_INVALID) return -1;
  return ((int64_t)GetRValue(color) << 16) |
         ((int64_t)GetGValue(color) << 8) | (int64_t)GetBValue(color);
}

int64_t sgp_clipboard_set(int64_t platform, const uint8_t *text,
                          int64_t length) {
  (void)platform;
  if (length < 0 || length > 65536 || (length > 0 && text == 0)) return -1;
  wchar_t *wide = sgp_wide_from_utf8(text, (int)length);
  if (wide == 0) return -1;
  SIZE_T bytes = ((SIZE_T)wcslen(wide) + 1) * sizeof(wchar_t);
  if (!OpenClipboard(0)) {
    free(wide);
    return -1;
  }
  EmptyClipboard();
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (memory == 0) {
    CloseClipboard();
    free(wide);
    return -1;
  }
  void *target = GlobalLock(memory);
  if (target == 0) {
    GlobalFree(memory);
    CloseClipboard();
    free(wide);
    return -1;
  }
  memcpy(target, wide, bytes);
  GlobalUnlock(memory);
  SetClipboardData(CF_UNICODETEXT, memory);
  CloseClipboard();
  free(wide);
  return 0;
}

int64_t sgp_clipboard_get(int64_t platform, uint8_t *out, int64_t capacity) {
  (void)platform;
  if (out == 0 || capacity <= 0) return -1;
  if (!OpenClipboard(0)) return -1;
  HANDLE data = GetClipboardData(CF_UNICODETEXT);
  if (data == 0) {
    CloseClipboard();
    return 0;
  }
  const wchar_t *wide = (const wchar_t *)GlobalLock(data);
  if (wide == 0) {
    CloseClipboard();
    return -1;
  }
  int count = WideCharToMultiByte(CP_UTF8, 0, wide, -1, 0, 0, 0, 0);
  if (count <= 0) {
    GlobalUnlock(data);
    CloseClipboard();
    return -1;
  }
  count -= 1;
  if (count > (int)capacity) {
    GlobalUnlock(data);
    CloseClipboard();
    return -2;
  }
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, (char *)out, count, 0, 0);
  GlobalUnlock(data);
  CloseClipboard();
  return count;
}

int64_t sgp_next_event(int64_t platform) {
  (void)platform;
  for (;;) {
    if (g_pending_event != 0) {
      int event = g_pending_event;
      g_pending_event = 0;
      return event;
    }
    MSG message;
    BOOL result = GetMessageW(&message, 0, 0, 0);
    if (result <= 0) return -1;
    TranslateMessage(&message);
    DispatchMessageW(&message);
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

int64_t sgp_text_shaping_available(void) {
  return (sgp_text_directwrite_ready() || sgp_text_uniscribe_available()) ? 1 : 0;
}

int64_t sgp_text_directwrite_available(void) {
  return sgp_text_directwrite_ready() ? 1 : 0;
}

int64_t sgp_text_width(int64_t platform, const uint8_t *text,
                       int64_t length) {
  (void)platform;
  if (text == 0 || length < 0) return -1;
  wchar_t *wide = sgp_wide_from_utf8(text, (int)length);
  if (wide == 0) return -1;
  HDC dc = GetDC(0);
  if (dc == 0) {
    free(wide);
    return -1;
  }
  HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
  HGDIOBJ previous = SelectObject(dc, font);
  int width = -1;
  int height = 0;
  if (sgp_text_measure(dc, wide, (int)wcslen(wide), &width,
        &height) != 0) {
    width = -1;
  }
  SelectObject(dc, previous);
  ReleaseDC(0, dc);
  free(wide);
  return (int64_t)width;
}

int64_t sgp_path_lstat_kind(const uint8_t *path_utf8) {
  if (path_utf8 == 0 || path_utf8[0] == 0) return -2;
  int length = 0;
  while (length < 32768 && path_utf8[length] != 0) length++;
  if (length <= 0 || length >= 32768) return -2;
  wchar_t *wide = sgp_wide_from_utf8(path_utf8, length);
  if (wide == 0) return -2;
  DWORD attrs = GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    DWORD error = GetLastError();
    free(wide);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
        error == ERROR_INVALID_NAME) return -1;
    return -2;
  }
  free(wide);
  if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return 2;
  if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) return 1;
  return 0;
}

int64_t sgp_path_delete_allowed(const uint8_t *path_utf8) {
  if (path_utf8 == 0 || path_utf8[0] == 0) return -1;
  int length = 0;
  while (length < 32768 && path_utf8[length] != 0) length++;
  if (length <= 0 || length >= 32768) return -1;
  wchar_t *wide = sgp_wide_from_utf8(path_utf8, length);
  if (wide == 0) return -1;
  DWORD attrs = GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    DWORD error = GetLastError();
    free(wide);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
        error == ERROR_INVALID_NAME) return 1;
    return 0;
  }
  if ((attrs & FILE_ATTRIBUTE_READONLY) != 0) {
    free(wide);
    return 0;
  }
  HANDLE handle = CreateFileW(wide, DELETE,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING,
    FILE_FLAG_BACKUP_SEMANTICS, 0);
  if (handle == INVALID_HANDLE_VALUE) {
    DWORD error = GetLastError();
    free(wide);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
      return 1;
    return 0;
  }
  CloseHandle(handle);
  free(wide);
  return 1;
}

// --- UIA Text pattern -------------------------------------------------------
// A minimal, whole-document ITextProvider over the widget's rendered lines.
// Offsets are UTF-16 code units, as UIA requires.

static wchar_t *sgp_document_text(HWND hwnd, int *length) {
  SGPWindow *handle = sgp_window_from_hwnd(hwnd);
  if (length != 0) *length = 0;
  if (handle == 0) return 0;
  int total = 0;
  for (int i = 0; i < handle->line_count; i++) {
    if (handle->lines[i].text) total += (int)wcslen(handle->lines[i].text);
    if (i + 1 < handle->line_count) total += 2;
  }
  wchar_t *out = (wchar_t *)malloc(((size_t)total + 1) * sizeof(wchar_t));
  if (out == 0) return 0;
  int at = 0;
  for (int i = 0; i < handle->line_count; i++) {
    if (handle->lines[i].text) {
      int n = (int)wcslen(handle->lines[i].text);
      memcpy(out + at, handle->lines[i].text,
        (size_t)n * sizeof(wchar_t));
      at += n;
    }
    if (i + 1 < handle->line_count) {
      out[at++] = L'\r';
      out[at++] = L'\n';
    }
  }
  out[at] = 0;
  if (length != 0) *length = at;
  return out;
}

static SGPTextRange *sgp_range_new(SGPProvider *owner, int start, int end) {
  SGPTextRange *range = (SGPTextRange *)calloc(1, sizeof(SGPTextRange));
  if (range == 0) return 0;
  range->iface.lpVtbl = 0;
  range->refs = 1;
  range->owner = owner;
  range->start = start;
  range->end = end;
  return range;
}

static SGPTextRange *sgp_range_from_iface(ITextRangeProvider *self) {
  return (SGPTextRange *)((char *)self - offsetof(SGPTextRange, iface));
}

static HRESULT STDMETHODCALLTYPE sgp_range_query_interface(
    ITextRangeProvider *self, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  if (IsEqualGUID(riid, &SGP_GUID_AgileObject)) {
    *out = self;
    self->lpVtbl->AddRef(self);
    return S_OK;
  }
  if (IsEqualGUID(riid, &SGP_GUID_IMarshal)) {
    SGPTextRange *range = sgp_range_from_iface(self);
    sgp_provide_marshal((IUnknown *)self, &range->marshal, out);
    return *out != NULL ? S_OK : E_NOINTERFACE;
  }
  if (IsEqualGUID(riid, &SGP_GUID_IUnknown) ||
      IsEqualGUID(riid, &SGP_GUID_TextRangeProvider)) {
    *out = self;
    self->lpVtbl->AddRef(self);
    return S_OK;
  }
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE sgp_range_add_ref(ITextRangeProvider *self) {
  SGPTextRange *range = sgp_range_from_iface(self);
  return (ULONG)InterlockedIncrement(&range->refs);
}

static ULONG STDMETHODCALLTYPE sgp_range_release(ITextRangeProvider *self) {
  SGPTextRange *range = sgp_range_from_iface(self);
  LONG refs = (LONG)InterlockedDecrement(&range->refs);
  if (refs == 0) free(range);
  return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE sgp_range_clone(ITextRangeProvider *self,
    ITextRangeProvider **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPTextRange *range = sgp_range_from_iface(self);
  SGPTextRange *copy = sgp_range_new(range->owner, range->start, range->end);
  if (copy == 0) return E_OUTOFMEMORY;
  copy->iface.lpVtbl = self->lpVtbl;
  *out = &copy->iface;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_compare(ITextRangeProvider *self,
    ITextRangeProvider *other, BOOL *same) {
  if (!same || !other) return E_POINTER;
  SGPTextRange *a = sgp_range_from_iface(self);
  SGPTextRange *b = sgp_range_from_iface(other);
  *same = a->start == b->start && a->end == b->end;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_compare_endpoints(
    ITextRangeProvider *self, enum TextPatternRangeEndpoint endpoint,
    ITextRangeProvider *target, enum TextPatternRangeEndpoint target_endpoint,
    int *result) {
  if (!result || !target) return E_POINTER;
  SGPTextRange *a = sgp_range_from_iface(self);
  SGPTextRange *b = sgp_range_from_iface(target);
  int first = endpoint == TextPatternRangeEndpoint_Start ? a->start : a->end;
  int second = target_endpoint == TextPatternRangeEndpoint_Start ?
    b->start : b->end;
  // The contract only defines the sign; the proxy does arithmetic on the
  // magnitude, so normalize to -1/0/1.
  int difference = first - second;
  if (difference > 0) difference = 1;
  if (difference < 0) difference = -1;
  *result = difference;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_expand(ITextRangeProvider *self,
    enum TextUnit unit) {
  SGPTextRange *range = sgp_range_from_iface(self);
  if (range->owner == 0) return E_FAIL;
  int length = 0;
  wchar_t *document = sgp_document_text(range->owner->hwnd, &length);
  if (document == 0) return E_OUTOFMEMORY;
  if (unit == TextUnit_Document) {
    range->start = 0;
    range->end = length;
  } else if (unit == TextUnit_Line) {
    int start = range->start;
    while (start > 0 && document[start - 1] != L'\n') start--;
    int end = range->end;
    while (end < length && document[end] != L'\n') end++;
    range->start = start;
    range->end = end;
  } else if (unit == TextUnit_Character) {
    if (range->end > range->start) range->end = range->start + 1;
  }
  free(document);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_find_attribute(
    ITextRangeProvider *self, TEXTATTRIBUTEID attribute, VARIANT value,
    BOOL backward, ITextRangeProvider **out) {
  (void)self;
  (void)attribute;
  (void)value;
  (void)backward;
  if (out) *out = NULL;
  return UIA_E_NOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE sgp_range_find_text(ITextRangeProvider *self,
    BSTR text, BOOL backward, BOOL ignore_case, ITextRangeProvider **out) {
  (void)self;
  (void)text;
  (void)backward;
  (void)ignore_case;
  if (out) *out = NULL;
  return UIA_E_NOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE sgp_range_get_attribute(
    ITextRangeProvider *self, TEXTATTRIBUTEID attribute, VARIANT *out) {
  (void)self;
  (void)attribute;
  if (!out) return E_POINTER;
  VariantInit(out);
  return UIA_E_NOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE sgp_range_get_rectangles(
    ITextRangeProvider *self, SAFEARRAY **out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = SafeArrayCreateVector(VT_R8, 0, 0);
  return *out != 0 ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE sgp_range_get_element(
    ITextRangeProvider *self, IRawElementProviderSimple **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPTextRange *range = sgp_range_from_iface(self);
  if (range->owner == 0) return E_FAIL;
  return sgp_provider_query_interface(&range->owner->simple,
    &SGP_GUID_ProviderSimple, (void **)out);
}

static HRESULT STDMETHODCALLTYPE sgp_range_get_text(ITextRangeProvider *self,
    int max_length, BSTR *out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPTextRange *range = sgp_range_from_iface(self);
  if (range->owner == 0) return E_FAIL;
  int length = 0;
  wchar_t *document = sgp_document_text(range->owner->hwnd, &length);
  if (document == 0) return E_OUTOFMEMORY;
  int start = range->start;
  int end = range->end;
  if (start < 0) start = 0;
  if (end > length) end = length;
  if (end < start) end = start;
  if (max_length >= 0 && end - start > max_length) end = start + max_length;
  *out = SysAllocStringLen(document + start, (UINT)(end - start));
  free(document);
  return *out != 0 ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE sgp_range_move(ITextRangeProvider *self,
    enum TextUnit unit, int count, int *moved) {
  SGPTextRange *range = sgp_range_from_iface(self);
  if (range->owner == 0) return E_FAIL;
  int length = 0;
  wchar_t *document = sgp_document_text(range->owner->hwnd, &length);
  if (document == 0) return E_OUTOFMEMORY;
  int start = range->start;
  int end = range->end;
  if (unit == TextUnit_Document) {
    start = count >= 0 ? length : 0;
    end = start;
  } else if (unit == TextUnit_Line) {
    int line_start = start;
    while (line_start > 0 && document[line_start - 1] != L'\n') line_start--;
    int target = line_start;
    int steps = count;
    if (steps > 0) {
      while (steps > 0 && target < length) {
        if (document[target] == L'\n') steps--;
        target++;
      }
    } else {
      while (steps < 0 && target > 0) {
        target--;
        if (target > 0 && document[target - 1] == L'\n') steps++;
      }
    }
    start = target;
    end = target;
  } else {
    int moved = count;
    if (moved > (length - end)) moved = length - end;
    if (moved < -start) moved = -start;
    start += moved;
    end += moved;
  }
  free(document);
  range->start = start;
  range->end = end;
  if (moved) *moved = end - start;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_move_endpoint_by_range(
    ITextRangeProvider *self, enum TextPatternRangeEndpoint endpoint,
    ITextRangeProvider *target, enum TextPatternRangeEndpoint target_endpoint) {
  (void)endpoint;
  (void)target;
  (void)target_endpoint;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_move_endpoint_by_unit(
    ITextRangeProvider *self, enum TextPatternRangeEndpoint endpoint,
    enum TextUnit unit, int count, int *moved) {
  (void)self;
  (void)endpoint;
  (void)unit;
  (void)count;
  if (moved) *moved = 0;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_remove_from_selection(
    ITextRangeProvider *self) {
  (void)self;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_scroll_into_view(
    ITextRangeProvider *self, BOOL align_to_top) {
  (void)self;
  (void)align_to_top;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_range_select(ITextRangeProvider *self) {
  SGPTextRange *range = sgp_range_from_iface(self);
  if (range->owner == 0) return E_FAIL;
  if (range->owner->selection == self) return S_OK;
  if (range->owner->selection != 0) {
    range->owner->selection->lpVtbl->Release(range->owner->selection);
  }
  range->owner->selection = self;
  self->lpVtbl->AddRef(self);
  return S_OK;
}

static SGPProvider *sgp_provider_from_value(IValueProvider *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, value));
}

static HRESULT STDMETHODCALLTYPE sgp_value_query_interface(
    IValueProvider *self, REFIID riid, void **out) {
  SGPProvider *provider = sgp_provider_from_value(self);
  return sgp_provider_query_interface(&provider->simple, riid, out);
}

static ULONG STDMETHODCALLTYPE sgp_value_add_ref(IValueProvider *self) {
  SGPProvider *provider = sgp_provider_from_value(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_value_release(IValueProvider *self) {
  SGPProvider *provider = sgp_provider_from_value(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_value_set(
    IValueProvider *self, LPCWSTR value) {
  SGPProvider *provider = sgp_provider_from_value(self);
  SGPWindow *handle = sgp_window_from_hwnd(provider->hwnd);
  if (handle == 0 || value == 0) return E_INVALIDARG;
  if (handle->accessible != 0 &&
      strstr(handle->accessible->role, "text") == 0 &&
      strcmp(handle->accessible->role, "password") != 0) return UIA_E_ELEMENTNOTENABLED;
  // Replace the rendered text with the new value.
  sgp_clear_lines(handle);
  int length = (int)wcslen(value);
  wchar_t *copy = (wchar_t *)malloc(((size_t)length + 1) * sizeof(wchar_t));
  if (copy == 0) return E_OUTOFMEMORY;
  memcpy(copy, value, ((size_t)length + 1) * sizeof(wchar_t));
  if (handle->line_capacity < 1) {
    handle->lines = (SGPLine *)calloc(1, sizeof(SGPLine));
    handle->line_capacity = handle->lines != 0 ? 1 : 0;
  }
  if (handle->line_capacity < 1) { free(copy); return E_OUTOFMEMORY; }
  handle->lines[0].text = copy;
  handle->lines[0].x = 4;
  handle->lines[0].y = 4;
  handle->lines[0].color = RGB(0, 0, 0);
  handle->line_count = 1;
  InvalidateRect(handle->hwnd, 0, TRUE);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_value_get(IValueProvider *self,
    BSTR *out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_provider_from_value(self);
  int length = 0;
  wchar_t *document = sgp_document_text(provider->hwnd, &length);
  if (document == 0) return E_OUTOFMEMORY;
  *out = SysAllocStringLen(document, (UINT)length);
  free(document);
  return *out != 0 ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE sgp_value_get_readonly(
    IValueProvider *self, BOOL *out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = FALSE;
  return S_OK;
}

static IValueProviderVtbl g_sgp_value_vtbl = {
  .QueryInterface = sgp_value_query_interface,
  .AddRef = sgp_value_add_ref,
  .Release = sgp_value_release,
  .SetValue = sgp_value_set,
  .get_Value = sgp_value_get,
  .get_IsReadOnly = sgp_value_get_readonly
};

static ITextRangeProviderVtbl g_sgp_range_vtbl = {
  .QueryInterface = sgp_range_query_interface,
  .AddRef = sgp_range_add_ref,
  .Release = sgp_range_release,
  .Clone = sgp_range_clone,
  .Compare = sgp_range_compare,
  .CompareEndpoints = sgp_range_compare_endpoints,
  .ExpandToEnclosingUnit = sgp_range_expand,
  .FindAttribute = sgp_range_find_attribute,
  .FindText = sgp_range_find_text,
  .GetAttributeValue = sgp_range_get_attribute,
  .GetBoundingRectangles = sgp_range_get_rectangles,
  .GetEnclosingElement = sgp_range_get_element,
  .GetText = sgp_range_get_text,
  .Move = sgp_range_move,
  .MoveEndpointByUnit = sgp_range_move_endpoint_by_unit,
  .MoveEndpointByRange = sgp_range_move_endpoint_by_range,
  .RemoveFromSelection = sgp_range_remove_from_selection,
  .ScrollIntoView = sgp_range_scroll_into_view,
  .Select = sgp_range_select
};

static SGPProvider *sgp_provider_from_text(ITextProvider *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, text));
}

static HRESULT STDMETHODCALLTYPE sgp_text_query_interface(
    ITextProvider *self, REFIID riid, void **out) {
  SGPProvider *provider = sgp_provider_from_text(self);
  return sgp_provider_query_interface(&provider->simple, riid, out);
}

static ULONG STDMETHODCALLTYPE sgp_text_add_ref(ITextProvider *self) {
  SGPProvider *provider = sgp_provider_from_text(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_text_release(ITextProvider *self) {
  SGPProvider *provider = sgp_provider_from_text(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_text_get_selection(ITextProvider *self,
    SAFEARRAY **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_provider_from_text(self);
  int count = provider->selection != 0 ? 1 : 0;
  SAFEARRAYBOUND bounds;
  bounds.lLbound = 0;
  bounds.cElements = (ULONG)count;
  SAFEARRAY *array = SafeArrayCreate(VT_UNKNOWN, 1, &bounds);
  if (array == 0) return E_OUTOFMEMORY;
  if (count == 1) {
    IUnknown **data = 0;
    if (SUCCEEDED(SafeArrayAccessData(array, (void **)&data))) {
      data[0] = (IUnknown *)provider->selection;
      data[0]->lpVtbl->AddRef(data[0]);
      SafeArrayUnaccessData(array);
    }
  }
  *out = array;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_text_get_visible_ranges(ITextProvider *self,
    SAFEARRAY **out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);
  return *out != 0 ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE sgp_text_range_from_child(ITextProvider *self,
    IRawElementProviderSimple *child, ITextRangeProvider **out) {
  (void)child;
  if (out) *out = NULL;
  return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE sgp_text_range_from_point(ITextProvider *self,
    struct UiaPoint point, ITextRangeProvider **out) {
  (void)point;
  if (!out) return E_POINTER;
  *out = NULL;
  return sgp_text_get_document_range(self, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text_get_document_range(
    ITextProvider *self, ITextRangeProvider **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_provider_from_text(self);
  int length = 0;
  wchar_t *document = sgp_document_text(provider->hwnd, &length);
  if (document == 0) return E_OUTOFMEMORY;
  free(document);
  SGPTextRange *range = sgp_range_new(provider, 0, length);
  if (range == 0) return E_OUTOFMEMORY;
  range->iface.lpVtbl = &g_sgp_range_vtbl;
  *out = &range->iface;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_text_get_supported_selection(
    ITextProvider *self, enum SupportedTextSelection *out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = SupportedTextSelection_None;
  return S_OK;
}

static SGPProvider *sgp_provider_from_text2(ITextProvider2 *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, text2));
}

static HRESULT STDMETHODCALLTYPE sgp_text2_query_interface(
    ITextProvider2 *self, REFIID riid, void **out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_provider_query_interface(&provider->simple, riid, out);
}

static ULONG STDMETHODCALLTYPE sgp_text2_add_ref(ITextProvider2 *self) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_text2_release(ITextProvider2 *self) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_get_selection(
    ITextProvider2 *self, SAFEARRAY **out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_get_selection(&provider->text, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_get_visible_ranges(
    ITextProvider2 *self, SAFEARRAY **out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_get_visible_ranges(&provider->text, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_range_from_child(
    ITextProvider2 *self, IRawElementProviderSimple *child,
    ITextRangeProvider **out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_range_from_child(&provider->text, child, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_range_from_point(
    ITextProvider2 *self, struct UiaPoint point, ITextRangeProvider **out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_range_from_point(&provider->text, point, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_get_document_range(
    ITextProvider2 *self, ITextRangeProvider **out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_get_document_range(&provider->text, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_get_supported_selection(
    ITextProvider2 *self, enum SupportedTextSelection *out) {
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_get_supported_selection(&provider->text, out);
}

static HRESULT STDMETHODCALLTYPE sgp_text2_get_caret_range(
    ITextProvider2 *self, BOOL *is_active, ITextRangeProvider **out) {
  if (!is_active || !out) return E_POINTER;
  *out = NULL;
  *is_active = TRUE;
  SGPProvider *provider = sgp_provider_from_text2(self);
  SGPWindow *handle = sgp_window_from_hwnd(provider->hwnd);
  if (handle == 0) return E_FAIL;
  int length = 0;
  wchar_t *document = sgp_document_text(handle->hwnd, &length);
  if (document == 0) return E_OUTOFMEMORY;
  free(document);
  SGPTextRange *range = sgp_range_new(provider, length, length);
  if (range == 0) return E_OUTOFMEMORY;
  range->iface.lpVtbl = &g_sgp_range_vtbl;
  *out = &range->iface;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_text2_range_from_annotation(
    ITextProvider2 *self, IRawElementProviderSimple *annotation,
    ITextRangeProvider **out) {
  (void)annotation;
  SGPProvider *provider = sgp_provider_from_text2(self);
  return sgp_text_get_document_range(&provider->text, out);
}

static ITextProvider2Vtbl g_sgp_text2_vtbl = {
  .QueryInterface = sgp_text2_query_interface,
  .AddRef = sgp_text2_add_ref,
  .Release = sgp_text2_release,
  .GetSelection = sgp_text2_get_selection,
  .GetVisibleRanges = sgp_text2_get_visible_ranges,
  .RangeFromChild = sgp_text2_range_from_child,
  .RangeFromPoint = sgp_text2_range_from_point,
  .get_DocumentRange = sgp_text2_get_document_range,
  .get_SupportedTextSelection = sgp_text2_get_supported_selection,
  .GetCaretRange = sgp_text2_get_caret_range,
  .RangeFromAnnotation = sgp_text2_range_from_annotation
};

static ITextProviderVtbl g_sgp_text_vtbl = {
  .QueryInterface = sgp_text_query_interface,
  .AddRef = sgp_text_add_ref,
  .Release = sgp_text_release,
  .GetSelection = sgp_text_get_selection,
  .GetVisibleRanges = sgp_text_get_visible_ranges,
  .RangeFromChild = sgp_text_range_from_child,
  .RangeFromPoint = sgp_text_range_from_point,
  .get_DocumentRange = sgp_text_get_document_range,
  .get_SupportedTextSelection = sgp_text_get_supported_selection
};

// --- UIA fragments ----------------------------------------------------------
// Providers form the HWND tree: the top-level window is the fragment root and
// child widgets navigate to their parent/siblings.

static SGPProvider *sgp_fragment_from_iface(
    IRawElementProviderFragment *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, fragment));
}

static SGPProvider *sgp_fragment_root_from_iface(
    IRawElementProviderFragmentRoot *self) {
  return (SGPProvider *)((char *)self - offsetof(SGPProvider, fragment_root));
}

static HWND sgp_first_seed_child(HWND parent) {
  HWND child = GetWindow(parent, GW_CHILD);
  while (child != 0 && sgp_window_from_hwnd(child) == 0) {
    child = GetWindow(child, GW_HWNDNEXT);
  }
  return child;
}

static HWND sgp_next_seed_sibling(HWND window, int forward) {
  HWND next = GetWindow(window, forward ? GW_HWNDNEXT : GW_HWNDPREV);
  while (next != 0 && sgp_window_from_hwnd(next) == 0) {
    next = GetWindow(next, forward ? GW_HWNDNEXT : GW_HWNDPREV);
  }
  return next;
}

static SGPProvider *sgp_provider_for_hwnd(HWND hwnd) {
  if (hwnd == 0) return 0;
  SGPWindow *handle = sgp_window_from_hwnd(hwnd);
  if (handle == 0) return 0;
  return sgp_provider_for(handle);
}

static HRESULT STDMETHODCALLTYPE sgp_fragment_query_interface(
    IRawElementProviderFragment *self, REFIID riid, void **out) {
  SGPProvider *provider = sgp_fragment_from_iface(self);
  return sgp_provider_query_interface(&provider->simple, riid, out);
}

static ULONG STDMETHODCALLTYPE sgp_fragment_add_ref(
    IRawElementProviderFragment *self) {
  SGPProvider *provider = sgp_fragment_from_iface(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_fragment_release(
    IRawElementProviderFragment *self) {
  SGPProvider *provider = sgp_fragment_from_iface(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_fragment_navigate(
    IRawElementProviderFragment *self, enum NavigateDirection direction,
    IRawElementProviderFragment **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_fragment_from_iface(self);
  SGPWindow *handle = sgp_window_from_hwnd(provider->hwnd);
  if (handle == 0) return S_OK;
  HWND target = 0;
  if (direction == NavigateDirection_Parent) {
    target = GetParent(handle->hwnd);
  } else if (direction == NavigateDirection_FirstChild) {
    target = sgp_first_seed_child(handle->hwnd);
  } else if (direction == NavigateDirection_LastChild) {
    HWND child = sgp_first_seed_child(handle->hwnd);
    while (child != 0) {
      target = child;
      child = sgp_next_seed_sibling(child, 1);
    }
  } else if (direction == NavigateDirection_NextSibling) {
    target = sgp_next_seed_sibling(handle->hwnd, 1);
  } else if (direction == NavigateDirection_PreviousSibling) {
    target = sgp_next_seed_sibling(handle->hwnd, 0);
  }
  SGPProvider *other = sgp_provider_for_hwnd(target);
  if (other != 0) {
    *out = &other->fragment;
    other->refs++;
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_fragment_get_runtime_id(
    IRawElementProviderFragment *self, SAFEARRAY **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_fragment_from_iface(self);
  SAFEARRAY *array = SafeArrayCreateVector(VT_I4, 0, 2);
  if (array == 0) return E_OUTOFMEMORY;
  LONG index = 0;
  int value = UiaAppendRuntimeId;
  SafeArrayPutElement(array, &index, &value);
  index = 1;
  value = (int)(intptr_t)provider->hwnd;
  SafeArrayPutElement(array, &index, &value);
  *out = array;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_fragment_get_bounding_rectangle(
    IRawElementProviderFragment *self, struct UiaRect *out) {
  if (!out) return E_POINTER;
  SGPProvider *provider = sgp_fragment_from_iface(self);
  RECT bounds;
  if (!GetWindowRect(provider->hwnd, &bounds)) return E_FAIL;
  out->left = (double)bounds.left;
  out->top = (double)bounds.top;
  out->width = (double)(bounds.right - bounds.left);
  out->height = (double)(bounds.bottom - bounds.top);
  return S_OK;
}

// The mingw header types this as SAFEARRAY ** (the SDK uses
// IRawElementProviderFragmentRoot **); returning NULL is ABI-identical and
// means "no embedded fragment roots".
static HRESULT STDMETHODCALLTYPE sgp_fragment_get_embedded_root(
    IRawElementProviderFragment *self, SAFEARRAY **out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = NULL;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_fragment_set_focus(
    IRawElementProviderFragment *self) {
  SGPProvider *provider = sgp_fragment_from_iface(self);
  SetFocus(provider->hwnd);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_fragment_get_root(
    IRawElementProviderFragment *self, IRawElementProviderFragmentRoot **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  SGPProvider *provider = sgp_fragment_from_iface(self);
  HWND top = provider->hwnd;
  HWND parent = GetParent(top);
  while (parent != 0) {
    top = parent;
    parent = GetParent(top);
  }
  SGPProvider *root = sgp_provider_for_hwnd(top);
  if (root != 0) {
    *out = &root->fragment_root;
    root->refs++;
  }
  return S_OK;
}

static IRawElementProviderFragmentVtbl g_sgp_fragment_vtbl = {
  .QueryInterface = sgp_fragment_query_interface,
  .AddRef = sgp_fragment_add_ref,
  .Release = sgp_fragment_release,
  .Navigate = sgp_fragment_navigate,
  .GetRuntimeId = sgp_fragment_get_runtime_id,
  .get_BoundingRectangle = sgp_fragment_get_bounding_rectangle,
  .GetEmbeddedFragmentRoots = sgp_fragment_get_embedded_root,
  .SetFocus = sgp_fragment_set_focus,
  .get_FragmentRoot = sgp_fragment_get_root
};

static HRESULT STDMETHODCALLTYPE sgp_root_query_interface(
    IRawElementProviderFragmentRoot *self, REFIID riid, void **out) {
  SGPProvider *provider = sgp_fragment_root_from_iface(self);
  return sgp_provider_query_interface(&provider->simple, riid, out);
}

static ULONG STDMETHODCALLTYPE sgp_root_add_ref(
    IRawElementProviderFragmentRoot *self) {
  SGPProvider *provider = sgp_fragment_root_from_iface(self);
  return (ULONG)InterlockedIncrement(&provider->refs);
}

static ULONG STDMETHODCALLTYPE sgp_root_release(
    IRawElementProviderFragmentRoot *self) {
  SGPProvider *provider = sgp_fragment_root_from_iface(self);
  return (ULONG)InterlockedDecrement(&provider->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_root_element_from_point(
    IRawElementProviderFragmentRoot *self, double point_x, double point_y,
    IRawElementProviderFragment **out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = NULL;
  POINT at;
  at.x = (LONG)point_x;
  at.y = (LONG)point_y;
  HWND hit = WindowFromPoint(at);
  while (hit != 0 && sgp_window_from_hwnd(hit) == 0) {
    hit = GetParent(hit);
  }
  SGPProvider *provider = sgp_provider_for_hwnd(hit);
  if (provider != 0) {
    *out = &provider->fragment;
    provider->refs++;
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE sgp_root_get_focus(
    IRawElementProviderFragmentRoot *self, IRawElementProviderFragment **out) {
  (void)self;
  if (!out) return E_POINTER;
  *out = NULL;
  HWND focus = GetFocus();
  while (focus != 0 && sgp_window_from_hwnd(focus) == 0) {
    focus = GetParent(focus);
  }
  SGPProvider *provider = sgp_provider_for_hwnd(focus);
  if (provider != 0) {
    *out = &provider->fragment;
    provider->refs++;
  }
  return S_OK;
}

static IRawElementProviderFragmentRootVtbl g_sgp_fragment_root_vtbl = {
  sgp_root_query_interface,
  sgp_root_add_ref,
  sgp_root_release,
  sgp_root_element_from_point,
  sgp_root_get_focus
};

// UIA client probe used by the gates: reads the provider of a widget window
// back through IUIAutomation and writes "name=...;type=...;enabled=...;focusable=..."
// into output. Returns the length written or a negative error.
static const GUID SGP_CLSID_CUIAutomation =
  {0xFF48DBA4, 0x60EF, 0x4201, {0xAA, 0x87, 0x54, 0x10, 0x3E, 0xEF, 0x59, 0x4E}};
static const GUID SGP_IID_IUIAutomation =
  {0x30CBE57D, 0xD9D0, 0x452A, {0xAB, 0x13, 0x7A, 0xC5, 0xAC, 0x48, 0x25, 0xEE}};

static void sgp_uia_append(char *out, size_t capacity, const char *key,
    const char *value) {
  size_t used = strlen(out);
  if (used + 1 >= capacity) return;
  snprintf(out + used, capacity - used, "%s%s", key, value);
}

static void sgp_uia_read_string(IUIAutomationElement *element,
    PROPERTYID property, const char *key, char *out, size_t capacity) {
  VARIANT value;
  VariantInit(&value);
  if (SUCCEEDED(element->lpVtbl->GetCurrentPropertyValue(element, property,
        &value)) && value.vt == VT_BSTR && value.bstrVal != 0) {
    char utf8[512];
    int written = WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, -1, utf8,
      (int)sizeof(utf8), 0, 0);
    if (written > 0) sgp_uia_append(out, capacity, key, utf8);
  }
  VariantClear(&value);
}

static void sgp_uia_read_int(IUIAutomationElement *element,
    PROPERTYID property, const char *key, char *out, size_t capacity) {
  VARIANT value;
  VariantInit(&value);
  if (SUCCEEDED(element->lpVtbl->GetCurrentPropertyValue(element, property,
        &value)) && value.vt == VT_I4) {
    char number[32];
    snprintf(number, sizeof(number), "%ld", (long)value.lVal);
    sgp_uia_append(out, capacity, key, number);
  }
  VariantClear(&value);
}

static void sgp_uia_read_bool(IUIAutomationElement *element,
    PROPERTYID property, const char *key, char *out, size_t capacity) {
  VARIANT value;
  VariantInit(&value);
  if (SUCCEEDED(element->lpVtbl->GetCurrentPropertyValue(element, property,
        &value)) && value.vt == VT_BOOL) {
    sgp_uia_append(out, capacity, key,
      value.boolVal == VARIANT_TRUE ? "1" : "0");
  }
  VariantClear(&value);
}

int64_t sgp_test_accessibility_snapshot(int64_t window, uint8_t *output,
    int64_t capacity_value) {
  if (output == 0 || capacity_value < 16) return -1;
  // In-process callers pass the neutral window handle; cross-process probes
  // only have the raw HWND. HWNDs are system-wide, so IsWindow decides.
  HWND hwnd = (HWND)(intptr_t)window;
  if (!IsWindow(hwnd)) {
    SGPWindow *handle = sgp_handle(window);
    if (handle == 0 || handle->hwnd == 0 || !IsWindow(handle->hwnd)) return -1;
    hwnd = handle->hwnd;
  }
  output[0] = 0;
  HRESULT hr = CoInitializeEx(0, COINIT_APARTMENTTHREADED);
  int uninit = SUCCEEDED(hr);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return -2;
  IUIAutomation *automation = 0;
  hr = CoCreateInstance(&SGP_CLSID_CUIAutomation, 0, CLSCTX_INPROC_SERVER,
    &SGP_IID_IUIAutomation, (void **)&automation);
  if (FAILED(hr) || automation == 0) {
    if (uninit) CoUninitialize();
    return -3;
  }
  IUIAutomationElement *element = 0;
  hr = automation->lpVtbl->ElementFromHandle(automation, hwnd, &element);
  int result = -4;
  if (SUCCEEDED(hr) && element != 0) {
    char snapshot[1024];
    snapshot[0] = 0;
    sgp_uia_read_string(element, UIA_NamePropertyId, "name=", snapshot,
      sizeof(snapshot));
    sgp_uia_append(snapshot, sizeof(snapshot), ";", "");
    sgp_uia_read_int(element, UIA_ControlTypePropertyId, "type=", snapshot,
      sizeof(snapshot));
    sgp_uia_append(snapshot, sizeof(snapshot), ";", "");
    sgp_uia_read_bool(element, UIA_IsEnabledPropertyId, "enabled=", snapshot,
      sizeof(snapshot));
    sgp_uia_append(snapshot, sizeof(snapshot), ";", "");
    sgp_uia_read_bool(element, UIA_IsKeyboardFocusablePropertyId, "focusable=",
      snapshot, sizeof(snapshot));
    IUnknown *text2_pattern = 0;
    if (SUCCEEDED(element->lpVtbl->GetCurrentPattern(element,
          UIA_TextPattern2Id, &text2_pattern)) && text2_pattern != 0) {
      sgp_uia_append(snapshot, sizeof(snapshot), ";text2=1", "");
      text2_pattern->lpVtbl->Release(text2_pattern);
    }
    SGPWindow *probe_handle = sgp_window_from_hwnd(hwnd);
    if (probe_handle != 0 && probe_handle->accessible != 0)
      sgp_uia_append(snapshot, sizeof(snapshot), ";role=",
        probe_handle->accessible->role);
    IUIAutomationTreeWalker *walker = 0;
    if (SUCCEEDED(automation->lpVtbl->get_ControlViewWalker(automation,
          &walker)) && walker != 0) {
      IUIAutomationElement *parent = 0;
      if (SUCCEEDED(walker->lpVtbl->GetParentElement(walker, element,
            &parent)) && parent != 0) {
        VARIANT parent_name;
        VariantInit(&parent_name);
        if (SUCCEEDED(parent->lpVtbl->GetCurrentPropertyValue(parent,
              UIA_NamePropertyId, &parent_name)) &&
            parent_name.vt == VT_BSTR && parent_name.bstrVal != 0) {
          char parent_utf8[256];
          int parent_written = WideCharToMultiByte(CP_UTF8, 0,
            parent_name.bstrVal, -1, parent_utf8, (int)sizeof(parent_utf8), 0,
            0);
          if (parent_written > 0) sgp_uia_append(snapshot, sizeof(snapshot),
            ";parent=", parent_utf8);
        }
        VariantClear(&parent_name);
        parent->lpVtbl->Release(parent);
      }
      walker->lpVtbl->Release(walker);
    }

    IUnknown *pattern = 0;
    if (SUCCEEDED(element->lpVtbl->GetCurrentPattern(element,
          UIA_InvokePatternId, &pattern)) && pattern != 0) {
      sgp_uia_append(snapshot, sizeof(snapshot), ";invoke=1", "");
      pattern->lpVtbl->Release(pattern);
    }
    sgp_uia_read_bool(element, UIA_IsTextPatternAvailablePropertyId,
      ";textavail=", snapshot, sizeof(snapshot));
    ITextProvider *text = 0;
    if (SUCCEEDED(element->lpVtbl->GetCurrentPattern(element,
          UIA_TextPatternId, (IUnknown **)&text)) && text != 0) {
      ITextRangeProvider *range = 0;
      if (SUCCEEDED(text->lpVtbl->get_DocumentRange(text, &range)) &&
          range != 0) {
        BSTR content = 0;
        if (SUCCEEDED(range->lpVtbl->GetText(range, -1, &content)) &&
            content != 0) {
          char utf8[512];
          int written = WideCharToMultiByte(CP_UTF8, 0, content, -1, utf8,
            (int)sizeof(utf8), 0, 0);
          if (written > 0) sgp_uia_append(snapshot, sizeof(snapshot), ";text=",
            utf8);
          SysFreeString(content);

        }
        range->lpVtbl->Release(range);
      }
      text->lpVtbl->Release(text);
    }
    int length = (int)strlen(snapshot);
    if (length >= (int)capacity_value) length = (int)capacity_value - 1;
    memcpy(output, snapshot, (size_t)length);
    output[length] = 0;
    result = length;
    element->lpVtbl->Release(element);
  }
  automation->lpVtbl->Release(automation);
  if (uninit) CoUninitialize();
  return result;
}

// Finds a top-level window by UTF-8 title (diagnostic cross-process probe).
int64_t sgp_test_find_window(const uint8_t *title_utf8) {
  wchar_t *wide = sgp_wide_from_utf8(title_utf8, (int)strlen((const char *)title_utf8));
  if (wide == 0) return 0;
  HWND found = FindWindowW(0, wide);
  free(wide);
  return (int64_t)(intptr_t)found;
}

// Cross-process selection probe: selects the document range of a text widget
// and reports how many ranges GetSelection returns. Returns -1 on failure.
static int64_t sgp_uia_find_by_type(IUIAutomationTreeWalker *walker,
    IUIAutomationElement *element, int control_type, int depth) {
  if (element == 0 || depth > 32) return 0;
  VARIANT value;
  VariantInit(&value);
  if (SUCCEEDED(element->lpVtbl->GetCurrentPropertyValue(element,
        UIA_ControlTypePropertyId, &value)) && value.vt == VT_I4 &&
      value.lVal == (LONG)control_type) {
    VARIANT native;
    VariantInit(&native);
    int64_t found = 0;
    if (SUCCEEDED(element->lpVtbl->GetCurrentPropertyValue(element,
          UIA_NativeWindowHandlePropertyId, &native)) && native.vt == VT_I4) {
      found = (int64_t)native.lVal;
    }
    VariantClear(&native);
    VariantClear(&value);
    if (found != 0) return found;
  } else {
    VariantClear(&value);
  }
  IUIAutomationElement *child = 0;
  if (FAILED(walker->lpVtbl->GetFirstChildElement(walker, element, &child)) ||
      child == 0) return 0;
  while (child != 0) {
    int64_t found = sgp_uia_find_by_type(walker, child, control_type,
      depth + 1);
    if (found != 0) {
      child->lpVtbl->Release(child);
      return found;
    }
    IUIAutomationElement *next = 0;
    walker->lpVtbl->GetNextSiblingElement(walker, child, &next);
    child->lpVtbl->Release(child);
    child = next;
  }
  return 0;
}

// Finds the HWND of the first descendant with a UIA control type, walking the
// control view. Unlike GWLP_USERDATA inspection this is valid across processes.
int64_t sgp_test_find_uia_descendant(int64_t window_handle,
    int64_t control_type) {
  HWND hwnd = (HWND)(intptr_t)window_handle;
  if (!hwnd || !IsWindow(hwnd)) return 0;
  HRESULT hr = CoInitializeEx(0, COINIT_APARTMENTTHREADED);
  int uninit = SUCCEEDED(hr);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return 0;
  IUIAutomation *automation = 0;
  hr = CoCreateInstance(&SGP_CLSID_CUIAutomation, 0, CLSCTX_INPROC_SERVER,
    &SGP_IID_IUIAutomation, (void **)&automation);
  int64_t found = 0;
  if (SUCCEEDED(hr) && automation != 0) {
    IUIAutomationTreeWalker *walker = 0;
    automation->lpVtbl->get_ControlViewWalker(automation, &walker);
    IUIAutomationElement *root = 0;
    automation->lpVtbl->ElementFromHandle(automation, hwnd, &root);
    if (walker != 0 && root != 0) {
      found = sgp_uia_find_by_type(walker, root, (int)control_type, 0);
    }
    if (root != 0) root->lpVtbl->Release(root);
    if (walker != 0) walker->lpVtbl->Release(walker);
    automation->lpVtbl->Release(automation);
  }
  if (uninit) CoUninitialize();
  return found;
}

// In-process provider test: drives Select/GetSelection directly, bypassing
// the UIA client proxy. Returns the selection count or a negative error.
int64_t sgp_test_provider_selection(int64_t window_handle) {
  SGPWindow *handle = sgp_handle(window_handle);
  if (handle == 0 || handle->hwnd == 0) return -1;
  SGPProvider *provider = sgp_provider_for(handle);
  if (provider == 0) return -2;
  int length = 0;
  wchar_t *document = sgp_document_text(handle->hwnd, &length);
  if (document == 0) return -3;
  free(document);
  SGPTextRange *range = sgp_range_new(provider, 0, length);
  if (range == 0) return -4;
  range->iface.lpVtbl = &g_sgp_range_vtbl;
  HRESULT hr = range->iface.lpVtbl->Select(&range->iface);
  if (FAILED(hr)) {
    range->iface.lpVtbl->Release(&range->iface);
    return -5;
  }
  SAFEARRAY *selected = 0;
  hr = provider->text.lpVtbl->GetSelection(&provider->text, &selected);
  int count = -1;
  if (SUCCEEDED(hr) && selected != 0) {
    count = (int)selected->rgsabound[0].cElements;
    SafeArrayDestroy(selected);
  }
  range->iface.lpVtbl->Release(&range->iface);
  return count;
}

static LONG WINAPI sgp_probe_exception_filter(EXCEPTION_POINTERS *info) {
  unsigned long code = info->ExceptionRecord->ExceptionCode;
  void *address = info->ExceptionRecord->ExceptionAddress;
  printf("EXCEPTION code=%08lx address=%p bases gui=%p uia=%p ole32=%p "
         "combase=%p\n", code, address,
    (void *)GetModuleHandleW(L"libseed_gui_windows.dll"),
    (void *)GetModuleHandleW(L"uiautomationcore.dll"),
    (void *)GetModuleHandleW(L"ole32.dll"),
    (void *)GetModuleHandleW(L"combase.dll"));
  fflush(stdout);
  return EXCEPTION_EXECUTE_HANDLER;
}

// The probe process is short-lived, so the previous filter is not restored.
int64_t sgp_test_accessibility_selection(int64_t window_handle) {
  SetUnhandledExceptionFilter(sgp_probe_exception_filter);
  printf("E1\n"); fflush(stdout);
  HWND hwnd = (HWND)(intptr_t)window_handle;
  if (!hwnd || !IsWindow(hwnd)) return -1;
  HRESULT hr = CoInitializeEx(0, COINIT_APARTMENTTHREADED);
  int uninit = SUCCEEDED(hr);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return -2;
  IUIAutomation *automation = 0;
  hr = CoCreateInstance(&SGP_CLSID_CUIAutomation, 0, CLSCTX_INPROC_SERVER,
    &SGP_IID_IUIAutomation, (void **)&automation);
  if (FAILED(hr) || automation == 0) {
    if (uninit) CoUninitialize();
    return -3;
  }
  IUIAutomationElement *element = 0;
  int result = -4;
  hr = automation->lpVtbl->ElementFromHandle(automation, hwnd, &element);
  printf("E2 hr=%ld\n", (long)hr); fflush(stdout);
  if (SUCCEEDED(hr) && element != 0) {
    ITextProvider *text = 0;
    HRESULT phr = element->lpVtbl->GetCurrentPattern(element,
      UIA_TextPatternId, (IUnknown **)&text);
    printf("E3 hr=%ld text=%p\n", (long)phr, (void *)text); fflush(stdout);
    if (SUCCEEDED(phr) && text != 0) {
      ITextRangeProvider *range = 0;
      HRESULT rhr = text->lpVtbl->get_DocumentRange(text, &range);
      printf("E4 hr=%ld range=%p\n", (long)rhr, (void *)range); fflush(stdout);
      if (SUCCEEDED(rhr) && range != 0) {
        printf("E5\n"); fflush(stdout);
        if (SUCCEEDED(range->lpVtbl->Select(range))) {
          printf("E6\n"); fflush(stdout);
          SAFEARRAY *selected = 0;
          HRESULT shr = text->lpVtbl->GetSelection(text, &selected);
          printf("E7 hr=%ld sel=%p\n", (long)shr, (void *)selected); fflush(stdout);
          if (SUCCEEDED(shr) &&
              selected != 0) {
            result = (int)selected->rgsabound[0].cElements;
            SafeArrayDestroy(selected);
          }
        }
        range->lpVtbl->Release(range);
      }
      text->lpVtbl->Release(text);
    }
    element->lpVtbl->Release(element);
  }
  automation->lpVtbl->Release(automation);
  if (uninit) CoUninitialize();
  return result;
}

int64_t sgp_test_first_child(int64_t parent) {
  HWND window = (HWND)(intptr_t)parent;
  if (!window || !IsWindow(window)) return 0;
  return (int64_t)(intptr_t)GetWindow(window, GW_CHILD);
}

// Diagnostic: class, GWLP_USERDATA and accessible role of one HWND.
int64_t sgp_test_inspect_window(int64_t window_handle, uint8_t *output,
    int64_t capacity_value) {
  HWND hwnd = (HWND)(intptr_t)window_handle;
  if (!hwnd || !IsWindow(hwnd) || output == 0 || capacity_value < 16) return -1;
  output[0] = 0;
  wchar_t class_name[128];
  class_name[0] = 0;
  GetClassNameW(hwnd, class_name, 128);
  char class_utf8[256];
  class_utf8[0] = 0;
  if (WideCharToMultiByte(CP_UTF8, 0, class_name, -1, class_utf8,
        (int)sizeof(class_utf8), 0, 0) <= 0) class_utf8[0] = 0;
  LONG_PTR userdata = GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  SGPWindow *handle = sgp_window_from_hwnd(hwnd);
  const char *role = (handle != 0 && handle->accessible != 0) ?
    handle->accessible->role : "";
  int accessible = handle != 0 && handle->accessible != 0;
  char text[512];
  snprintf(text, sizeof(text),
    "class=%s;userdata=%lld;accessible=%d;role=%s", class_utf8,
    (long long)userdata, accessible, role);
  int length = (int)strlen(text);
  if (length >= (int)capacity_value) length = (int)capacity_value - 1;
  memcpy(output, text, (size_t)length);
  output[length] = 0;
  return length;
}

typedef struct {
  const char *role;
  HWND found;
} SGPFindChild;

typedef struct {
  char *out;
  int length;
  int capacity;
  int count;
} SGPDump;

static BOOL CALLBACK sgp_dump_child_proc(HWND child, LPARAM param) {
  SGPDump *dump = (SGPDump *)param;
  if (dump->count >= 8 || dump->length >= dump->capacity - 128) return FALSE;
  SGPWindow *handle = sgp_window_from_hwnd(child);
  const char *role = (handle != 0 && handle->accessible != 0) ?
    handle->accessible->role : "-";
  LONG_PTR userdata = GetWindowLongPtrW(child, GWLP_USERDATA);
  char entry[160];
  int n = snprintf(entry, sizeof(entry), "%llx/u%lld/%s;",
    (unsigned long long)(uintptr_t)child, (long long)userdata, role);
  if (n <= 0) return TRUE;
  if (dump->length + n >= dump->capacity) return FALSE;
  memcpy(dump->out + dump->length, entry, (size_t)n);
  dump->length += n;
  dump->out[dump->length] = 0;
  dump->count++;
  return TRUE;
}

int64_t sgp_test_dump_descendants(int64_t parent, uint8_t *output,
    int64_t capacity_value) {
  HWND window = (HWND)(intptr_t)parent;
  if (!window || !IsWindow(window) || output == 0 || capacity_value < 32)
    return -1;
  output[0] = 0;
  SGPDump dump;
  dump.out = (char *)output;
  dump.length = 0;
  dump.capacity = (int)capacity_value;
  dump.count = 0;
  EnumChildWindows(window, sgp_dump_child_proc, (LPARAM)&dump);
  return dump.length;
}

static BOOL CALLBACK sgp_find_child_proc(HWND child, LPARAM param) {
  SGPFindChild *search = (SGPFindChild *)param;
  SGPWindow *handle = sgp_window_from_hwnd(child);
  if (handle != 0 && handle->accessible != 0 &&
      strcmp(handle->accessible->role, search->role) == 0) {
    search->found = child;
    return FALSE;
  }
  return TRUE;
}

// First descendant whose accessible role matches (diagnostic probe helper).
int64_t sgp_test_find_accessible_child(int64_t parent,
    const uint8_t *role_utf8) {
  HWND window = (HWND)(intptr_t)parent;
  if (!window || !IsWindow(window) || role_utf8 == 0) return 0;
  SGPFindChild search;
  search.role = (const char *)role_utf8;
  search.found = 0;
  EnumChildWindows(window, sgp_find_child_proc, (LPARAM)&search);
  return (int64_t)(intptr_t)search.found;
}

// Accessibility metadata for a widget window, pushed from the Seed semantic
// model. The flags use gui_core's A11Y_STATE_* bit values.
int64_t sgp_window_accessible(int64_t window, const uint8_t *role,
    int64_t role_length, const uint8_t *label, int64_t label_length) {
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0 || role_length < 0 ||
      role_length >= (int64_t)sizeof(((SGPAccessible *)0)->role) ||
      label_length < 0) return -1;
  if (handle->accessible == 0) {
    handle->accessible = (SGPAccessible *)calloc(1, sizeof(SGPAccessible));
    if (handle->accessible == 0) return -2;
  }
  if (role != 0 && role_length > 0) {
    memcpy(handle->accessible->role, role, (size_t)role_length);
  }
  handle->accessible->role[role_length] = 0;
  char *copy = (char *)malloc((size_t)label_length + 1);
  if (copy == 0) return -2;
  if (label != 0 && label_length > 0) memcpy(copy, label, (size_t)label_length);
  copy[label_length] = 0;
  free(handle->accessible->label);
  handle->accessible->label = copy;
  return 0;
}

int64_t sgp_window_accessible_state(int64_t window, int64_t flags,
    int64_t actions) {
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || handle->hwnd == 0) return -1;
  if (handle->accessible == 0) {
    handle->accessible = (SGPAccessible *)calloc(1, sizeof(SGPAccessible));
    if (handle->accessible == 0) return -2;
  }
  handle->accessible->flags = flags;
  handle->accessible->actions = actions;
  return 0;
}

// Current IME composition string as UTF-8 ("" when there is none).
int64_t sgp_window_ime_composition(int64_t window, uint8_t *output,
    int64_t capacity_value) {
  SGPWindow *handle = sgp_handle(window);
  if (handle == 0 || output == 0 || capacity_value < 1) return -1;
  output[0] = 0;
  if (handle->ime_composition == 0 || handle->ime_length <= 0) return 0;
  int written = WideCharToMultiByte(CP_UTF8, 0, handle->ime_composition,
    handle->ime_length, (char *)output, (int)capacity_value, 0, 0);
  if (written < 0) written = 0;
  if (written >= (int)capacity_value) written = (int)capacity_value - 1;
  output[written] = 0;
  return written;
}
