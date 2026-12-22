/* windows_terminal.inc — bounded ConPTY terminal sessions for windows.c.
 *
 * Loads CreatePseudoConsole/ResizePseudoConsole/ClosePseudoConsole from
 * kernel32.dll at runtime so older Windows hosts still load the shim and
 * report terminal sessions unavailable (-8). Handles are opaque generation
 * tokens; output is buffered across UTF-8 code-point boundaries.
 */
#include <wchar.h>
#include <aclapi.h>

#ifndef SGP_TERMINAL_CAPACITY
#define SGP_TERMINAL_CAPACITY 32
#endif
#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif
#ifndef PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES
#define PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES 0x00020009
#endif
#ifndef FILE_TRAVERSE
#define FILE_TRAVERSE 0x00000020
#endif

typedef HRESULT (WINAPI *SGP_CreateAppContainerProfileFn)(PCWSTR, PCWSTR,
  PCWSTR, void *, DWORD, PSID *);
typedef HRESULT (WINAPI *SGP_DeleteAppContainerProfileFn)(PCWSTR);

typedef struct SGP_SECURITY_CAPABILITIES {
  PSID AppContainerSid;
  void *Capabilities;
  DWORD CapabilityCount;
  DWORD Reserved;
} SGP_SECURITY_CAPABILITIES;

static SGP_CreateAppContainerProfileFn g_sgp_create_container;
static SGP_DeleteAppContainerProfileFn g_sgp_delete_container;
static int g_sgp_container_api_state;

static int sgp_term_load_container_api(void) {
  if (g_sgp_container_api_state != 0) return g_sgp_container_api_state == 1;
  g_sgp_container_api_state = -1;
  HMODULE userenv = LoadLibraryW(L"userenv.dll");
  if (userenv == 0) return 0;
  g_sgp_create_container = (SGP_CreateAppContainerProfileFn)(void *)
    GetProcAddress(userenv, "CreateAppContainerProfile");
  g_sgp_delete_container = (SGP_DeleteAppContainerProfileFn)(void *)
    GetProcAddress(userenv, "DeleteAppContainerProfile");
  if (g_sgp_create_container == 0 || g_sgp_delete_container == 0) return 0;
  g_sgp_container_api_state = 1;
  return 1;
}

typedef HRESULT (WINAPI *SGP_CreatePseudoConsoleFn)(COORD, HANDLE, HANDLE,
  DWORD, HANDLE *);
typedef HRESULT (WINAPI *SGP_ResizePseudoConsoleFn)(HANDLE, COORD);
typedef void (WINAPI *SGP_ClosePseudoConsoleFn)(HANDLE);

static SGP_CreatePseudoConsoleFn g_sgp_term_create;
static SGP_ResizePseudoConsoleFn g_sgp_term_resize;
static SGP_ClosePseudoConsoleFn g_sgp_term_close;
static int g_sgp_term_api_state;

typedef struct SGPACLPaths {
  wchar_t **items;
  int count;
  int capacity;
} SGPACLPaths;

typedef struct SGPTerminal {
  HANDLE process;
  HANDLE input;
  HANDLE output;
  HANDLE pseudo_console;
  uint64_t generation;
  unsigned char pending[4];
  int pending_length;
  int active;
  HANDLE job;
  PSID container_sid;
  wchar_t *container_name;
  SGPACLPaths acl_paths;
} SGPTerminal;

static SGPTerminal g_sgp_terminals[SGP_TERMINAL_CAPACITY];

static int sgp_term_load_api(void) {
  if (g_sgp_term_api_state != 0) return g_sgp_term_api_state == 1;
  g_sgp_term_api_state = -1;
  HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
  if (kernel == 0) return 0;
  g_sgp_term_create = (SGP_CreatePseudoConsoleFn)(void *)GetProcAddress(kernel,
    "CreatePseudoConsole");
  g_sgp_term_resize = (SGP_ResizePseudoConsoleFn)(void *)GetProcAddress(kernel,
    "ResizePseudoConsole");
  g_sgp_term_close = (SGP_ClosePseudoConsoleFn)(void *)GetProcAddress(kernel,
    "ClosePseudoConsole");
  if (g_sgp_term_create == 0 || g_sgp_term_resize == 0 ||
      g_sgp_term_close == 0) return 0;
  g_sgp_term_api_state = 1;
  return 1;
}

