#ifndef PROSHIVKAOS_USER_MODE_H
#define PROSHIVKAOS_USER_MODE_H

#include <stdint.h>
#include "vm.h"

/* Run a CPL3 image using the x86_64 user ABI. The stack pointer must be
 * 16-byte aligned and point into a writable user stack mapping. */
int user_mode_run(vm_space_t *space, uint64_t entry, uint64_t user_stack,
                  int *exit_status);

/* Called by the architecture exception path. Never returns for a user fault. */
void user_mode_abort_from_exception(uint64_t vector, uint64_t error_code,
                                    uint64_t instruction_pointer)
    __attribute__((noreturn));

#endif
