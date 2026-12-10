/* kernel/elf_loader.h — проверяющий загрузчик статических ELF64 ET_EXEC.
 *
 * Первая ступень Native Runtime: загружает PT_LOAD-сегменты в выделенные
 * физические буферы и сохраняет их виртуальные адреса/права. Само отображение
 * сегментов в адресное пространство и переход на e_entry выполняются позже,
 * когда в ядре появится VM и режим пользовательских привилегий.
 */
#ifndef PROSHIVKAOS_ELF_LOADER_H
#define PROSHIVKAOS_ELF_LOADER_H

#include <stdint.h>
#include <stddef.h>

#define ELF64_MAX_SEGMENTS       16u
#define ELF64_MAX_PROGRAM_HEADERS 32u
/* Static C++ programs linked against libstdc++ are large: a minimal
 * <iostream>/<format>/<filesystem> image is already ~1.6 MiB of PT_LOAD
 * memory. Keep a comfortable margin instead of the old 2 MiB ceiling. */
#define ELF64_MAX_IMAGE_BYTES    (8u * 1024u * 1024u)
#define ELF64_MAX_TLS_BYTES      (64u * 1024u)

#define ELF64_PF_X 1u
#define ELF64_PF_W 2u
#define ELF64_PF_R 4u

typedef int (*elf_read_at_fn)(void *ctx, uint64_t offset, void *dst, size_t length);
typedef void *(*elf_alloc_fn)(size_t size);
typedef void (*elf_free_fn)(void *ptr);

typedef struct {
    void *ctx;
    uint64_t size;
    elf_read_at_fn read_at;
} elf_reader_t;

typedef struct {
    elf_alloc_fn alloc;
    elf_free_fn free;
} elf_allocator_t;

typedef struct {
    uint64_t vaddr;
    uint64_t memsz;
    uint64_t filesz;
    uint64_t align;
    uint32_t flags;
    uint32_t reserved;
    uint8_t *memory; /* staging buffer; not yet mapped at vaddr */
} elf_segment_t;

typedef struct {
    uint64_t entry;
    uint16_t machine;
    uint16_t type;
    uint16_t segment_count;
    uint16_t reserved;
    uint64_t image_bytes;
    elf_segment_t segments[ELF64_MAX_SEGMENTS];
    elf_allocator_t allocator;
    uint64_t tls_memsz;
    uint64_t tls_filesz;
    uint64_t tls_align;
    uint8_t *tls_memory;
} elf_image_t;

typedef enum {
    ELF_LOAD_OK = 0,
    ELF_LOAD_E_ARGUMENT,
    ELF_LOAD_E_IO,
    ELF_LOAD_E_FORMAT,
    ELF_LOAD_E_CLASS,
    ELF_LOAD_E_ENDIAN,
    ELF_LOAD_E_MACHINE,
    ELF_LOAD_E_TYPE,
    ELF_LOAD_E_HEADERS,
    ELF_LOAD_E_SEGMENTS,
    ELF_LOAD_E_BOUNDS,
    ELF_LOAD_E_UNSUPPORTED,
    ELF_LOAD_E_MEMORY,
    ELF_LOAD_E_ENTRY
} elf_load_error_t;

/* ELF64 little-endian static ET_EXEC. PT_INTERP/PT_DYNAMIC and relocations
 * are rejected intentionally: this stage has no dynamic linker yet. */
elf_load_error_t elf64_load(const elf_reader_t *reader,
                            const elf_allocator_t *allocator,
                            elf_image_t *out);
void elf64_unload(elf_image_t *image);
const char *elf_load_error_string(elf_load_error_t error);

#endif