static int sgp_term_cstr_length(const uint8_t *text, int limit) {
  if (text == 0) return 0;
  int length = 0;
  while (length < limit && text[length] != 0) length++;
  return length < limit ? length : -1;
}

static wchar_t *sgp_term_wide_from_utf8(const uint8_t *text, int length) {
  if (length < 0 || (length > 0 && text == 0)) return 0;
  int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
    (const char *)text, length, 0, 0);
  if (count < 0) return 0;
  wchar_t *wide = (wchar_t *)calloc((size_t)count + 1, sizeof(wchar_t));
  if (wide == 0) return 0;
  if (count > 0 && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        (const char *)text, length, wide, count) != count) {
    free(wide);
    return 0;
  }
  return wide;
}

static SGPTerminal *sgp_term_lookup(int64_t handle) {
  if (handle <= 0) return 0;
  int slot = (int)(handle & 255) - 1;
  uint64_t generation = (uint64_t)handle >> 8;
  if (slot < 0 || slot >= SGP_TERMINAL_CAPACITY) return 0;
  SGPTerminal *terminal = &g_sgp_terminals[slot];
  if (!terminal->active || terminal->generation != generation) return 0;
  return terminal;
}

static void sgp_term_cleanup_container(SGPACLPaths *paths, wchar_t *name,
    PSID sid);

static void sgp_term_release(SGPTerminal *terminal) {
  if (terminal->input != 0) CloseHandle(terminal->input);
  if (terminal->output != 0) CloseHandle(terminal->output);
  if (terminal->process != 0) CloseHandle(terminal->process);
  if (terminal->pseudo_console != 0 && g_sgp_term_close != 0)
    g_sgp_term_close(terminal->pseudo_console);
  terminal->input = 0;
  terminal->output = 0;
  terminal->process = 0;
  terminal->pseudo_console = 0;
  if (terminal->job != 0) CloseHandle(terminal->job);
  terminal->job = 0;
  sgp_term_cleanup_container(&terminal->acl_paths,
    terminal->container_name, terminal->container_sid);
  terminal->container_name = 0;
  terminal->container_sid = 0;
  terminal->pending_length = 0;
  terminal->active = 0;
}

static int sgp_term_utf8_prefix(const unsigned char *data, int length,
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

static void sgp_term_acl_paths_init(SGPACLPaths *paths) {
  paths->items = 0;
  paths->count = 0;
  paths->capacity = 0;
}

static int sgp_term_acl_record(SGPACLPaths *paths, const wchar_t *path) {
  for (int i = 0; i < paths->count; i++) {
    if (wcscmp(paths->items[i], path) == 0) return 1;
  }
  if (paths->count == paths->capacity) {
    int next = paths->capacity == 0 ? 8 : paths->capacity * 2;
    if (next > 4096) return 0;
    wchar_t **items = (wchar_t **)realloc(paths->items,
      (size_t)next * sizeof(wchar_t *));
    if (items == 0) return 0;
    paths->items = items;
    paths->capacity = next;
  }
  size_t length = wcslen(path);
  wchar_t *copy = (wchar_t *)malloc((length + 1) * sizeof(wchar_t));
  if (copy == 0) return 0;
  memcpy(copy, path, (length + 1) * sizeof(wchar_t));
  paths->items[paths->count++] = copy;
  return 1;
}

static void sgp_term_acl_paths_free(SGPACLPaths *paths) {
  if (paths->items != 0) {
    for (int i = 0; i < paths->count; i++) free(paths->items[i]);
    free(paths->items);
  }
  paths->items = 0;
  paths->count = 0;
  paths->capacity = 0;
}

static void sgp_term_acl_revoke_path(const wchar_t *path, PSID sid) {
  PACL old_dacl = 0;
  PSECURITY_DESCRIPTOR descriptor = 0;
  DWORD status = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
    DACL_SECURITY_INFORMATION, 0, 0, &old_dacl, 0, &descriptor);
  if (status != ERROR_SUCCESS) return;
  EXPLICIT_ACCESS_W entry;
  ZeroMemory(&entry, sizeof(entry));
  entry.grfAccessPermissions = 0;
  entry.grfAccessMode = REVOKE_ACCESS;
  entry.grfInheritance = NO_INHERITANCE;
  entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  entry.Trustee.ptstrName = (LPWSTR)sid;
  PACL new_dacl = 0;
  status = SetEntriesInAclW(1, &entry, old_dacl, &new_dacl);
  if (status == ERROR_SUCCESS) {
    SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
      DACL_SECURITY_INFORMATION, 0, 0, new_dacl, 0);
  }
  if (new_dacl != 0) LocalFree(new_dacl);
  if (descriptor != 0) LocalFree(descriptor);
}

