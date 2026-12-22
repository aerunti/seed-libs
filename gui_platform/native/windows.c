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
#include <string.h>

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

typedef struct SGPWindow {
  HWND hwnd;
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

static int64_t sgp_value(SGPWindow *handle) {
  return (int64_t)(uintptr_t)handle;
}

static void sgp_clear_lines(SGPWindow *handle) {
  if (handle == 0) return;
  for (int i = 0; i < handle->line_count; i++) free(handle->lines[i].text);
  handle->line_count = 0;
  handle->rect_count = 0;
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
