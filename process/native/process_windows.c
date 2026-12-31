/* process_windows.c - native Windows helpers for the Seed process package.
 *
 * Seed's FFI allows at most six integer/pointer arguments, so Win32 calls
 * with wider signatures (CreateProcessW) are wrapped here with unique sgp_
 * names. Built as libseed_process.dll by the gates.
 */
#include <windows.h>
#include <stdint.h>

/* Fills info with hProcess, hThread, dwProcessId and dwThreadId (x64 layout:
 * two 8-byte handles then two 4-byte ids). Returns 0 or -1. */
static HANDLE sgp_duplicate_inheritable(HANDLE source) {
  HANDLE copy = 0;
  if (!DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &copy,
        0, TRUE, DUPLICATE_SAME_ACCESS)) return 0;
  return copy;
}

int64_t sgp_process_create(int64_t command, int64_t startup, int64_t info,
    int64_t environment, int64_t directory, int64_t flags) {
  PROCESS_INFORMATION process_info;
  ZeroMemory(&process_info, sizeof(process_info));
  // Only the std handles are inherited: duplicate them as inheritable so the
  // child does not hold the parent's pipe ends (which would stop EOF).
  LPSTARTUPINFOW startup_info = (LPSTARTUPINFOW)(intptr_t)startup;
  HANDLE inherited_in = 0;
  HANDLE inherited_out = 0;
  HANDLE inherited_err = 0;
  if (startup_info->hStdInput != 0) {
    inherited_in = sgp_duplicate_inheritable(startup_info->hStdInput);
    if (inherited_in == 0) return -2;
    startup_info->hStdInput = inherited_in;
  }
  if (startup_info->hStdOutput != 0) {
    inherited_out = sgp_duplicate_inheritable(startup_info->hStdOutput);
    if (inherited_out == 0) return -2;
    startup_info->hStdOutput = inherited_out;
  }
  if (startup_info->hStdError != 0) {
    inherited_err = sgp_duplicate_inheritable(startup_info->hStdError);
    if (inherited_err == 0) return -2;
    startup_info->hStdError = inherited_err;
  }
  LPVOID environment_block = 0;
  LPCWSTR directory_path = 0;
  if ((flags & 1) != 0) environment_block = (LPVOID)(intptr_t)environment;
  if ((flags & 2) != 0) directory_path = (LPCWSTR)(intptr_t)directory;
  BOOL ok = CreateProcessW(0, (LPWSTR)(intptr_t)command, 0, 0, TRUE, 0,
    environment_block, directory_path,
    (LPSTARTUPINFOW)(intptr_t)startup, &process_info);
  if (inherited_in != 0) CloseHandle(inherited_in);
  if (inherited_out != 0) CloseHandle(inherited_out);
  if (inherited_err != 0) CloseHandle(inherited_err);
  if (!ok) return -1;
  int32_t *out = (int32_t *)(intptr_t)info;
  *(int64_t *)(out) = (int64_t)(intptr_t)process_info.hProcess;
  *(int64_t *)(out + 2) = (int64_t)(intptr_t)process_info.hThread;
  out[4] = (int32_t)process_info.dwProcessId;
  out[5] = (int32_t)process_info.dwThreadId;
  return 0;
}

/* 0 = stdin, 1 = stdout, 2 = stderr. */
int64_t sgp_standard_handle(int64_t which) {
  DWORD id = STD_INPUT_HANDLE;
  if (which == 1) id = STD_OUTPUT_HANDLE;
  else if (which == 2) id = STD_ERROR_HANDLE;
  return (int64_t)(intptr_t)GetStdHandle(id);
}

int64_t sgp_process_wait(int64_t handle, int64_t milliseconds) {
  return (int64_t)WaitForSingleObject((HANDLE)(intptr_t)handle,
    (DWORD)milliseconds);
}

int64_t sgp_process_exit_code(int64_t handle) {
  DWORD code = 0;
  if (!GetExitCodeProcess((HANDLE)(intptr_t)handle, &code)) return -1;
  return (int64_t)code;
}

int64_t sgp_process_terminate(int64_t handle, int64_t code) {
  return TerminateProcess((HANDLE)(intptr_t)handle, (UINT)code) ? 0 : -1;
}

int64_t sgp_handle_close(int64_t handle) {
  return CloseHandle((HANDLE)(intptr_t)handle) ? 0 : -1;
}

/* Creates an inheritable pipe pair and stores both handles at the addresses
 * given by the caller. */
int64_t sgp_pipe(int64_t read_ptr, int64_t write_ptr) {
  SECURITY_ATTRIBUTES attributes;
  attributes.nLength = sizeof(attributes);
  attributes.lpSecurityDescriptor = 0;
  attributes.bInheritHandle = FALSE;
  HANDLE read_end = 0;
  HANDLE write_end = 0;
  if (!CreatePipe(&read_end, &write_end, &attributes, 0)) return -1;
  *(int64_t *)(intptr_t)read_ptr = (int64_t)(intptr_t)read_end;
  *(int64_t *)(intptr_t)write_ptr = (int64_t)(intptr_t)write_end;
  return 0;
}

int64_t sgp_read(int64_t handle, int64_t buffer, int64_t count) {
  DWORD read_count = 0;
  if (!ReadFile((HANDLE)(intptr_t)handle, (LPVOID)(intptr_t)buffer,
        (DWORD)count, &read_count, 0)) return -1;
  return (int64_t)read_count;
}

/* Reads at most count bytes, waiting up to timeout_ms for the handle to be
 * signalled first (pipes are waitable), so a child that never answers cannot
 * block the caller. Returns 0 on timeout, -1 on error, else the byte count. */
int64_t sgp_read_timeout(int64_t handle, int64_t buffer, int64_t count,
    int64_t timeout_ms) {
  DWORD waited = WaitForSingleObject((HANDLE)(intptr_t)handle,
    (DWORD)timeout_ms);
  if (waited == WAIT_TIMEOUT) return 0;
  if (waited != WAIT_OBJECT_0) return -1;
  DWORD read_count = 0;
  if (!ReadFile((HANDLE)(intptr_t)handle, (LPVOID)(intptr_t)buffer,
        (DWORD)count, &read_count, 0)) return -1;
  return (int64_t)read_count;
}

int64_t sgp_write(int64_t handle, int64_t buffer, int64_t count) {
  DWORD written = 0;
  if (!WriteFile((HANDLE)(intptr_t)handle, (LPCVOID)(intptr_t)buffer,
        (DWORD)count, &written, 0)) return -1;
  return (int64_t)written;
}

/* Opens a stdio path as an inheritable handle (wide path pointer). */
int64_t sgp_file_open(int64_t path, int64_t write_mode) {
  SECURITY_ATTRIBUTES attributes;
  attributes.nLength = sizeof(attributes);
  attributes.lpSecurityDescriptor = 0;
  attributes.bInheritHandle = TRUE;
  HANDLE handle = CreateFileW((LPCWSTR)(intptr_t)path,
    write_mode ? GENERIC_WRITE : GENERIC_READ, 3, &attributes,
    write_mode ? CREATE_ALWAYS : OPEN_EXISTING, 0, 0);
  if (handle == INVALID_HANDLE_VALUE) return -1;
  return (int64_t)(intptr_t)handle;
}