static void sgp_term_acl_revoke_all(SGPACLPaths *paths, PSID sid) {
  if (sid != 0) {
    for (int i = paths->count - 1; i >= 0; i--) {
      sgp_term_acl_revoke_path(paths->items[i], sid);
    }
  }
  sgp_term_acl_paths_free(paths);
}

static void sgp_term_cleanup_container(SGPACLPaths *paths, wchar_t *name,
    PSID sid) {
  if (paths != 0) sgp_term_acl_revoke_all(paths, sid);
  if (name != 0) {
    if (g_sgp_delete_container != 0) g_sgp_delete_container(name);
    free(name);
  }
  if (sid != 0) FreeSid(sid);
}

static int sgp_term_grant_path(const wchar_t *path, PSID sid,
    DWORD access, int inherit, SGPACLPaths *recorded) {
  PACL old_dacl = 0;
  PSECURITY_DESCRIPTOR descriptor = 0;
  DWORD status = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
    DACL_SECURITY_INFORMATION, 0, 0, &old_dacl, 0, &descriptor);
  if (status != ERROR_SUCCESS) return 0;
  if (recorded != 0 && !sgp_term_acl_record(recorded, path)) {
    LocalFree(descriptor);
    return 0;
  }
  EXPLICIT_ACCESS_W entry;
  ZeroMemory(&entry, sizeof(entry));
  entry.grfAccessPermissions = access;
  entry.grfAccessMode = GRANT_ACCESS;
  entry.grfInheritance = inherit ? SUB_CONTAINERS_AND_OBJECTS_INHERIT :
    NO_INHERITANCE;
  entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  entry.Trustee.ptstrName = (LPWSTR)sid;
  PACL new_dacl = 0;
  status = SetEntriesInAclW(1, &entry, old_dacl, &new_dacl);
  if (status == ERROR_SUCCESS) {
    status = SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
      DACL_SECURITY_INFORMATION, 0, 0, new_dacl, 0);
  }
  if (new_dacl != 0) LocalFree(new_dacl);
  if (descriptor != 0) LocalFree(descriptor);
  return status == ERROR_SUCCESS;
}

static int sgp_term_join_path(wchar_t *out, size_t capacity,
    const wchar_t *base, const wchar_t *leaf) {
  size_t blen = wcslen(base);
  size_t llen = wcslen(leaf);
  if (blen + llen + 2 > capacity) return 0;
  memcpy(out, base, blen * sizeof(wchar_t));
  out[blen++] = L'\\';
  memcpy(out + blen, leaf, (llen + 1) * sizeof(wchar_t));
  return 1;
}

