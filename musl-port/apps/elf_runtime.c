/* apps/elf_runtime.c — источник ELF из RamFS, память через HAL. */
#include "elf_runtime.h"
#include "hal.h"
#include "ramfs.h"
#if defined(__x86_64__)
#include "../kernel/user_mode.h"
#endif

static int ramfs_elf_read(void *ctx, uint64_t offset, void *dst, size_t length) {
    const char *path = (const char *)ctx;
    long got = ramfs_read(path, (size_t)offset, dst, length);
    return got == (long)length ? 0 : -1;
}

elf_load_error_t elf_runtime_load_file(const char *path, elf_image_t *out) {
    if (!path || !out) return ELF_LOAD_E_ARGUMENT;
    const ramfs_file_t *file = ramfs_lookup(path);
    if (!file || file->is_dir) return ELF_LOAD_E_IO;

    elf_reader_t reader;
    reader.ctx = (void *)path;
    reader.size = file->size;
    reader.read_at = ramfs_elf_read;

    elf_allocator_t allocator;
    allocator.alloc = hal_mem_try_alloc;
    allocator.free = hal_mem_free;
    return elf64_load(&reader, &allocator, out);
}

void elf_runtime_unload(elf_image_t *image) {
    elf64_unload(image);
}

#if defined(__x86_64__)
#include "../kernel/vm.h"

int elf_runtime_map_image(const elf_image_t *image, vm_space_t *space) {
    if (!image || !space || !space->valid) return -1;
    uint8_t page[VM_PAGE_SIZE];
    for (unsigned si=0; si<image->segment_count; si++) {
        const elf_segment_t *seg=&image->segments[si];
        if (!seg->memory || !seg->memsz || seg->filesz > seg->memsz ||
            seg->vaddr > UINT64_MAX - seg->memsz)
            return -1;
        uint64_t end = seg->vaddr + seg->memsz;
        if (end > UINT64_MAX - (VM_PAGE_SIZE - 1u))
            return -1;
        uint64_t first = seg->vaddr & ~(uint64_t)(VM_PAGE_SIZE - 1u);
        uint64_t limit = (end + VM_PAGE_SIZE - 1u) &
                         ~(uint64_t)(VM_PAGE_SIZE - 1u);
        /* Keep all images in the low canonical user range and reserve the
         * top of that range for a guarded, separately mapped user stack. */
        if (first < VM_USER_BASE || limit > VM_USER_STACK_GUARD_BASE)
            return -1;
        uint32_t prot=VM_PROT_READ;
        if (seg->flags & ELF64_PF_W) prot|=VM_PROT_WRITE;
        if (seg->flags & ELF64_PF_X) prot|=VM_PROT_EXEC;
        for (uint64_t va=first; va<limit; va+=VM_PAGE_SIZE) {
            for (size_t j=0;j<VM_PAGE_SIZE;j++) page[j]=0;
            uint64_t lo=va>seg->vaddr?va:seg->vaddr;
            uint64_t hi=(va+VM_PAGE_SIZE)<end?(va+VM_PAGE_SIZE):end;
            if (hi>lo) {
                uint64_t off=lo-seg->vaddr;
                size_t n=(size_t)(hi-lo);
                if (off<seg->filesz) {
                    size_t copy=n;
                    if (copy>seg->filesz-off) copy=(size_t)(seg->filesz-off);
                    for(size_t j=0;j<copy;j++) page[(size_t)(lo-va)+j]=seg->memory[(size_t)off+j];
                }
            }
            if (vm_space_map(space,va,prot,page,sizeof(page))) return -1;
        }
    }
    return 0;
}

/* x86_64 uses the Variant-II TLS layout: the thread pointer is at the
 * high end of the static TLS block and TLS variables are addressed at
 * negative offsets from FS.base. Reserve a low, fixed user range which is
 * outside the current brk/mmap arenas. */
#define ELF_USER_TLS_BASE 0x0000000060000000ULL
#define ELF_USER_TLS_MAX  (64u * 1024u)

static uint64_t align_up_u64(uint64_t value, uint64_t alignment) {
    if (alignment <= 1) return value;
    return (value + alignment - 1u) & ~(alignment - 1u);
}

