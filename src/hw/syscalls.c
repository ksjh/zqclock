/*
 * Minimal newlib system calls. The firmware does no file I/O; these exist
 * only because newlib's reentrancy layer references them (the linker drops
 * them again with --gc-sections).
 *
 * No heap: the firmware allocates nothing. newlib's snprintf back end
 * (__ssputs_r) references _realloc_r and _free_r for growable buffers
 * (asprintf), which would pull in the whole allocator (about 0.8 KB);
 * snprintf into a fixed buffer never calls them. These definitions replace
 * newlib's: any allocation fails cleanly (NULL, ENOMEM) instead of using
 * memory the linker script does not reserve.
 */
#include <errno.h>
#include <stddef.h>

struct _reent;

void *_malloc_r(struct _reent *r, size_t n) {
  (void)r;
  (void)n;
  errno = ENOMEM;
  return NULL;
}
void *_realloc_r(struct _reent *r, void *p, size_t n) {
  (void)r;
  (void)p;
  (void)n;
  errno = ENOMEM;
  return NULL;
}
void _free_r(struct _reent *r, void *p) {
  (void)r;
  (void)p;
}

int _close(int fd) {
  (void)fd;
  errno = ENOSYS;
  return -1;
}
int _lseek(int fd, int offset, int whence) {
  (void)fd;
  (void)offset;
  (void)whence;
  errno = ENOSYS;
  return -1;
}
int _read(int fd, char *buf, int len) {
  (void)fd;
  (void)buf;
  (void)len;
  errno = ENOSYS;
  return -1;
}
int _write(int fd, const char *buf, int len) {
  (void)fd;
  (void)buf;
  (void)len;
  errno = ENOSYS;
  return -1;
}