static int sgp_term_grant_tree(const wchar_t *path, PSID sid,
    DWORD access, int depth, SGPACLPaths *recorded) {
  if (depth > 16) return 0;
  DWORD attrs = GetFileAttributesW(path);
  if (attrs == INVALID_FILE_ATTRIBUTES) return 0;
  int is_dir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (!sgp_term_grant_path(path, sid, access, is_dir, recorded)) return 0;
  if (!is_dir) return 1;
  wchar_t pattern[32768];
  if (!sgp_term_join_path(pattern, 32768, path, L"*")) return 0;
  WIN32_FIND_DATAW found;
  HANDLE find = FindFirstFileW(pattern, &found);
  if (find == INVALID_HANDLE_VALUE) {
    return GetLastError() == ERROR_FILE_NOT_FOUND;
  }
  int count = 0;
  int ok = 1;
  do {
    if (wcscmp(found.cFileName, L".") == 0 ||
        wcscmp(found.cFileName, L"..") == 0) continue;
    if (++count > 4096) { ok = 0; break; }
    wchar_t child[32768];
    if (!sgp_term_join_path(child, 32768, path, found.cFileName)) {
      ok = 0; break;
    }
    if (!sgp_term_grant_tree(child, sid, access, depth + 1, recorded)) {
      ok = 0; break;
    }
  } while (FindNextFileW(find, &found));
  FindClose(find);
  return ok;
}

static void sgp_term_grant_ancestors(const wchar_t *path, PSID sid,
    SGPACLPaths *recorded) {
  wchar_t buffer[32768];
  size_t len = wcslen(path);
  if (len == 0 || len >= 32768) return;
  memcpy(buffer, path, (len + 1) * sizeof(wchar_t));
  for (;;) {
    wchar_t *slash = wcsrchr(buffer, L'\\');
    if (slash == 0) break;
    if (slash == buffer + 2 && buffer[1] == L':') break;
    *slash = 0;
    if (wcslen(buffer) <= 2) break;
    sgp_term_grant_path(buffer, sid, FILE_TRAVERSE, 0, recorded);
    if (slash == buffer) break;
  }
}

static int sgp_term_prepare_container(const wchar_t *root,
    const wchar_t *control, const wchar_t *program, int64_t capabilities,
    SGPACLPaths *recorded, PSID *sid_out, wchar_t **name_out) {
  if (!sgp_term_load_container_api()) return 0;
  wchar_t name[128];
  _snwprintf(name, 127, L"SeedSandbox-%lu-%lu",
    (unsigned long)GetCurrentProcessId(),
    (unsigned long)(GetTickCount64() & 0xffffffffu));
  name[127] = 0;
  PSID sid = 0;
  HRESULT hr = g_sgp_create_container(name, name, L"Seed plugin sandbox",
    0, 0, &sid);
  if (hr < 0 || sid == 0) return 0;
  size_t name_len = wcslen(name);
  wchar_t *name_copy = (wchar_t *)malloc((name_len + 1) * sizeof(wchar_t));
  if (name_copy == 0) { FreeSid(sid); return 0; }
  memcpy(name_copy, name, (name_len + 1) * sizeof(wchar_t));
  sgp_term_grant_ancestors(root, sid, recorded);
  sgp_term_grant_ancestors(control, sid, recorded);
  sgp_term_grant_ancestors(program, sid, recorded);
  int ok = 1;
  if ((capabilities & 3) == 0) {
    ok = sgp_term_grant_path(root, sid,
      FILE_TRAVERSE | FILE_READ_ATTRIBUTES, 0, recorded);
  } else {
    DWORD root_access = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    if ((capabilities & 2) != 0)
      root_access |= FILE_GENERIC_WRITE | DELETE;
    ok = sgp_term_grant_tree(root, sid, root_access, 0, recorded);
  }
  if (ok) ok = sgp_term_grant_tree(control, sid, FILE_ALL_ACCESS, 0,
    recorded);
  if (ok) ok = sgp_term_grant_path(program, sid,
    FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, 0, recorded);
  if (ok) {
    wchar_t *last = wcsrchr(program, L'\\');
    if (last != 0) {
      wchar_t dir[32768];
      size_t dlen = (size_t)(last - program);
      if (dlen > 0 && dlen < 32768) {
        memcpy(dir, program, dlen * sizeof(wchar_t));
        dir[dlen] = 0;
        ok = sgp_term_grant_tree(dir, sid,
          FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, 0, recorded);
      }
    }
  }
  if (!ok) {
    sgp_term_cleanup_container(recorded, name_copy, sid);
    return 0;
  }
  *sid_out = sid;
  *name_out = name_copy;
  return 1;
}