static int elf_runtime_map_tls(const elf_image_t *image, vm_space_t *space) {
    if (!image || !space || !space->valid || image->tls_memsz > ELF_USER_TLS_MAX ||
        image->tls_filesz > image->tls_memsz) return -1;
    uint64_t alignment = image->tls_align > 16 ? image->tls_align : 16;
    if ((alignment & (alignment - 1u)) != 0 || alignment > ELF_USER_TLS_MAX)
        return -1;
    uint64_t tp = align_up_u64(ELF_USER_TLS_BASE + image->tls_memsz, alignment);
    if (tp < ELF_USER_TLS_BASE || tp > ELF_USER_TLS_BASE + ELF_USER_TLS_MAX + VM_PAGE_SIZE)
        return -1;
    uint64_t end = tp + 32u; /* TCB + two-word DTV */
    uint64_t limit = align_up_u64(end, VM_PAGE_SIZE);
    uint64_t first = ELF_USER_TLS_BASE;
    for (uint64_t va = first; va < limit; va += VM_PAGE_SIZE) {
        uint8_t page[VM_PAGE_SIZE];
        for (size_t j = 0; j < sizeof(page); j++) page[j] = 0;
        uint64_t tls_start = tp - image->tls_memsz;
        uint64_t lo = va > tls_start ? va : tls_start;
        uint64_t hi = (va + VM_PAGE_SIZE) < tp ? (va + VM_PAGE_SIZE) : tp;
        if (hi > lo && image->tls_memory) {
            size_t dst_off = (size_t)(lo - va);
            size_t src_off = (size_t)(lo - tls_start);
            size_t count = (size_t)(hi - lo);
            for (size_t j = 0; j < count; j++) page[dst_off + j] = image->tls_memory[src_off + j];
        }
        if (vm_space_map(space, va, VM_PROT_READ | VM_PROT_WRITE,
                         page, sizeof(page)) != 0) return -1;
    }
    uint64_t tcb[4] = { tp, tp + 16u, 1u, tp - image->tls_memsz };
    if (vm_space_copy_to_user(space, tp, tcb, sizeof(tcb)) != 0) return -1;
    space->fs_base = tp;
    return 0;
}

#define ELF_USER_MAX_ARGC 32
#define ELF_USER_MAX_ENVC 32
#define ELF_USER_STRING_MAX 4096u
#define ELF_AT_NULL   0u
#define ELF_AT_PAGESZ 6u
#define ELF_AT_ENTRY  9u
#define ELF_AT_EXECFN 31u

static size_t user_string_length(const char *s, size_t limit) {
    if (!s) return limit;
    size_t n = 0;
    while (n < limit && s[n]) n++;
    return n;
}

static int stack_copy_string(uint8_t *stack, size_t *cursor,
                             uint64_t stack_base, const char *source,
                             uint64_t *user_address) {
    if (!stack || !cursor || !source || !user_address) return -1;
    size_t n = user_string_length(source, ELF_USER_STRING_MAX);
    if (n == ELF_USER_STRING_MAX || n + 1u > *cursor) return -1;
    *cursor -= n + 1u;
    for (size_t i = 0; i < n; i++) stack[*cursor + i] = (uint8_t)source[i];
    stack[*cursor + n] = 0;
    *user_address = stack_base + *cursor;
    return 0;
}

