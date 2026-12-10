/* hal/hal_mem.c — небольшой coalescing first-fit heap для ядра.
 *
 * Раньше это был bump allocator: free() ничего не делал, поэтому циклическая
 * загрузка/выгрузка ELF быстро исчерпывала 4 MiB кучи. Теперь блоки можно
 * освобождать и объединять. Это по-прежнему фиксированный heap в BSS, не VM.
 */
#include "hal.h"

#define HEAP_SIZE       (8u * 1024u * 1024u)
#define HEAP_ALIGNMENT  16u
#define BLOCK_MAGIC     0x504F534Du /* "POSM" */

typedef struct heap_block {
    size_t size;                 /* размер полезной области */
    struct heap_block *prev;
    struct heap_block *next;
    uint32_t magic;
    uint32_t free;
} heap_block_t;

#define BLOCK_HEADER_SIZE ((sizeof(heap_block_t) + (HEAP_ALIGNMENT - 1u)) & ~(size_t)(HEAP_ALIGNMENT - 1u))

static uint8_t heap[HEAP_SIZE] __attribute__((aligned(HEAP_ALIGNMENT)));
static heap_block_t *heap_first;
static size_t heap_used;
static int heap_ready;

static size_t align_up_size(size_t value) {
    if (value > (size_t)-1 - (HEAP_ALIGNMENT - 1u)) return 0;
    return (value + (HEAP_ALIGNMENT - 1u)) & ~(size_t)(HEAP_ALIGNMENT - 1u);
}

void hal_mem_init(void) {
    heap_first = (heap_block_t *)heap;
    heap_first->size = HEAP_SIZE - BLOCK_HEADER_SIZE;
    heap_first->prev = 0;
    heap_first->next = 0;
    heap_first->magic = BLOCK_MAGIC;
    heap_first->free = 1;
    heap_used = 0;
    heap_ready = 1;
}

void *hal_mem_try_alloc(size_t size) {
    if (!heap_ready) hal_mem_init();
    if (size == 0) size = 1;
    size = align_up_size(size);
    if (size == 0 || size > HEAP_SIZE - BLOCK_HEADER_SIZE) return 0;

    for (heap_block_t *block = heap_first; block; block = block->next) {
        if (block->magic != BLOCK_MAGIC) return 0;
        if (!block->free || block->size < size) continue;

        size_t remain = block->size - size;
        if (remain >= BLOCK_HEADER_SIZE + HEAP_ALIGNMENT) {
            uint8_t *new_addr = (uint8_t *)block + BLOCK_HEADER_SIZE + size;
            heap_block_t *split = (heap_block_t *)new_addr;
            split->size = remain - BLOCK_HEADER_SIZE;
            split->prev = block;
            split->next = block->next;
            split->magic = BLOCK_MAGIC;
            split->free = 1;
            if (split->next) split->next->prev = split;
            block->next = split;
            block->size = size;
        }

        block->free = 0;
        heap_used += block->size;
        return (uint8_t *)block + BLOCK_HEADER_SIZE;
    }
    return 0;
}

void *hal_mem_alloc(size_t size) {
    void *ptr = hal_mem_try_alloc(size);
    if (!ptr) hal_panic("hal_mem_alloc: out of memory");
    return ptr;
}

static void merge_with_next(heap_block_t *block) {
    heap_block_t *next = block ? block->next : 0;
    if (!next || next->magic != BLOCK_MAGIC || !next->free) return;
    block->size += BLOCK_HEADER_SIZE + next->size;
    block->next = next->next;
    if (block->next) block->next->prev = block;
    next->magic = 0;
}

void hal_mem_free(void *ptr) {
    if (!ptr || !heap_ready) return;
    uint8_t *p = (uint8_t *)ptr;
    if (p < heap + BLOCK_HEADER_SIZE || p >= heap + HEAP_SIZE) return;

    heap_block_t *block = (heap_block_t *)(p - BLOCK_HEADER_SIZE);
    if (block->magic != BLOCK_MAGIC || block->free) return;

    if (heap_used >= block->size) heap_used -= block->size;
    else heap_used = 0;
    block->free = 1;

    merge_with_next(block);
    if (block->prev && block->prev->magic == BLOCK_MAGIC && block->prev->free) {
        block = block->prev;
        merge_with_next(block);
    }
}

size_t hal_mem_used(void)  { return heap_used; }
size_t hal_mem_total(void) { return HEAP_SIZE; }