static int sgp_term_start_impl(const uint8_t *program_utf8,
    const uint8_t *arguments_utf8, const uint8_t *directory_utf8,
    int64_t columns_value, int64_t rows_value, const uint8_t *control_utf8,
    int64_t capabilities, int confined) {
  int program_length = sgp_term_cstr_length(program_utf8, 32768);
  int arguments_length = sgp_term_cstr_length(arguments_utf8, 32768);
  int directory_length = sgp_term_cstr_length(directory_utf8, 32768);
  int control_length = confined ? sgp_term_cstr_length(control_utf8, 32768) : 0;
  int columns = (int)columns_value;
  int rows = (int)rows_value;
  if (program_length <= 0 || arguments_length < 0 || directory_length < 0 ||
      control_length < 0 || (confined && control_length <= 0) ||
      columns < 2 || columns > 500 || rows < 1 || rows > 200) return -1;
  if (capabilities < 0 || capabilities > 3) return -1;
  if (!sgp_term_load_api()) return -8;
  int slot = -1;
  for (int index = 0; index < SGP_TERMINAL_CAPACITY; index++) {
    if (!g_sgp_terminals[index].active) { slot = index; break; }
  }
  if (slot < 0) return -2;
  wchar_t *program = sgp_term_wide_from_utf8(program_utf8, program_length);
  wchar_t *arguments = arguments_length > 0 ?
    sgp_term_wide_from_utf8(arguments_utf8, arguments_length) :
    (wchar_t *)calloc(1, sizeof(wchar_t));
  wchar_t *directory = directory_length > 0 ?
    sgp_term_wide_from_utf8(directory_utf8, directory_length) : 0;
  wchar_t *control = control_length > 0 ?
    sgp_term_wide_from_utf8(control_utf8, control_length) : 0;
  if (program == 0 || arguments == 0 ||
      (directory_length > 0 && directory == 0) ||
      (control_length > 0 && control == 0)) {
    free(program); free(arguments); free(directory); free(control);
    return -3;
  }
  size_t program_wide = wcslen(program);
  size_t arguments_wide = wcslen(arguments);
  wchar_t *command = (wchar_t *)calloc(program_wide * 2 + arguments_wide + 4,
    sizeof(wchar_t));
  if (command == 0) {
    free(program); free(arguments); free(directory); free(control);
    return -4;
  }
  size_t position = 0;
  command[position++] = L'"';
  memcpy(command + position, program, program_wide * sizeof(wchar_t));
  position += program_wide;
  command[position++] = L'"';
  if (arguments_wide > 0) {
    command[position++] = L' ';
    memcpy(command + position, arguments, arguments_wide * sizeof(wchar_t));
    position += arguments_wide;
  }
  command[position] = 0;

  SGPACLPaths acl_paths;
  sgp_term_acl_paths_init(&acl_paths);
  PSID container_sid = 0;
  wchar_t *container_name = 0;
  if (confined && (directory == 0 || !sgp_term_prepare_container(directory,
        control, program, capabilities, &acl_paths, &container_sid,
        &container_name))) {
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    free(program); free(arguments); free(directory); free(control);
    free(command);
    return -10;
  }

  HANDLE child_input = 0, parent_input = 0;
  HANDLE parent_output = 0, child_output = 0;
  if (!CreatePipe(&child_input, &parent_input, 0, 0) ||
      !CreatePipe(&parent_output, &child_output, 0, 0)) {
    if (child_input) CloseHandle(child_input);
    if (parent_input) CloseHandle(parent_input);
    if (parent_output) CloseHandle(parent_output);
    if (child_output) CloseHandle(child_output);
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    container_name = 0;
    container_sid = 0;
    free(program); free(arguments); free(directory); free(control);
    free(command);
    return -5;
  }
  COORD dimensions = {(SHORT)columns, (SHORT)rows};
  HANDLE pseudo_console = 0;
  HRESULT create_status = g_sgp_term_create(dimensions, child_input,
    child_output, 0, &pseudo_console);
  if (FAILED(create_status) || pseudo_console == 0) {
    CloseHandle(child_input); CloseHandle(child_output);
    CloseHandle(parent_input); CloseHandle(parent_output);
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    container_name = 0;
    container_sid = 0;
    free(program); free(arguments); free(directory); free(control);
    free(command);
    return -9;
  }
  unsigned int attribute_count = confined ? 2u : 1u;
  SIZE_T attribute_size = 0;
  InitializeProcThreadAttributeList(0, attribute_count, 0, &attribute_size);
  LPPROC_THREAD_ATTRIBUTE_LIST attributes =
    (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0,
      attribute_size);
  if (attributes == 0 || !InitializeProcThreadAttributeList(attributes,
        attribute_count, 0, &attribute_size)) {
    if (attributes) HeapFree(GetProcessHeap(), 0, attributes);
    CloseHandle(child_input); CloseHandle(child_output);
    g_sgp_term_close(pseudo_console);
    CloseHandle(parent_input); CloseHandle(parent_output);
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    container_name = 0;
    container_sid = 0;
    free(program); free(arguments); free(directory); free(control);
    free(command);
    return -7;
  }
  if (!UpdateProcThreadAttribute(attributes, 0,
        PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, pseudo_console,
        sizeof(pseudo_console), 0, 0)) {
    DeleteProcThreadAttributeList(attributes);
    HeapFree(GetProcessHeap(), 0, attributes);
    CloseHandle(child_input); CloseHandle(child_output);
    g_sgp_term_close(pseudo_console);
    CloseHandle(parent_input); CloseHandle(parent_output);
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    container_name = 0;
    container_sid = 0;
    free(program); free(arguments); free(directory); free(control);
    free(command);
    return -7;
  }
  SGP_SECURITY_CAPABILITIES security;
  ZeroMemory(&security, sizeof(security));
  security.AppContainerSid = container_sid;
  if (confined && !UpdateProcThreadAttribute(attributes, 0,
        PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &security,
        sizeof(security), 0, 0)) {
    DeleteProcThreadAttributeList(attributes);
    HeapFree(GetProcessHeap(), 0, attributes);
    CloseHandle(child_input); CloseHandle(child_output);
    g_sgp_term_close(pseudo_console);
    CloseHandle(parent_input); CloseHandle(parent_output);
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    container_name = 0;
    container_sid = 0;
    free(program); free(arguments); free(directory); free(control);
    free(command);
    return -7;
  }
  STARTUPINFOEXW startup;
  ZeroMemory(&startup, sizeof(startup));
  startup.StartupInfo.cb = sizeof(startup);
  // With a pseudoconsole the child must attach to it instead of inheriting
  // the parent's stdio: Windows copies redirected parent handles into the
  // child unless STARTF_USESTDHANDLES is set. The std handles stay null, so
  // the child opens the pseudoconsole ones. (Same pattern as node-pty and
  // wezterm/portable-pty.)
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.lpAttributeList = attributes;
  PROCESS_INFORMATION information;
  ZeroMemory(&information, sizeof(information));
  DWORD creation_flags = EXTENDED_STARTUPINFO_PRESENT |
    (confined ? CREATE_SUSPENDED : 0);
  BOOL started = CreateProcessW(0, command, 0, 0, FALSE,
    creation_flags, 0, directory, &startup.StartupInfo, &information);
  DWORD error = started ? ERROR_SUCCESS : GetLastError();
  CloseHandle(child_input); CloseHandle(child_output);
  DeleteProcThreadAttributeList(attributes);
  HeapFree(GetProcessHeap(), 0, attributes);
  free(program); free(arguments); free(directory); free(control);
  free(command);
  if (!started) {
    g_sgp_term_close(pseudo_console);
    CloseHandle(parent_input); CloseHandle(parent_output);
    sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
    container_name = 0;
    container_sid = 0;
    return -1000 - (int64_t)error;
  }
  HANDLE job = 0;
  if (confined) {
    job = CreateJobObjectW(0, 0);
    int job_ok = 0;
    if (job != 0) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
      ZeroMemory(&limits, sizeof(limits));
      limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
      limits.BasicLimitInformation.ActiveProcessLimit = 1;
      if (SetInformationJobObject(job, JobObjectExtendedLimitInformation,
            &limits, sizeof(limits))) {
        JOBOBJECT_BASIC_UI_RESTRICTIONS ui;
        ZeroMemory(&ui, sizeof(ui));
        ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_ALL;
        if (SetInformationJobObject(job, JobObjectBasicUIRestrictions,
              &ui, sizeof(ui))) {
          job_ok = AssignProcessToJobObject(job, information.hProcess);
        }
      }
    }
    if (!job_ok) {
      DWORD job_error = GetLastError();
      if (job != 0) CloseHandle(job);
      TerminateProcess(information.hProcess, 1);
      CloseHandle(information.hThread);
      CloseHandle(information.hProcess);
      g_sgp_term_close(pseudo_console);
      CloseHandle(parent_input); CloseHandle(parent_output);
      sgp_term_cleanup_container(&acl_paths, container_name, container_sid);
      container_name = 0;
      container_sid = 0;
      return -1100 - (int64_t)job_error;
    }
    ResumeThread(information.hThread);
  }
  CloseHandle(information.hThread);
  SGPTerminal *terminal = &g_sgp_terminals[slot];
  uint64_t generation = terminal->generation + 1;
  if (generation == 0 || generation > (uint64_t)(INT64_MAX >> 8))
    generation = 1;
  terminal->generation = generation;
  terminal->process = information.hProcess;
  terminal->input = parent_input;
  terminal->output = parent_output;
  terminal->pseudo_console = pseudo_console;
  terminal->pending_length = 0;
  terminal->active = 1;
  terminal->job = job;
  terminal->container_sid = container_sid;
  terminal->container_name = container_name;
  terminal->acl_paths = acl_paths;
  return (int64_t)((generation << 8) | (uint64_t)(slot + 1));
}