static int elf_runtime_build_user_stack(vm_space_t *space,
                                        const elf_image_t *image,
                                        int argc, const char *const argv[],
                                        int envc, const char *const envp[],
                                        uint64_t *rsp_out) {
    if (!space || !image || !rsp_out || argc < 0 || envc < 0 ||
        argc > ELF_USER_MAX_ARGC || envc > ELF_USER_MAX_ENVC ||
        (argc && !argv) || (envc && !envp))
        return -1;

    const size_t stack_bytes = (size_t)VM_USER_STACK_PAGES * VM_PAGE_SIZE;
    const uint64_t stack_base = VM_USER_STACK_BASE;
    uint8_t *stack = (uint8_t *)hal_mem_try_alloc(stack_bytes);
    if (!stack) return -1;
    for (size_t i = 0; i < stack_bytes; i++) stack[i] = 0;

    uint64_t argv_user[ELF_USER_MAX_ARGC];
    uint64_t envp_user[ELF_USER_MAX_ENVC];
    size_t cursor = stack_bytes;
    int ok = 0;

    /* Strings are packed downward from the top. Pointer arrays below retain
     * the caller's original argument order. */
    for (int i = envc - 1; i >= 0; i--) {
        if (stack_copy_string(stack, &cursor, stack_base, envp[i],
                              &envp_user[i]) != 0) { ok = -1; goto done; }
    }
    for (int i = argc - 1; i >= 0; i--) {
        if (stack_copy_string(stack, &cursor, stack_base, argv[i],
                              &argv_user[i]) != 0) { ok = -1; goto done; }
    }

    /* Initial process stack:
     * argc, argv[], NULL, envp[], NULL, auxv[] (AT_PAGESZ, AT_ENTRY,
     * AT_EXECFN, AT_NULL). The final RSP is 16-byte aligned as required by
     * the x86_64 process-entry ABI. */
    const size_t aux_words = 8u;
    size_t words = 1u + (size_t)argc + 1u + (size_t)envc + 1u + aux_words;
    size_t vector_bytes = words * sizeof(uint64_t);
    if (vector_bytes > cursor) { ok = -1; goto done; }
    size_t vector_offset = (cursor - vector_bytes) & ~(size_t)0xFu;
    if (vector_offset + vector_bytes > cursor) { ok = -1; goto done; }

    uint64_t *v = (uint64_t *)(void *)(stack + vector_offset);
    size_t w = 0;
    v[w++] = (uint64_t)argc;
    for (int i = 0; i < argc; i++) v[w++] = argv_user[i];
    v[w++] = 0;
    for (int i = 0; i < envc; i++) v[w++] = envp_user[i];
    v[w++] = 0;
    v[w++] = ELF_AT_PAGESZ; v[w++] = VM_PAGE_SIZE;
    v[w++] = ELF_AT_ENTRY;  v[w++] = image->entry;
    v[w++] = ELF_AT_EXECFN; v[w++] = argc ? argv_user[0] : 0;
    v[w++] = ELF_AT_NULL;   v[w++] = 0;

    if (w != words) { ok = -1; goto done; }

    for (unsigned i = 0; i < VM_USER_STACK_PAGES; i++) {
        uint64_t va = stack_base + (uint64_t)i * VM_PAGE_SIZE;
        if (vm_space_map(space, va, VM_PROT_READ | VM_PROT_WRITE,
                         stack + (size_t)i * VM_PAGE_SIZE,
                         VM_PAGE_SIZE) != 0) {
            ok = -1;
            goto done;
        }
    }

    *rsp_out = stack_base + vector_offset;
    if ((*rsp_out & 0xFu) != 0) ok = -1;

done:
    hal_mem_free(stack);
    return ok;
}

int elf_runtime_execute_argv(const elf_image_t *image,
                             int argc, const char *const argv[],
                             int envc, const char *const envp[],
                             int *exit_status) {
    if (!image || !image->segment_count) return -1;

    vm_space_t space;
    if (vm_space_create(&space) != 0) return -1;

    if (elf_runtime_map_image(image, &space) != 0 ||
        elf_runtime_map_tls(image, &space) != 0) {
        vm_space_destroy(&space);
        return -1;
    }

    uint64_t user_rsp = 0;
    if (elf_runtime_build_user_stack(&space, image, argc, argv,
                                     envc, envp, &user_rsp) != 0) {
        vm_space_destroy(&space);
        return -1;
    }

    int rc = user_mode_run(&space, image->entry, user_rsp, exit_status);
    vm_space_destroy(&space);
    return rc;
}

int elf_runtime_execute(const elf_image_t *image, int *exit_status) {
    return elf_runtime_execute_argv(image, 0, 0, 0, 0, exit_status);
}

int elf_runtime_prepare_exec(const char *path,
                             int argc, const char *const argv[],
                             int envc, const char *const envp[],
                             vm_space_t *space,
                             uint64_t *entry_out, uint64_t *stack_out) {
    if (!path || !space || !entry_out || !stack_out) return -1;
    elf_image_t image;
    elf_load_error_t load_rc = elf_runtime_load_file(path, &image);
    if (load_rc != ELF_LOAD_OK) return -1;

    int rc = -1;
    if (vm_space_create(space) != 0) goto done;
    if (elf_runtime_map_image(&image, space) != 0 ||
        elf_runtime_map_tls(&image, space) != 0) goto fail_space;
    if (elf_runtime_build_user_stack(space, &image, argc, argv,
                                     envc, envp, stack_out) != 0)
        goto fail_space;
    *entry_out = image.entry;
    rc = 0;
    goto done;

fail_space:
    vm_space_destroy(space);
done:
    elf_runtime_unload(&image);
    return rc;
}
#endif
