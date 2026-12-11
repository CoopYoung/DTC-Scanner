#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

extern int __io_putchar(int ch);

extern uint8_t _end;
extern uint8_t _estack;
extern uint32_t _Min_Stack_Size;

int _write(int file, char *ptr, int len)
{
  int i;

  (void)file;
  for (i = 0; i < len; i++) {
    __io_putchar((int)(unsigned char)ptr[i]);
  }
  return len;
}

int _isatty(int file)
{
  (void)file;
  return 1;
}

int _close(int file)
{
  (void)file;
  return -1;
}

int _lseek(int file, int ptr, int dir)
{
  (void)file;
  (void)ptr;
  (void)dir;
  return 0;
}

int _read(int file, char *ptr, int len)
{
  (void)file;
  (void)ptr;
  (void)len;
  return 0;
}

int _fstat(int file, struct stat *st)
{
  (void)file;
  st->st_mode = S_IFCHR;
  return 0;
}

void *_sbrk(ptrdiff_t incr)
{
  static uint8_t *heap_end;
  uint8_t *prev;
  uint8_t *limit;

  if (heap_end == 0) {
    heap_end = &_end;
  }
  limit = (uint8_t *)((uintptr_t)&_estack - (uintptr_t)&_Min_Stack_Size);
  if (heap_end + incr > limit) {
    errno = ENOMEM;
    return (void *)-1;
  }
  prev = heap_end;
  heap_end += incr;
  return prev;
}