int64_t sgp_terminal_start(const uint8_t *program_utf8,
    const uint8_t *arguments_utf8, const uint8_t *directory_utf8,
    int64_t columns_value, int64_t rows_value) {
  return sgp_term_start_impl(program_utf8, arguments_utf8, directory_utf8,
    columns_value, rows_value, 0, 0, 0);
}

int64_t sgp_terminal_start_confined(const uint8_t *program_utf8,
    const uint8_t *arguments_utf8, const uint8_t *directory_utf8,
    int64_t columns_value, int64_t rows_value, const uint8_t *policy_utf8) {
  if (policy_utf8 == 0) return -1;
  const char *newline = strchr((const char *)policy_utf8, '\n');
  if (newline == 0) return -1;
  size_t control_length = (size_t)(newline - (const char *)policy_utf8);
  if (control_length == 0 || control_length > 30000) return -1;
  char *control_copy = (char *)malloc(control_length + 1);
  if (control_copy == 0) return -4;
  memcpy(control_copy, policy_utf8, control_length);
  control_copy[control_length] = 0;
  long capabilities = strtol(newline + 1, 0, 10);
  int64_t result = sgp_term_start_impl(program_utf8, arguments_utf8,
    directory_utf8, columns_value, rows_value, (const uint8_t *)control_copy,
    (int64_t)capabilities, 1);
  free(control_copy);
  return result;
}

