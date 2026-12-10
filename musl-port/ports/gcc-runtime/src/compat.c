/* Compatibility glue for the GCC 14.2 x86_64 static runtime archives.
 * These shims target a single statically linked ELF image on proshivkaOS.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

struct pos_dl_find_object {
    unsigned long long flags;
    void *map_start;
    void *map_end;
    void *link_map;
    void *eh_frame;
    unsigned long long reserved[7];
};

extern char __executable_start[] __attribute__((weak));
extern char _end[] __attribute__((weak));
extern char __GNU_EH_FRAME_HDR[] __attribute__((weak));

/* GCC 14's distro libgcc_eh was built against glibc's private helper.
 * A static proshivkaOS process has exactly one image, so provide its bounds
 * and PT_GNU_EH_FRAME header directly. No DSO support is implied. */
int _dl_find_object(void *address, struct pos_dl_find_object *out)
{
    uintptr_t pc = (uintptr_t)address;
    uintptr_t lo = (uintptr_t)__executable_start;
    uintptr_t hi = (uintptr_t)_end;
    if (!out || !lo || !hi || pc < lo || pc >= hi ||
        !__GNU_EH_FRAME_HDR)
        return -1;
    out->flags = 0;
    out->map_start = __executable_start;
    out->map_end = _end;
    out->link_map = NULL;
    out->eh_frame = __GNU_EH_FRAME_HDR;
    for (unsigned i = 0; i < 7; ++i)
        out->reserved[i] = 0;
    return 0;
}

/* GCC 14 was built with glibc's C23 symbol version. musl exposes the
 * compatible strtoul interface under its standard name. */
unsigned long __isoc23_strtoul(const char *s, char **end, int base)
{
    return strtoul(s, end, base);
}

/* musl has no glibc-private optimization flag. Zero forces the conservative
 * thread-safe path in GCC's libsupc++ atomicity helpers. */
int __libc_single_threaded = 0;
