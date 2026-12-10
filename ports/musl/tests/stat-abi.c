#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysinfo.h>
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
_Static_assert(SYS_getdents == 23, "proshivkaOS getdents number");
_Static_assert(SYS_statfs == 74, "proshivkaOS statfs number");
_Static_assert(SYS_fstatfs == 75, "proshivkaOS fstatfs number");
_Static_assert(SYS_sysinfo == 76, "proshivkaOS sysinfo number");
/* The kernel writes these structs directly into libc buffers. musl reserves
 * 256 spare bytes after the kernel-visible prefix of struct sysinfo, so only
 * the prefix layout and offsets are part of the ABI. */
_Static_assert(sizeof(struct statfs) == 120, "musl x86_64 statfs size");
_Static_assert(offsetof(struct statfs, f_blocks) == 16, "statfs f_blocks offset");
_Static_assert(offsetof(struct statfs, f_fsid) == 56, "statfs f_fsid offset");
_Static_assert(offsetof(struct statfs, f_namelen) == 64, "statfs f_namelen offset");
_Static_assert(sizeof(struct sysinfo) >= 112, "musl x86_64 sysinfo prefix size");
_Static_assert(offsetof(struct sysinfo, totalram) == 32, "sysinfo totalram offset");
_Static_assert(offsetof(struct sysinfo, procs) == 80, "sysinfo procs offset");
_Static_assert(offsetof(struct sysinfo, mem_unit) == 104, "sysinfo mem_unit offset");
int main(void) { return 0; }
