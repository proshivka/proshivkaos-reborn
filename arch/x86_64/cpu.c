/* arch/x86_64/cpu.c — инициализация x86_64 под Limine (UEFI).
 *
 * Отвечает за:
 *   - запросы протокола Limine (base revision, framebuffer, HHDM, memmap, RSDP);
 *   - собственную 64-битную GDT (вместо временной GDT загрузчика);
 *   - минимальную 64-битную IDT для перехвата исключений CPU (#PF/#GP/#DF);
 *   - реализацию hal_arch_* и hal_cpu_* для x86_64.
 */
#include <stdint.h>
#include <stddef.h>

#include "hal.h"
#include "hal_time.h"
#include "limine.h"
#include "../x86/ports.h"

void serial_init(void);
void serial_write(const char *s);
int  xhci_init(void);

/* ---- Запросы Limine ---------------------------------------------------- */
__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request fb_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_address_request exec_addr_request = {
    .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

/* ---- Геттеры данных загрузчика для драйверов arch/x86_64 --------------- */
struct limine_framebuffer *x86_64_get_framebuffer(void) {
    if (!fb_request.response || fb_request.response->framebuffer_count == 0)
        return NULL;
    return fb_request.response->framebuffers[0];
}

uint64_t x86_64_get_hhdm_offset(void) {
    if (!hhdm_request.response) return 0;
    return hhdm_request.response->offset;
}

void *x86_64_get_rsdp(void) {
    if (!rsdp_request.response) return NULL;
    return rsdp_request.response->address;
}

const struct limine_memmap_response *x86_64_get_memmap(void) {
    return memmap_request.response;
}

/* Физическая память по карте Limine. В «всего» входит вся описанная память
 * (включая зарезервированную прошивкой), в «доступно» — только usable. */
uint64_t hal_mem_phys_total(void) {
    const struct limine_memmap_response *m = memmap_request.response;
    if (!m || !m->entries) return 0;
    uint64_t total = 0;
    for (uint64_t i = 0; i < m->entry_count; i++) {
        const struct limine_memmap_entry *e = m->entries[i];
        if (e) total += e->length;
    }
    return total;
}

uint64_t hal_mem_phys_avail(void) {
    const struct limine_memmap_response *m = memmap_request.response;
    if (!m || !m->entries) return 0;
    uint64_t usable = 0;
    for (uint64_t i = 0; i < m->entry_count; i++) {
        const struct limine_memmap_entry *e = m->entries[i];
        if (e && e->type == LIMINE_MEMMAP_USABLE) usable += e->length;
    }
    return usable;
}

uint64_t x86_64_virt_to_phys(const void *v) {
    uint64_t va = (uint64_t)v;
    if (exec_addr_request.response) {
        uint64_t vbase = exec_addr_request.response->virtual_base;
        uint64_t pbase = exec_addr_request.response->physical_base;
        if (va >= vbase)
            return pbase + (va - vbase);
    }
    uint64_t hhdm = x86_64_get_hhdm_offset();
    if (hhdm && va >= hhdm)
        return va - hhdm;
    return va;
}

/* ---- Маппинг MMIO в таблицы страниц (4 KiB страницы с PWT|PCD) --------- */
#define MMIO_PT_POOL_PAGES 64
static uint8_t g_mmio_pt_pool[MMIO_PT_POOL_PAGES][4096] __attribute__((aligned(4096)));
static size_t  g_mmio_pt_used = 0;

static uint64_t *alloc_pt_page(uint64_t hhdm) {
    (void)hhdm;
    if (g_mmio_pt_used >= MMIO_PT_POOL_PAGES)
        return NULL;
    uint8_t *p = g_mmio_pt_pool[g_mmio_pt_used++];
    for (size_t i = 0; i < 4096; i++) p[i] = 0;
    return (uint64_t *)p;
}

volatile void *x86_64_map_mmio(uint64_t phys, size_t size) {
    uint64_t hhdm = x86_64_get_hhdm_offset();
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    uint64_t *pml4 = (uint64_t *)(hhdm + (cr3 & ~0xFFFULL));

    uint64_t p_start = phys & ~0xFFFULL;
    uint64_t p_end   = (phys + size + 0xFFFULL) & ~0xFFFULL;

    for (uint64_t p = p_start; p < p_end; p += 0x1000ULL) {
        uint64_t va = hhdm + p;
        size_t i4 = (va >> 39) & 0x1FF;
        size_t i3 = (va >> 30) & 0x1FF;
        size_t i2 = (va >> 21) & 0x1FF;
        size_t i1 = (va >> 12) & 0x1FF;

        uint64_t *pdpt;
        if (pml4[i4] & 1ULL) {
            pdpt = (uint64_t *)(hhdm + (pml4[i4] & 0x000FFFFFFFFFF000ULL));
        } else {
            pdpt = alloc_pt_page(hhdm);
            if (!pdpt) return NULL;
            pml4[i4] = x86_64_virt_to_phys(pdpt) | 0x03ULL;
        }

        if ((pdpt[i3] & 1ULL) && (pdpt[i3] & (1ULL << 7)))
            continue; /* уже замаплено 1 GiB huge page */

        uint64_t *pd;
        if (pdpt[i3] & 1ULL) {
            pd = (uint64_t *)(hhdm + (pdpt[i3] & 0x000FFFFFFFFFF000ULL));
        } else {
            pd = alloc_pt_page(hhdm);
            if (!pd) return NULL;
            pdpt[i3] = x86_64_virt_to_phys(pd) | 0x03ULL;
        }

        if ((pd[i2] & 1ULL) && (pd[i2] & (1ULL << 7)))
            continue; /* уже замаплено 2 MiB huge page */

        uint64_t *pt;
        if (pd[i2] & 1ULL) {
            pt = (uint64_t *)(hhdm + (pd[i2] & 0x000FFFFFFFFFF000ULL));
        } else {
            pt = alloc_pt_page(hhdm);
            if (!pt) return NULL;
            pd[i2] = x86_64_virt_to_phys(pt) | 0x03ULL;
        }

        /* Present | RW | PWT | PCD */
        pt[i1] = p | 0x1BULL;
        __asm__ volatile ("invlpg (%0)" : : "r"(va) : "memory");
    }

    return (volatile void *)(hhdm + phys);
}

/* ---- GDT, TSS and IDT for kernel + user mode ------------------------- */
struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

struct tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

_Static_assert(sizeof(struct tss64) == 104, "x86_64 TSS must be 104 bytes");

static uint64_t g_gdt[7];
static struct gdt_ptr g_gdtr;
static struct tss64 g_tss;
static uint8_t g_user_transition_stack[16384] __attribute__((aligned(16)));

static void gdt_init(void) {
    g_gdt[0] = 0x0000000000000000ULL; /* Null */
    g_gdt[1] = 0x00AF9A000000FFFFULL; /* 0x08: ring-0 64-bit code */
    g_gdt[2] = 0x00CF92000000FFFFULL; /* 0x10: ring-0 data */
    g_gdt[3] = 0x00CFF2000000FFFFULL; /* 0x18: ring-3 data, RPL=3 -> 0x1b */
    g_gdt[4] = 0x00AFFA000000FFFFULL; /* 0x20: ring-3 64-bit code, RPL=3 -> 0x23 */

    for (size_t i = 0; i < sizeof(g_tss); i++)
        ((uint8_t *)&g_tss)[i] = 0;
    g_tss.rsp0 = (uint64_t)(g_user_transition_stack + sizeof(g_user_transition_stack));
    g_tss.iomap_base = sizeof(g_tss); /* no user I/O bitmap: IN/OUT remain denied */

    uint64_t base = (uint64_t)&g_tss;
    uint64_t limit = sizeof(g_tss) - 1u;
    g_gdt[5] = (limit & 0xFFFFULL) |
               ((base & 0xFFFFFFULL) << 16) |
               (0x89ULL << 40) | /* present, DPL0, available 64-bit TSS */
               (((limit >> 16) & 0xFULL) << 48) |
               (((base >> 24) & 0xFFULL) << 56);
    g_gdt[6] = base >> 32;

    g_gdtr.limit = sizeof(g_gdt) - 1u;
    g_gdtr.base = (uint64_t)&g_gdt[0];

    __asm__ volatile (
        "lgdt %0\n\t"
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        "movw %%ax, %%ss\n\t"
        "movw $0x28, %%ax\n\t"
        "ltr %%ax\n\t"
        : : "m"(g_gdtr) : "rax", "memory");
}

struct idt_entry {
    uint16_t offset_lo;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_mid;
    uint32_t offset_hi;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry g_idt[256];
static struct idt_ptr g_idtr;

extern void (*x86_64_isr_stub_table[32])(void);
extern void x86_64_int80_entry(void);
extern void x86_64_timer_irq_entry(void);

static void idt_set_gate(int vector, uint64_t handler, uint8_t type_attr) {
    g_idt[vector].offset_lo = (uint16_t)(handler & 0xFFFFu);
    g_idt[vector].selector = 0x08;
    g_idt[vector].ist = 0;
    g_idt[vector].type_attr = type_attr;
    g_idt[vector].offset_mid = (uint16_t)((handler >> 16) & 0xFFFFu);
    g_idt[vector].offset_hi = (uint32_t)(handler >> 32);
    g_idt[vector].zero = 0;
}

static void idt_init(void) {
    for (int i = 0; i < 32; i++)
        idt_set_gate(i, (uint64_t)x86_64_isr_stub_table[i], 0x8E);

    /* Legacy PIC IRQ0 is remapped to vector 0x20. */
    idt_set_gate(0x20, (uint64_t)x86_64_timer_irq_entry, 0x8E);
    /* DPL3 interrupt gate: user programs can invoke int 0x80. */
    idt_set_gate(0x80, (uint64_t)x86_64_int80_entry, 0xEE);

    g_idtr.limit = sizeof(g_idt) - 1u;
    g_idtr.base = (uint64_t)&g_idt[0];
    __asm__ volatile ("lidt %0" : : "m"(g_idtr) : "memory");
}

/* ---- HAL-функции ------------------------------------------------------- */
const char *hal_arch_name(void)  { return "X86_64"; }
const char *hal_board_name(void) { return "UEFI PC"; }

static void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile ("cpuid"
                      : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                      : "a"(leaf), "c"(0));
}

const char *hal_cpu_name(void) {
    static char buf[52];

    uint32_t a, b, c, d;
    cpuid(0x80000000u, &a, &b, &c, &d);
    if (a < 0x80000004u)
        return "X86_64 (CPUID NEDOSTUPEN)";

    int n = 0;
    for (uint32_t leaf = 0x80000002u; leaf <= 0x80000004u; leaf++) {
        cpuid(leaf, &a, &b, &c, &d);
        uint32_t regs[4] = { a, b, c, d };
        for (int r = 0; r < 4; r++)
            for (int i = 0; i < 4; i++)
                buf[n++] = (char)((regs[r] >> (i * 8)) & 0xFF);
    }
    buf[n] = '\0';

    char *p = buf;
    while (*p == ' ') p++;
    return p;
}

void hal_debug_mark(int index, unsigned char r, unsigned char g, unsigned char b) {
    (void)index; (void)r; (void)g; (void)b;
}
void hal_debug_text(const char *s) { (void)s; }
void hal_debug_progress(void) { }
void hal_debug_boot_done(void) { }
void hal_debug_activity(int what) { (void)what; }
void hal_parallel(void (*fn)(void *arg, int part, int parts), void *arg) { fn(arg, 0, 1); }

static void pic_remap_and_enable_pit(void) {
    /* Remap both 8259 PICs away from CPU exception vectors. */
    uint8_t master = inb(0x21), slave = inb(0xA1);
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);
    (void)master; (void)slave;
    /* PIT channel 0: periodic 100 Hz tick. */
    uint16_t divisor = (uint16_t)(1193182u / 100u);
    outb(0x43, 0x36);
    outb(0x40, (uint8_t)(divisor & 0xff));
    outb(0x40, (uint8_t)(divisor >> 8));
    /* Enable IRQ0 only; mask every other legacy IRQ for now. */
    outb(0x21, 0xFE);
    outb(0xA1, 0xFF);
}

static void x86_64_enable_fpu_sse(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(((uint64_t)1u << 2) | ((uint64_t)1u << 3)); /* EM = 0, TS = 0 */
    cr0 |= ((uint64_t)1u << 1) | ((uint64_t)1u << 5); /* MP, NE */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= ((uint64_t)1u << 9) | ((uint64_t)1u << 10); /* OSFXSR, OSXMMEXCPT */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
    __asm__ volatile("fninit" ::: "memory");
}

void hal_arch_init(void *boot_info) {
    (void)boot_info;
    serial_init();
    gdt_init();
    idt_init();
    x86_64_enable_fpu_sse();

    if (!LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision)) {
        serial_write("[x86_64] Limine base revision not supported!\n");
        hal_cpu_halt();
    }

    hal_time_init();
    pic_remap_and_enable_pit();
    xhci_init();
}

void hal_cpu_halt(void) {
    for (;;) __asm__ volatile ("cli; hlt");
}
