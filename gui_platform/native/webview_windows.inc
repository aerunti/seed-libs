/* webview_windows.inc - minimal WebView2 host for the neutral Windows backend.
 *
 * The WebView2 runtime is driven through COM with asynchronous completion
 * handlers; this file implements the two handlers in C (hand-written vtables)
 * and pumps messages until each step completes. The loader DLL is resolved at
 * runtime, like the archived workbench does.
 */
#include <objbase.h>
#include <oleauto.h>
#include "vendor/webview2/WebView2.h"

typedef HRESULT(STDMETHODCALLTYPE *SGPWebViewEnvironmentFn)(PCWSTR,
  PCWSTR, ICoreWebView2EnvironmentOptions *,
  ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);

typedef struct SGPWebViewEnvironmentHandler {
  ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler iface;
  LONG refs;
  int done;
  HRESULT result;
  ICoreWebView2Environment *environment;
} SGPWebViewEnvironmentHandler;

typedef struct SGPWebViewControllerHandler {
  ICoreWebView2CreateCoreWebView2ControllerCompletedHandler iface;
  LONG refs;
  int done;
  HRESULT result;
  ICoreWebView2Controller *controller;
} SGPWebViewControllerHandler;

static SGPWebViewEnvironmentHandler *sgp_webview_environment_handler(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *self) {
  return (SGPWebViewEnvironmentHandler *)self;
}

static SGPWebViewControllerHandler *sgp_webview_controller_handler(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *self) {
  return (SGPWebViewControllerHandler *)self;
}

