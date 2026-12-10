#include "elf_loader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FILE_SIZE 260u
#define TEST_PH_OFF 64u
#define TEST_DATA_OFF 256u

typedef struct {
    unsigned char ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} test_ehdr_t;

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} test_phdr_t;

typedef struct {
    unsigned char bytes[TEST_FILE_SIZE];
} test_file_t;

static unsigned allocations;
static unsigned frees;

static int read_at(void *ctx, uint64_t off, void *dst, size_t len) {
    test_file_t *f = (test_file_t *)ctx;
    if (off > TEST_FILE_SIZE || len > TEST_FILE_SIZE - (size_t)off) return -1;
    memcpy(dst, f->bytes + (size_t)off, len);
    return 0;
}

static void *test_alloc(size_t size) {
    void *p = malloc(size);
    if (p) allocations++;
    return p;
}

static void test_free(void *p) {
    if (p) frees++;
    free(p);
}

static uint16_t native_machine(void) {
#if defined(__x86_64__)
    return 62;
#elif defined(__aarch64__)
    return 183;
#elif defined(__i386__)
    return 3;
#else
    return 0;
#endif
}

static void fixture_init(test_file_t *file) {
    memset(file, 0, sizeof(*file));
    test_ehdr_t eh;
    memset(&eh, 0, sizeof(eh));
    eh.ident[0] = 0x7f; eh.ident[1] = 'E'; eh.ident[2] = 'L'; eh.ident[3] = 'F';
    eh.ident[4] = 2;  /* ELFCLASS64 */
    eh.ident[5] = 1;  /* ELFDATA2LSB */
    eh.ident[6] = 1;  /* EV_CURRENT */
    eh.type = 2;      /* ET_EXEC */
    eh.machine = native_machine();
    eh.version = 1;
    eh.entry = 0x400100;
    eh.phoff = TEST_PH_OFF;
    eh.ehsize = sizeof(eh);
    eh.phentsize = sizeof(test_phdr_t);
    eh.phnum = 1;
    memcpy(file->bytes, &eh, sizeof(eh));

    test_phdr_t ph;
    memset(&ph, 0, sizeof(ph));
    ph.type = 1;      /* PT_LOAD */
    ph.flags = 5;     /* PF_R | PF_X */
    ph.offset = TEST_DATA_OFF;
    ph.vaddr = 0x400100;
    ph.filesz = 4;
    ph.memsz = 16;
    ph.align = 0x1000;
    memcpy(file->bytes + TEST_PH_OFF, &ph, sizeof(ph));
    file->bytes[TEST_DATA_OFF + 0] = 0x31;
    file->bytes[TEST_DATA_OFF + 1] = 0xC0;
    file->bytes[TEST_DATA_OFF + 2] = 0xC3;
    file->bytes[TEST_DATA_OFF + 3] = 0x90;
}

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)

int main(void) {
    test_file_t file;
    fixture_init(&file);
    elf_reader_t reader = { &file, TEST_FILE_SIZE, read_at };
    elf_allocator_t allocator = { test_alloc, test_free };
    elf_image_t image;

    allocations = frees = 0;
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_OK);
    CHECK(image.entry == 0x400100);
    CHECK(image.segment_count == 1);
    CHECK(image.image_bytes == 16);
    CHECK(image.segments[0].vaddr == 0x400100);
    CHECK(image.segments[0].filesz == 4);
    CHECK(image.segments[0].memsz == 16);
    CHECK(image.segments[0].memory[0] == 0x31);
    CHECK(image.segments[0].memory[1] == 0xC0);
    CHECK(image.segments[0].memory[2] == 0xC3);
    for (unsigned i = 4; i < 16; i++) CHECK(image.segments[0].memory[i] == 0);
    CHECK(allocations == 1 && frees == 0);
    elf64_unload(&image);
    CHECK(frees == 1 && image.segment_count == 0);

    /* PT_TLS is accepted as a separate template and zero-fills its BSS. */
    fixture_init(&file);
    test_ehdr_t *tls_eh = (test_ehdr_t *)file.bytes;
    tls_eh->phnum = 2;
    test_phdr_t tls_ph;
    memset(&tls_ph, 0, sizeof(tls_ph));
    tls_ph.type = 7; /* PT_TLS */
    tls_ph.flags = 4;
    tls_ph.offset = 240;
    tls_ph.vaddr = 0x401000;
    tls_ph.filesz = 4;
    tls_ph.memsz = 16;
    tls_ph.align = 16;
    memcpy(file.bytes + 240, "TLS!", 4);
    memcpy(file.bytes + TEST_PH_OFF + sizeof(test_phdr_t), &tls_ph, sizeof(tls_ph));
    allocations = frees = 0;
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_OK);
    CHECK(image.segment_count == 1);
    CHECK(image.tls_memsz == 16 && image.tls_filesz == 4 && image.tls_align == 16);
    CHECK(image.tls_memory != NULL);
    CHECK(memcmp(image.tls_memory, "TLS!", 4) == 0);
    for (unsigned i = 4; i < 16; i++) CHECK(image.tls_memory[i] == 0);
    CHECK(allocations == 2 && frees == 0);
    elf64_unload(&image);
    CHECK(frees == 2);

    /* Wrong architecture must be rejected before allocating any memory. */
    fixture_init(&file);
    ((test_ehdr_t *)file.bytes)->machine = (uint16_t)(native_machine() == 62 ? 183 : 62);
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_E_MACHINE);
    CHECK(allocations == 2 && frees == 2);

    /* An entry outside executable PT_LOAD is not runnable. */
    fixture_init(&file);
    ((test_ehdr_t *)file.bytes)->entry = 0x500000;
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_E_ENTRY);

    /* PT_INTERP requires a dynamic linker, which is intentionally absent. */
    fixture_init(&file);
    ((test_phdr_t *)(file.bytes + TEST_PH_OFF))->type = 3;
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_E_UNSUPPORTED);

    /* Segment extending beyond EOF is rejected. */
    fixture_init(&file);
    ((test_phdr_t *)(file.bytes + TEST_PH_OFF))->offset = TEST_FILE_SIZE - 2;
    ((test_phdr_t *)(file.bytes + TEST_PH_OFF))->filesz = 8;
    ((test_phdr_t *)(file.bytes + TEST_PH_OFF))->memsz = 8;
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_E_BOUNDS);

    /* W+X is rejected by the initial loader policy. */
    fixture_init(&file);
    ((test_phdr_t *)(file.bytes + TEST_PH_OFF))->flags = 7;
    CHECK(elf64_load(&reader, &allocator, &image) == ELF_LOAD_E_SEGMENTS);

    puts("ELF64 loader tests: ALL OK");
    return 0;
}
