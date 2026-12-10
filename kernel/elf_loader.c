/* kernel/elf_loader.c — безопасная первичная загрузка ELF64 PT_LOAD. */
#include "elf_loader.h"

#define EI_NIDENT 16
#define EI_CLASS 4
#define EI_DATA 5
#define EI_VERSION 6
#define ELFCLASS64 2
#define ELFDATA2LSB 1
#define EV_CURRENT 1
#define ET_EXEC 2
#define EM_X86_64 62
#define EM_AARCH64 183
#define PT_NULL 0
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_GNU_STACK 0x6474e551u
#define PT_TLS 7
#define PF_X 1u
#define PF_W 2u
#define PF_R 4u

#if defined(__x86_64__)
#define ELF_NATIVE_MACHINE EM_X86_64
#elif defined(__aarch64__)
#define ELF_NATIVE_MACHINE EM_AARCH64
#elif defined(__i386__)
#define ELF_NATIVE_MACHINE 0 /* ELF64 loader нельзя использовать на i386 */
#else
#define ELF_NATIVE_MACHINE 0
#endif

typedef struct {
    unsigned char ident[EI_NIDENT];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} elf64_ehdr_t;

_Static_assert(sizeof(elf64_ehdr_t) == 64, "ELF64 header layout mismatch");

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} elf64_phdr_t;

_Static_assert(sizeof(elf64_phdr_t) == 56, "ELF64 program header layout mismatch");

static int u64_add_overflow(uint64_t a, uint64_t b, uint64_t *out) {
    *out = a + b;
    return *out < a;
}

static int range_inside(uint64_t offset, uint64_t length, uint64_t total) {
    uint64_t end;
    return !u64_add_overflow(offset, length, &end) && end <= total;
}

static int is_power_of_two_u64(uint64_t v) {
    return v && ((v & (v - 1u)) == 0);
}

static void bytes_zero(void *ptr, size_t n) {
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0; i < n; i++) p[i] = 0;
}

static int ranges_overlap(uint64_t a, uint64_t asz, uint64_t b, uint64_t bsz) {
    uint64_t ae, be;
    if (u64_add_overflow(a, asz, &ae) || u64_add_overflow(b, bsz, &be)) return 1;
    return a < be && b < ae;
}

static void release_segments(elf_image_t *image) {
    if (!image) return;
    for (uint16_t i = 0; i < image->segment_count; i++) {
        if (image->segments[i].memory && image->allocator.free)
            image->allocator.free(image->segments[i].memory);
        image->segments[i].memory = 0;
    }
    image->segment_count = 0;
    if (image->tls_memory && image->allocator.free) image->allocator.free(image->tls_memory);
    image->tls_memory = 0;
    image->tls_memsz = image->tls_filesz = image->tls_align = 0;
    image->image_bytes = 0;
    image->entry = 0;
}

void elf64_unload(elf_image_t *image) {
    if (!image) return;
    release_segments(image);
    image->machine = 0;
    image->type = 0;
    image->allocator.alloc = 0;
    image->allocator.free = 0;
}

