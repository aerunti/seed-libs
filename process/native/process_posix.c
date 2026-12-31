/* process_posix.c - native process helpers for the Seed process package.
 *
 * libc functions with names that collide with Seed builtins (read, write,
 * pipe) are exported under unique sgp_ names so the Seed side can bind them
 * without clashing. Built as libseed_process.so by the gates.
 */
#include <stdint.h>
#include <unistd.h>

int64_t sgp_pipe(int64_t fds) {
  int pair[2];
  if (pipe(pair) != 0) return -1;
  int32_t *out = (int32_t *)(intptr_t)fds;
  if (out == 0) return -1;
  out[0] = pair[0];
  out[1] = pair[1];
  return 0;
}

int64_t sgp_read(int64_t fd, int64_t buffer, int64_t count) {
  return (int64_t)read((int)fd, (void *)(intptr_t)buffer, (size_t)count);
}

int64_t sgp_write(int64_t fd, int64_t buffer, int64_t count) {
  return (int64_t)write((int)fd, (const void *)(intptr_t)buffer, (size_t)count);
}
