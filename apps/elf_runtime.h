/* apps/elf_runtime.h — связь ELF loader с RamFS и HAL allocator. */
#ifndef PROSHIVKAOS_ELF_RUNTIME_H
#define PROSHIVKAOS_ELF_RUNTIME_H

#include "../kernel/elf_loader.h"

elf_load_error_t elf_runtime_load_file(const char *path, elf_image_t *out);
void elf_runtime_unload(elf_image_t *image);

#if defined(__x86_64__)
#include "../kernel/vm.h"
/* Map a validated ELF image into a fresh x86_64 process address space. */
int elf_runtime_map_image(const elf_image_t *image, vm_space_t *space);
/* Map an image, build the SysV-style initial stack (argc/argv/envp/auxv),
 * enter CPL3 and return the process status. argv/envp are copied into user
 * memory; their source buffers need not remain alive after this call. */
int elf_runtime_execute_argv(const elf_image_t *image,
                             int argc, const char *const argv[],
                             int envc, const char *const envp[],
                             int *exit_status);
/* Backwards-compatible entry point: starts with argc=0 and envc=0. */
int elf_runtime_execute(const elf_image_t *image, int *exit_status);
/* Prepare a fresh address space for execve. The caller owns `space` and must
 * activate it before destroying the previous address space. */
int elf_runtime_prepare_exec(const char *path,
                             int argc, const char *const argv[],
                             int envc, const char *const envp[],
                             vm_space_t *space,
                             uint64_t *entry_out, uint64_t *stack_out);
#endif

#endif