int64_t sgp_terminal_resize(int64_t session, int64_t columns_value,
    int64_t rows_value) {
  SGPTerminal *terminal = sgp_term_lookup(session);
  int columns = (int)columns_value;
  int rows = (int)rows_value;
  if (terminal == 0 || columns < 2 || columns > 500 || rows < 1 || rows > 200)
    return -1;
  COORD dimensions = {(SHORT)columns, (SHORT)rows};
  return SUCCEEDED(g_sgp_term_resize(terminal->pseudo_console, dimensions)) ?
    0 : -2;
}

int64_t sgp_terminal_write(int64_t session, const uint8_t *data,
    int64_t length_value) {
  SGPTerminal *terminal = sgp_term_lookup(session);
  if (terminal == 0 || length_value < 0 ||
      (length_value > 0 && data == 0)) return -1;
  int length = (int)length_value;
  int offset = 0;
  while (offset < length) {
    DWORD written = 0;
    DWORD amount = (DWORD)(length - offset);
    if (!WriteFile(terminal->input, data + offset, amount, &written, 0) ||
        written == 0) return -2;
    offset += (int)written;
  }
  return offset;
}

int64_t sgp_terminal_read(int64_t session, uint8_t *output,
    int64_t capacity_value, int64_t timeout_value) {
  SGPTerminal *terminal = sgp_term_lookup(session);
  if (terminal == 0 || output == 0 || capacity_value < 8 ||
      capacity_value > 65536 || timeout_value < 0 ||
      timeout_value > 600000) return -1;
  int capacity = (int)capacity_value;
  int timeout_ms = (int)timeout_value;
  ULONGLONG start = GetTickCount64();
  unsigned char *combined = (unsigned char *)malloc((size_t)capacity + 4);
  if (combined == 0) return -3;
  int result = 0;
  for (;;) {
    DWORD available = 0;
    if (!PeekNamedPipe(terminal->output, 0, 0, 0, &available, 0)) {
      DWORD exit_code = 0;
      if (GetExitCodeProcess(terminal->process, &exit_code) &&
          exit_code != STILL_ACTIVE) {
        result = terminal->pending_length == 0 ? 0 : -3;
        break;
      }
      result = -2;
      break;
    }
    if (available > 0) {
      int total = terminal->pending_length;
      memcpy(combined, terminal->pending, (size_t)total);
      DWORD requested = (DWORD)(capacity - total);
      if (requested > available) requested = available;
      DWORD received = 0;
      if (!ReadFile(terminal->output, combined + total, requested, &received,
            0) || received == 0) {
        result = -2;
        break;
      }
      total += (int)received;
      int complete = 0;
      if (!sgp_term_utf8_prefix(combined, total, &complete)) {
        result = -4;
        break;
      }
      int pending = total - complete;
      if (pending > 3) { result = -4; break; }
      if (pending > 0) memcpy(terminal->pending, combined + complete,
        (size_t)pending);
      terminal->pending_length = pending;
      if (complete > 0) memcpy(output, combined, (size_t)complete);
      result = complete;
      break;
    }
    DWORD exit_code = 0;
    if (GetExitCodeProcess(terminal->process, &exit_code) &&
        exit_code != STILL_ACTIVE) {
      result = terminal->pending_length == 0 ? 0 : -3;
      break;
    }
    if (GetTickCount64() - start >= (ULONGLONG)timeout_ms) {
      result = 0;
      break;
    }
    Sleep(10);
  }
  free(combined);
  return result;
}

int64_t sgp_terminal_status(int64_t session) {
  SGPTerminal *terminal = sgp_term_lookup(session);
  if (terminal == 0) return -2;
  DWORD code = 0;
  if (!GetExitCodeProcess(terminal->process, &code)) return -2;
  if (code == STILL_ACTIVE) return -1;
  return (int64_t)code;
}

int64_t sgp_terminal_close(int64_t session, int64_t terminate) {
  SGPTerminal *terminal = sgp_term_lookup(session);
  if (terminal == 0) return -1;
  DWORD code = STILL_ACTIVE;
  if (GetExitCodeProcess(terminal->process, &code) && code == STILL_ACTIVE) {
    if (terminate) TerminateProcess(terminal->process, 1);
    WaitForSingleObject(terminal->process, 1000);
    if (GetExitCodeProcess(terminal->process, &code) &&
        code == STILL_ACTIVE) {
      TerminateProcess(terminal->process, 1);
      WaitForSingleObject(terminal->process, 1000);
    }
  }
  sgp_term_release(terminal);
  return 0;
}