elf_load_error_t elf64_load(const elf_reader_t *reader,
                            const elf_allocator_t *allocator,
                            elf_image_t *out) {
    if (!reader || !reader->read_at || !allocator || !allocator->alloc ||
        !allocator->free || !out)
        return ELF_LOAD_E_ARGUMENT;

    bytes_zero(out, sizeof(*out));
    out->allocator = *allocator;

    elf64_ehdr_t eh;
    if (reader->size < sizeof(eh)) return ELF_LOAD_E_FORMAT;
    if (reader->read_at(reader->ctx, 0, &eh, sizeof(eh)) != 0)
        return ELF_LOAD_E_IO;

    if (eh.ident[0] != 0x7f || eh.ident[1] != 'E' ||
        eh.ident[2] != 'L' || eh.ident[3] != 'F')
        return ELF_LOAD_E_FORMAT;
    if (eh.ident[EI_CLASS] != ELFCLASS64) return ELF_LOAD_E_CLASS;
    if (eh.ident[EI_DATA] != ELFDATA2LSB) return ELF_LOAD_E_ENDIAN;
    if (eh.ident[EI_VERSION] != EV_CURRENT || eh.version != EV_CURRENT ||
        eh.ehsize != sizeof(elf64_ehdr_t))
        return ELF_LOAD_E_FORMAT;
    if (ELF_NATIVE_MACHINE == 0 || eh.machine != ELF_NATIVE_MACHINE)
        return ELF_LOAD_E_MACHINE;
    if (eh.type != ET_EXEC) return ELF_LOAD_E_TYPE;
    if (eh.phentsize != sizeof(elf64_phdr_t) || eh.phnum == 0 ||
        eh.phnum > ELF64_MAX_PROGRAM_HEADERS)
        return ELF_LOAD_E_HEADERS;

    uint64_t ph_bytes = (uint64_t)eh.phnum * sizeof(elf64_phdr_t);
    if (!range_inside(eh.phoff, ph_bytes, reader->size))
        return ELF_LOAD_E_BOUNDS;

    elf64_phdr_t phdrs[ELF64_MAX_PROGRAM_HEADERS];
    if (reader->read_at(reader->ctx, eh.phoff, phdrs,
                        (size_t)ph_bytes) != 0)
        return ELF_LOAD_E_IO;

    uint64_t total_mem = 0;
    uint16_t load_count = 0;
    const elf64_phdr_t *tls_phdr = 0;
    int entry_is_executable = 0;

    /* Сначала проверяем всю таблицу, не выделяя память. */
    for (uint16_t i = 0; i < eh.phnum; i++) {
        const elf64_phdr_t *p = &phdrs[i];
        if (p->type == PT_INTERP || p->type == PT_DYNAMIC)
            return ELF_LOAD_E_UNSUPPORTED;
        if (p->type == PT_TLS) {
            if (tls_phdr || p->filesz > p->memsz || p->memsz > ELF64_MAX_TLS_BYTES ||
                !range_inside(p->offset, p->filesz, reader->size) ||
                (p->align > 1 && (!is_power_of_two_u64(p->align) ||
                 (p->vaddr % p->align) != (p->offset % p->align))))
                return ELF_LOAD_E_SEGMENTS;
            tls_phdr = p;
            continue;
        }
        if (p->type != PT_LOAD) continue;
        if (p->memsz == 0 || p->filesz > p->memsz)
            return ELF_LOAD_E_SEGMENTS;
        if (!range_inside(p->offset, p->filesz, reader->size))
            return ELF_LOAD_E_BOUNDS;
        if ((p->flags & PF_R) == 0 || ((p->flags & (PF_W | PF_X)) == (PF_W | PF_X)))
            return ELF_LOAD_E_SEGMENTS;
        if (p->align > 1) {
            if (!is_power_of_two_u64(p->align) ||
                (p->vaddr % p->align) != (p->offset % p->align))
                return ELF_LOAD_E_SEGMENTS;
        }
        uint64_t end;
        if (u64_add_overflow(p->vaddr, p->memsz, &end))
            return ELF_LOAD_E_BOUNDS;
        (void)end;
        if (p->memsz > ELF64_MAX_IMAGE_BYTES - total_mem)
            return ELF_LOAD_E_MEMORY;
        total_mem += p->memsz;
        load_count++;
        if (load_count > ELF64_MAX_SEGMENTS) return ELF_LOAD_E_SEGMENTS;
        if ((p->flags & PF_X) && eh.entry >= p->vaddr && eh.entry < end)
            entry_is_executable = 1;

        for (uint16_t j = 0; j < i; j++) {
            const elf64_phdr_t *q = &phdrs[j];
            if (q->type == PT_LOAD && ranges_overlap(p->vaddr, p->memsz,
                                                     q->vaddr, q->memsz))
                return ELF_LOAD_E_SEGMENTS;
        }
    }

    if (load_count == 0) return ELF_LOAD_E_SEGMENTS;
    if (!entry_is_executable) return ELF_LOAD_E_ENTRY;

    /* PT_TLS is a template, not a directly mapped load segment. Keep a
     * zero-filled copy for the runtime to instantiate in each address space. */
    if (tls_phdr) {
        out->tls_memsz = tls_phdr->memsz;
        out->tls_filesz = tls_phdr->filesz;
        out->tls_align = tls_phdr->align > 1 ? tls_phdr->align : 1;
        if (out->tls_memsz) {
            out->tls_memory = (uint8_t *)allocator->alloc((size_t)out->tls_memsz);
            if (!out->tls_memory) { release_segments(out); return ELF_LOAD_E_MEMORY; }
            bytes_zero(out->tls_memory, (size_t)out->tls_memsz);
            if (out->tls_filesz && reader->read_at(reader->ctx, tls_phdr->offset,
                    out->tls_memory, (size_t)out->tls_filesz) != 0) {
                release_segments(out); return ELF_LOAD_E_IO;
            }
        }
    }

    /* Вторая фаза: выделяем, обнуляем BSS и потоково читаем содержимое. */
    out->entry = eh.entry;
    out->machine = eh.machine;
    out->type = eh.type;
    out->image_bytes = total_mem;

    for (uint16_t i = 0; i < eh.phnum; i++) {
        const elf64_phdr_t *p = &phdrs[i];
        if (p->type != PT_LOAD) continue;

        uint8_t *memory = (uint8_t *)allocator->alloc((size_t)p->memsz);
        if (!memory) {
            release_segments(out);
            out->allocator.alloc = 0;
            out->allocator.free = 0;
            return ELF_LOAD_E_MEMORY;
        }
        bytes_zero(memory, (size_t)p->memsz);

        if (p->filesz && reader->read_at(reader->ctx, p->offset,
                                         memory, (size_t)p->filesz) != 0) {
            allocator->free(memory);
            release_segments(out);
            out->allocator.alloc = 0;
            out->allocator.free = 0;
            return ELF_LOAD_E_IO;
        }

        elf_segment_t *s = &out->segments[out->segment_count++];
        s->vaddr = p->vaddr;
        s->memsz = p->memsz;
        s->filesz = p->filesz;
        s->align = p->align;
        s->flags = p->flags;
        s->memory = memory;
    }

    return ELF_LOAD_OK;
}

