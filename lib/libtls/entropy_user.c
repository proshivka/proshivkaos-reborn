#include <stddef.h>
#include <stdint.h>
#include <proshivkaos/syscall.h>
#include "../../net/entropy.h"

/* Userland TLS obtains fresh entropy from the kernel syscall, not from the
 * kernel's RDTSC/PIT entropy implementation. */
int hal_entropy(uint8_t *buffer, size_t length) {
    if (!buffer && length) return -1;
    long result = pos_getrandom(buffer, length, 0);
    return result == (long)length ? 0 : -1;
}