static HRESULT STDMETHODCALLTYPE sgp_webview_environment_query(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *self,
    REFIID riid, void **out) {
  if (out == 0) return E_POINTER;
  *out = 0;
  if (IsEqualGUID(riid, &IID_IUnknown) ||
      IsEqualGUID(riid, &IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)) {
    *out = self;
    self->lpVtbl->AddRef(self);
    return S_OK;
  }
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE sgp_webview_environment_add_ref(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *self) {
  return (ULONG)InterlockedIncrement(&sgp_webview_environment_handler(self)->refs);
}

static ULONG STDMETHODCALLTYPE sgp_webview_environment_release(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *self) {
  return (ULONG)InterlockedDecrement(&sgp_webview_environment_handler(self)->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_webview_environment_invoke(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *self,
    HRESULT result, ICoreWebView2Environment *environment) {
  SGPWebViewEnvironmentHandler *handler =
    sgp_webview_environment_handler(self);
  handler->result = result;
  handler->environment = environment;
  if (environment != 0) environment->lpVtbl->AddRef(environment);
  handler->done = 1;
  return S_OK;
}

static ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandlerVtbl
  g_sgp_webview_environment_vtbl = {
    sgp_webview_environment_query,
    sgp_webview_environment_add_ref,
    sgp_webview_environment_release,
    sgp_webview_environment_invoke
};

static HRESULT STDMETHODCALLTYPE sgp_webview_controller_query(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *self,
    REFIID riid, void **out) {
  if (out == 0) return E_POINTER;
  *out = 0;
  if (IsEqualGUID(riid, &IID_IUnknown) ||
      IsEqualGUID(riid, &IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)) {
    *out = self;
    self->lpVtbl->AddRef(self);
    return S_OK;
  }
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE sgp_webview_controller_add_ref(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *self) {
  return (ULONG)InterlockedIncrement(&sgp_webview_controller_handler(self)->refs);
}

static ULONG STDMETHODCALLTYPE sgp_webview_controller_release(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *self) {
  return (ULONG)InterlockedDecrement(&sgp_webview_controller_handler(self)->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_webview_controller_invoke(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *self,
    HRESULT result, ICoreWebView2Controller *controller) {
  SGPWebViewControllerHandler *handler =
    sgp_webview_controller_handler(self);
  handler->result = result;
  handler->controller = controller;
  if (controller != 0) controller->lpVtbl->AddRef(controller);
  handler->done = 1;
  return S_OK;
}

static ICoreWebView2CreateCoreWebView2ControllerCompletedHandlerVtbl
  g_sgp_webview_controller_vtbl = {
    sgp_webview_controller_query,
    sgp_webview_controller_add_ref,
    sgp_webview_controller_release,
    sgp_webview_controller_invoke
};

typedef struct SGPWebViewScriptHandler {
  ICoreWebView2ExecuteScriptCompletedHandler iface;
  LONG refs;
  int done;
  HRESULT result;
  wchar_t output[1024];
} SGPWebViewScriptHandler;

static SGPWebViewScriptHandler *sgp_webview_script_handler(
    ICoreWebView2ExecuteScriptCompletedHandler *self) {
  return (SGPWebViewScriptHandler *)self;
}

static HRESULT STDMETHODCALLTYPE sgp_webview_script_query(
    ICoreWebView2ExecuteScriptCompletedHandler *self, REFIID riid,
    void **out) {
  if (out == 0) return E_POINTER;
  *out = 0;
  if (IsEqualGUID(riid, &IID_IUnknown) ||
      IsEqualGUID(riid, &IID_ICoreWebView2ExecuteScriptCompletedHandler)) {
    *out = self;
    self->lpVtbl->AddRef(self);
    return S_OK;
  }
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE sgp_webview_script_add_ref(
    ICoreWebView2ExecuteScriptCompletedHandler *self) {
  return (ULONG)InterlockedIncrement(&sgp_webview_script_handler(self)->refs);
}

static ULONG STDMETHODCALLTYPE sgp_webview_script_release(
    ICoreWebView2ExecuteScriptCompletedHandler *self) {
  return (ULONG)InterlockedDecrement(&sgp_webview_script_handler(self)->refs);
}

static HRESULT STDMETHODCALLTYPE sgp_webview_script_invoke(
    ICoreWebView2ExecuteScriptCompletedHandler *self, HRESULT result,
    LPCWSTR json) {
  SGPWebViewScriptHandler *handler = sgp_webview_script_handler(self);
  handler->result = result;
  handler->output[0] = 0;
  if (json != 0) {
    int i = 0;
    while (json[i] != 0 && i < 1023) {
      handler->output[i] = json[i];
      i = i + 1;
    }
    handler->output[i] = 0;
  }
  handler->done = 1;
  return S_OK;
}

static ICoreWebView2ExecuteScriptCompletedHandlerVtbl
  g_sgp_webview_script_vtbl = {
    sgp_webview_script_query,
    sgp_webview_script_add_ref,
    sgp_webview_script_release,
    sgp_webview_script_invoke
};

static ICoreWebView2 *g_sgp_webview_core = 0;

static wchar_t *sgp_webview_wide(const uint8_t *text, int64_t length);

static void sgp_webview_pump(int *done) {
  MSG message;
  while (!*done && GetMessageW(&message, 0, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
}

/* Opens a WebView2 in the given parent HWND and navigates to about:blank.
 * Returns the controller handle or a negative error. */
static int64_t sgp_webview_open_inner(int64_t parent) {
  SGPWindow *handle = sgp_handle(parent);
  if (handle == 0 || handle->hwnd == 0) return -1;
  HWND hwnd = handle->hwnd;
  HMODULE loader = LoadLibraryW(L"WebView2Loader.dll");
  if (loader == 0) return -2;
  SGPWebViewEnvironmentFn create_environment =
    (SGPWebViewEnvironmentFn)GetProcAddress(loader,
      "CreateCoreWebView2EnvironmentWithOptions");
  if (create_environment == 0) return -3;
  SGPWebViewEnvironmentHandler *environment_handler =
    (SGPWebViewEnvironmentHandler *)calloc(1, sizeof(*environment_handler));
  if (environment_handler == 0) return -4;
  environment_handler->iface.lpVtbl = &g_sgp_webview_environment_vtbl;
  environment_handler->refs = 1;
  environment_handler->result =
    create_environment(0, L"seed-webview-data", 0, &environment_handler->iface);
  if (FAILED(environment_handler->result)) return -5;
  sgp_webview_pump(&environment_handler->done);
  if (!environment_handler->done) return -61;
  if (FAILED(environment_handler->result)) {
    return -1000000 - (int64_t)(uint32_t)environment_handler->result;
  }
  if (environment_handler->environment == 0) return -63;
  SGPWebViewControllerHandler *controller_handler =
    (SGPWebViewControllerHandler *)calloc(1, sizeof(*controller_handler));
  if (controller_handler == 0) return -7;
  controller_handler->iface.lpVtbl = &g_sgp_webview_controller_vtbl;
  controller_handler->refs = 1;
  controller_handler->result =
    environment_handler->environment->lpVtbl->CreateCoreWebView2Controller(
      environment_handler->environment, hwnd, &controller_handler->iface);
  if (FAILED(controller_handler->result)) return -8;
  sgp_webview_pump(&controller_handler->done);
  if (!controller_handler->done ||
      FAILED(controller_handler->result) ||
      controller_handler->controller == 0) return -9;
  RECT client;
  GetClientRect(hwnd, &client);
  controller_handler->controller->lpVtbl->put_Bounds(controller_handler->controller,
    client);
  ICoreWebView2 *webview = 0;
  if (FAILED(controller_handler->controller->lpVtbl->get_CoreWebView2(
        controller_handler->controller, &webview)) || webview == 0) {
    return -10;
  }
  webview->lpVtbl->Navigate(webview, L"about:blank");
  g_sgp_webview_core = webview;
  return (int64_t)(intptr_t)controller_handler->controller;
}

/* CoInitializeEx is required on the calling thread before the WebView2
 * environment is created (CO_E_NOTINITIALIZED otherwise). The UI thread is
 * single-threaded apartment, so a message pump is valid while it runs. */
int64_t sgp_webview_open(int64_t parent) {
  HRESULT com = CoInitializeEx(0, COINIT_APARTMENTTHREADED);
  int64_t result = sgp_webview_open_inner(parent);
  if (SUCCEEDED(com)) CoUninitialize();
  return result;
}

/* Runs script (UTF-8) in the opened view and copies the JSON result as UTF-8
 * into output. Returns the byte length or a negative error. */
int64_t sgp_webview_execute_script(const uint8_t *script_utf8,
    int64_t length, int64_t output, int64_t capacity) {
  if (g_sgp_webview_core == 0 || script_utf8 == 0 || output == 0 ||
      capacity < 2) return -1;
  wchar_t *script_wide = sgp_webview_wide(script_utf8, length);
  if (script_wide == 0) return -2;
  SGPWebViewScriptHandler *handler =
    (SGPWebViewScriptHandler *)calloc(1, sizeof(*handler));
  if (handler == 0) return -2;
  handler->iface.lpVtbl = &g_sgp_webview_script_vtbl;
  handler->refs = 1;
  handler->result = g_sgp_webview_core->lpVtbl->ExecuteScript(
    g_sgp_webview_core, script_wide, &handler->iface);
  free(script_wide);
  if (FAILED(handler->result)) return -3;
  sgp_webview_pump(&handler->done);
  if (!handler->done || FAILED(handler->result)) return -4;
  int written = WideCharToMultiByte(CP_UTF8, 0, handler->output, -1,
    (char *)(intptr_t)output, (int)capacity, 0, 0);
  if (written < 0) written = 0;
  if (written >= (int)capacity) written = (int)capacity - 1;
  ((char *)(intptr_t)output)[written] = 0;
  return written;
}

static wchar_t *sgp_webview_wide(const uint8_t *text, int64_t length) {
  if (text == 0 || length < 0) return 0;
  int count = MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)length, 0, 0);
  if (count < 0) return 0;
  wchar_t *wide = (wchar_t *)malloc(((size_t)count + 1) * sizeof(wchar_t));
  if (wide == 0) return 0;
  if (count > 0) {
    MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)length, wide, count);
  }
  wide[count] = 0;
  return wide;
}

/* Replaces the document with html (UTF-8) through NavigateToString. */
int64_t sgp_webview_load_html(const uint8_t *html_utf8, int64_t length) {
  if (g_sgp_webview_core == 0 || html_utf8 == 0) return -1;
  wchar_t *wide = sgp_webview_wide(html_utf8, length);
  if (wide == 0) return -2;
  HRESULT result = g_sgp_webview_core->lpVtbl->NavigateToString(
    g_sgp_webview_core, wide);
  free(wide);
  return SUCCEEDED(result) ? 0 : -3;
}