const char *elf_load_error_string(elf_load_error_t error) {
    switch (error) {
        case ELF_LOAD_OK: return "ok";
        case ELF_LOAD_E_ARGUMENT: return "invalid loader arguments";
        case ELF_LOAD_E_IO: return "file read failed";
        case ELF_LOAD_E_FORMAT: return "invalid ELF header";
        case ELF_LOAD_E_CLASS: return "only ELF64 is supported";
        case ELF_LOAD_E_ENDIAN: return "only little-endian ELF is supported";
        case ELF_LOAD_E_MACHINE: return "ELF machine does not match this CPU";
        case ELF_LOAD_E_TYPE: return "only static ET_EXEC images are supported";
        case ELF_LOAD_E_HEADERS: return "invalid program header table";
        case ELF_LOAD_E_SEGMENTS: return "invalid or unsupported PT_LOAD segment";
        case ELF_LOAD_E_BOUNDS: return "ELF offset/address is out of bounds";
        case ELF_LOAD_E_UNSUPPORTED: return "dynamic ELF is not supported yet";
        case ELF_LOAD_E_MEMORY: return "ELF image exceeds memory limit or allocation failed";
        case ELF_LOAD_E_ENTRY: return "entry point is not inside an executable segment";
        default: return "unknown ELF loader error";
    }
}
