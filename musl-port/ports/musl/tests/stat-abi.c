#include <sys/stat.h>
#include <stddef.h>
#include <stdint.h>
#include <bits/syscall.h>
_Static_assert(sizeof(struct stat) == 144, "musl x86_64 stat size");
_Static_assert(offsetof(struct stat, st_mode) == 24, "st_mode offset");
_Static_assert(offsetof(struct stat, st_size) == 48, "st_size offset");
_Static_assert(offsetof(struct stat, st_atim) == 72, "st_atim offset");
_Static_assert(SYS_fstat == 13, "proshivkaOS fstat number");
_Static_assert(SYS_stat == 14, "proshivkaOS stat number");
_Static_assert(SYS_newfstatat == 25, "proshivkaOS fstatat number");
_Static_assert(SYS_getdents64 == 23, "proshivkaOS getdents64 number");
int main(void) { return 0; }
