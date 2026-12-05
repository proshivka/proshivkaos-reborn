/* x86_64 VMP/PAS: 4-level paging, 4 KiB pages, private user half.
 * Kernel half (PML4[256..511]) is shared from the boot address space.
 * The resulting address spaces are consumed by the Ring 3 ELF runtime.
 */
#include <stdint.h>
#include <stddef.h>
#include "../../kernel/vm.h"

/* 64 MiB early page-frame pool: a static C++ image plus its heap, stack and
 * fork copies no longer fits the original 32 MiB budget. */
#define VM_POOL_PAGES 16384u
#define PTE_P   (1ULL << 0)
#define PTE_RW  (1ULL << 1)
#define PTE_US  (1ULL << 2)
#define PTE_NX  (1ULL << 63)
#define PTE_ADDR 0x000FFFFFFFFFF000ULL
#define EFER_MSR 0xC0000080u
#define EFER_NXE (1ULL << 11)

extern uint64_t x86_64_virt_to_phys(const void *v);
extern uint64_t x86_64_get_hhdm_offset(void);

static uint8_t g_page_pool[VM_POOL_PAGES][VM_PAGE_SIZE] __attribute__((aligned(VM_PAGE_SIZE)));
static uint8_t g_page_used[VM_POOL_PAGES];
static uint16_t g_page_refs[VM_POOL_PAGES];
static int g_nx_ready;
static uint64_t g_kernel_cr3;
static vm_space_t *g_active_space;

static uint64_t read_cr3(void) { uint64_t v; __asm__ volatile("mov %%cr3,%0":"=r"(v)); return v; }
static void write_cr3(uint64_t v) { __asm__ volatile("mov %0,%%cr3"::"r"(v):"memory"); }
static void invlpg(uint64_t v) { __asm__ volatile("invlpg (%0)"::"r"(v):"memory"); }
static uint64_t rdmsr(uint32_t msr) { uint32_t lo,hi; __asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(msr)); return ((uint64_t)hi<<32)|lo; }
static void wrmsr(uint32_t msr,uint64_t v) { __asm__ volatile("wrmsr"::"c"(msr),"a"((uint32_t)v),"d"((uint32_t)(v>>32))); }

static void *page_alloc(void) {
    for (unsigned i=0;i<VM_POOL_PAGES;i++) if (!g_page_used[i]) {
        g_page_used[i]=1; g_page_refs[i]=1;
        for (size_t j=0;j<VM_PAGE_SIZE;j++) g_page_pool[i][j]=0;
        return g_page_pool[i];
    }
    return NULL;
}
static int page_index(const void *p, unsigned *idx) {
    uintptr_t a=(uintptr_t)p, b=(uintptr_t)&g_page_pool[0][0];
    if (!p || a<b || a>=b+sizeof(g_page_pool) || ((a-b)%VM_PAGE_SIZE)) return -1;
    *idx=(unsigned)((a-b)/VM_PAGE_SIZE); return 0;
}
static void page_get(void *p) { unsigned i; if (!page_index(p,&i) && g_page_refs[i] && g_page_refs[i]!=UINT16_MAX) ++g_page_refs[i]; }
static void page_free(void *p) {
    unsigned i; if (page_index(p,&i) || !g_page_refs[i]) return;
    if (--g_page_refs[i]==0) g_page_used[i]=0;
}
static uint64_t *phys_table(uint64_t phys) {
    uint64_t h=x86_64_get_hhdm_offset();
    return h ? (uint64_t *)(uintptr_t)(h+(phys&PTE_ADDR)) : NULL;
}
static int remember_table(vm_space_t *s, void *p) {
    if (s->table_count>=VM_MAX_TABLE_PAGES) return -1;
    s->table_pages[s->table_count++]=p; return 0;
}
static uint64_t *new_table(vm_space_t *s) {
    void *p=page_alloc(); if (!p) return NULL;
    if (remember_table(s,p)) { page_free(p); return NULL; }
    return (uint64_t *)p;
}

int vm_arch_supported(void) { return 1; }

int vm_space_create(vm_space_t *s) {
    if (!s) return -1;
    for (size_t i=0;i<sizeof(*s);i++) ((uint8_t *)s)[i]=0;
    if (!g_nx_ready) {
        uint32_t a=0x80000001u,b=0,c=0,d=0;
        __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(a),"c"(0));
        if (d & (1u<<20)) { uint64_t efer=rdmsr(EFER_MSR); wrmsr(EFER_MSR,efer|EFER_NXE); }
        g_nx_ready=(d & (1u<<20)) ? 1 : -1;
    }
    uint64_t h=x86_64_get_hhdm_offset();
    if (!h) return -1;
    uint64_t cr3=read_cr3()&PTE_ADDR;
    if (!g_kernel_cr3) g_kernel_cr3=cr3;
    uint64_t *current=phys_table(cr3);
    if (!current) return -1;
    s->root=new_table(s);
    if (!s->root) return -1;
    /* Preserve kernel mappings and HHDM. User half starts empty. */
    for (unsigned i=256;i<512;i++) s->root[i]=current[i];
    s->valid=1;
    return 0;
}

static int map_page(vm_space_t *s,uint64_t va,uint64_t pa,uint32_t prot) {
    unsigned i4=(va>>39)&511, i3=(va>>30)&511, i2=(va>>21)&511, i1=(va>>12)&511;
    uint64_t *table=s->root;
    unsigned idx[3]={i4,i3,i2};
    for (unsigned level=0;level<3;level++) {
        uint64_t e=table[idx[level]];
        if (!(e&PTE_P)) {
            uint64_t *n=new_table(s); if (!n) return -1;
            table[idx[level]]=x86_64_virt_to_phys(n)|PTE_P|PTE_RW|PTE_US;
            table=n;
        } else {
            if (!(e&PTE_US)) return -1;
            table=phys_table(e);
            if (!table) return -1;
        }
    }
    if (table[i1]&PTE_P) return -1;
    uint64_t flags=PTE_P|PTE_US;
    if (prot&VM_PROT_WRITE) flags|=PTE_RW;
    if (!(prot&VM_PROT_EXEC) && g_nx_ready==1) flags|=PTE_NX;
    table[i1]=(pa&PTE_ADDR)|flags;
    return 0;
}

int vm_space_map(vm_space_t *s,uint64_t va,uint32_t prot,const void *data,size_t len) {
    if (!s||!s->valid||!s->root||(prot&~7u)||len>VM_PAGE_SIZE||
        (va&(VM_PAGE_SIZE-1))||va<VM_USER_BASE||va>VM_USER_TOP||
        s->user_count>=VM_MAX_USER_PAGES) return -1;
    void *frame=page_alloc(); if (!frame) return -1;
    if (data&&len) { const uint8_t *d=data; uint8_t *o=frame; for(size_t i=0;i<len;i++) o[i]=d[i]; }
    uint64_t pa=x86_64_virt_to_phys(frame);
    if (map_page(s,va,pa,prot)) { page_free(frame); return -1; }
    unsigned n=s->user_count++;
    s->user_pages[n]=frame; s->user_vaddr[n]=va; s->user_prot[n]=(uint8_t)prot; s->user_shared[n]=0; s->user_cow[n]=0;
    if (s->active) invlpg(va);
    return 0;
}

int vm_space_map_shared(vm_space_t *s,uint64_t va,uint32_t prot) {
    if (vm_space_map(s,va,prot,NULL,0)!=0) return -1;
    for (unsigned i=0;i<s->user_count;i++) if (s->user_vaddr[i]==va) { s->user_shared[i]=1; return 0; }
    return -1;
}

int vm_space_translate(const vm_space_t *s,uint64_t va,uint64_t *out) {
    if (!s||!s->valid||!out||va<VM_USER_BASE||va>VM_USER_TOP) return -1;
    uint64_t *t=s->root;
    unsigned ix[4]={(unsigned)((va>>39)&511),(unsigned)((va>>30)&511),(unsigned)((va>>21)&511),(unsigned)((va>>12)&511)};
    for(unsigned l=0;l<3;l++){ uint64_t e=t[ix[l]]; if(!(e&PTE_P)||!(e&PTE_US))return -1; t=phys_table(e); if(!t)return -1; }
    uint64_t e=t[ix[3]]; if(!(e&PTE_P)||!(e&PTE_US))return -1;
    *out=(e&PTE_ADDR)|(va&(VM_PAGE_SIZE-1)); return 0;
}

int vm_space_unmap(vm_space_t *s,uint64_t va) {
    if(!s||!s->valid||(va&(VM_PAGE_SIZE-1)))return -1;
    for(unsigned i=0;i<s->user_count;i++) if(s->user_vaddr[i]==va) {
        uint64_t *t=s->root; unsigned ix[4]={(unsigned)((va>>39)&511),(unsigned)((va>>30)&511),(unsigned)((va>>21)&511),(unsigned)((va>>12)&511)};
        for(unsigned l=0;l<3;l++){uint64_t e=t[ix[l]];if(!(e&PTE_P))return -1;t=phys_table(e);if(!t)return -1;}
        t[ix[3]]=0; page_free(s->user_pages[i]);
        for(unsigned j=i+1;j<s->user_count;j++){s->user_pages[j-1]=s->user_pages[j];s->user_vaddr[j-1]=s->user_vaddr[j];s->user_prot[j-1]=s->user_prot[j];s->user_shared[j-1]=s->user_shared[j];s->user_cow[j-1]=s->user_cow[j];}
        s->user_count--; if(s->active)invlpg(va); return 0;
    }
    return -1;
}

int vm_space_protect(vm_space_t *s,uint64_t va,uint32_t prot) {
    if (!s || !s->valid || (prot & ~7u) ||
        (va & (VM_PAGE_SIZE - 1u))) return -1;
    int owned = 0;
    for (unsigned i = 0; i < s->user_count; i++)
        if (s->user_vaddr[i] == va) { owned = 1; break; }
    if (!owned) return -1;
    uint64_t *table = s->root;
    unsigned ix[4] = {(unsigned)((va >> 39) & 511u),
                      (unsigned)((va >> 30) & 511u),
                      (unsigned)((va >> 21) & 511u),
                      (unsigned)((va >> 12) & 511u)};
    for (unsigned level = 0; level < 3; level++) {
        uint64_t e = table[ix[level]];
        if (!(e & PTE_P) || !(e & PTE_US)) return -1;
        table = phys_table(e);
        if (!table) return -1;
    }
    uint64_t *leaf = &table[ix[3]];
    if (!(*leaf & PTE_P) || !(*leaf & PTE_US)) return -1;
    uint64_t flags = *leaf & (PTE_ADDR | PTE_P | PTE_US);
    int cow = 0;
    for (unsigned i=0;i<s->user_count;i++) if (s->user_vaddr[i]==va) { cow=s->user_cow[i] && !s->user_shared[i]; break; }
    if ((prot & VM_PROT_WRITE) && !cow) flags |= PTE_RW;
    if (!(prot & VM_PROT_EXEC) && g_nx_ready == 1) flags |= PTE_NX;
    *leaf = flags;
    for (unsigned i=0;i<s->user_count;i++) if (s->user_vaddr[i]==va) { s->user_prot[i]=(uint8_t)prot; break; }
    if (s->active) invlpg(va);
    return 0;
}

int vm_space_get_prot(const vm_space_t *s,uint64_t va,uint32_t *out) {
    if (!s || !out || (va & (VM_PAGE_SIZE-1u))) return -1;
    for (unsigned i=0;i<s->user_count;i++) if (s->user_vaddr[i]==va) { *out=s->user_prot[i]; return 0; }
    return -1;
}

int vm_space_handle_cow_fault(vm_space_t *s,uint64_t va,uint64_t error) {
    if (!s || !(error & 2u) || !(error & 1u) || (va & ~(uint64_t)(VM_PAGE_SIZE-1u))) return -1;
    for (unsigned i=0;i<s->user_count;i++) if (s->user_vaddr[i]==va && s->user_cow[i] && !s->user_shared[i]) {
        void *old=s->user_pages[i]; unsigned old_index;
        if (page_index(old,&old_index) != 0 || !g_page_refs[old_index]) return -1;
        uint64_t *pt=s->root; unsigned ix[4]={(unsigned)((va>>39)&511u),(unsigned)((va>>30)&511u),(unsigned)((va>>21)&511u),(unsigned)((va>>12)&511u)};
        for(unsigned l=0;l<3;l++){uint64_t e=pt[ix[l]];if(!(e&PTE_P))return -1;pt=phys_table(e);if(!pt)return -1;}
        if (g_page_refs[old_index] == 1) {
            uint64_t flags=pt[ix[3]]|PTE_RW; pt[ix[3]]=flags; s->user_cow[i]=0;
        } else {
            void *fresh=page_alloc(); if (!fresh) return -1;
            uint8_t *d=fresh, *src=old; for (size_t j=0;j<VM_PAGE_SIZE;j++) d[j]=src[j];
            uint64_t flags=PTE_P|PTE_US; if(s->user_prot[i]&VM_PROT_WRITE)flags|=PTE_RW; if(!(s->user_prot[i]&VM_PROT_EXEC)&&g_nx_ready==1)flags|=PTE_NX;
            pt[ix[3]]=x86_64_virt_to_phys(fresh)|flags; s->user_pages[i]=fresh; s->user_cow[i]=0; page_free(old);
        }
        if (s->active) invlpg(va);
        return 0;
    }
    return -1;
}

int vm_space_activate(vm_space_t *s) {
    if(!s||!s->valid||!s->root)return -1;
    uint64_t pa=x86_64_virt_to_phys(s->root);
    if(pa&0xFFF)return -1;
    if (!g_kernel_cr3) g_kernel_cr3=read_cr3()&PTE_ADDR;
    if (g_active_space && g_active_space!=s) g_active_space->active=0;
    s->previous_cr3=read_cr3()&PTE_ADDR;
    write_cr3(pa); s->active=1; g_active_space=s; return 0;
}
int vm_space_deactivate(void) {
    if (!g_active_space) return -1;
    write_cr3(g_kernel_cr3);
    g_active_space->active=0; g_active_space=NULL; return 0;
}

int vm_space_clone(const vm_space_t *source, vm_space_t *destination) {
    if (!source || !source->valid || !destination || source == destination)
        return -1;
    if (vm_space_create(destination) != 0) return -1;
    for (unsigned i = 0; i < source->user_count; ++i) {
        uint64_t va = source->user_vaddr[i];
        uint64_t *table = source->root;
        unsigned ix[4] = {(unsigned)((va >> 39) & 511u),
                          (unsigned)((va >> 30) & 511u),
                          (unsigned)((va >> 21) & 511u),
                          (unsigned)((va >> 12) & 511u)};
        for (unsigned level = 0; level < 3; ++level) {
            uint64_t e = table[ix[level]];
            if (!(e & PTE_P) || !(e & PTE_US)) goto fail;
            table = phys_table(e);
            if (!table) goto fail;
        }
        uint64_t leaf = table[ix[3]];
        if (!(leaf & PTE_P) || !(leaf & PTE_US)) goto fail;
        uint32_t prot = source->user_prot[i];
        if (destination->user_count >= VM_MAX_USER_PAGES) goto fail;
        void *frame = source->user_pages[i];
        page_get(frame);
        if (map_page(destination, va, x86_64_virt_to_phys(frame),
                     source->user_shared[i] ? prot : (prot & ~VM_PROT_WRITE)) != 0) { page_free(frame); goto fail; }
        unsigned di = destination->user_count++;
        destination->user_pages[di] = frame; destination->user_vaddr[di] = va;
        destination->user_prot[di] = (uint8_t)prot;
        destination->user_shared[di] = source->user_shared[i];
        destination->user_cow[di] = source->user_shared[i] ? 0 : ((prot & VM_PROT_WRITE) ? 1 : 0);
        if (!source->user_shared[i] && (prot & VM_PROT_WRITE)) {
            uint64_t *pt = source->root;
            for (unsigned l=0;l<3;l++) pt=phys_table(pt[ix[l]]);
            pt[ix[3]] &= ~PTE_RW;
            ((vm_space_t *)source)->user_cow[i] = 1;
            if (source->active) invlpg(va);
        }
    }
    destination->fs_base = source->fs_base;
    return 0;
fail:
    vm_space_destroy(destination);
    return -1;
}

void vm_space_destroy(vm_space_t *s) {
    if(!s||!s->valid)return;
    if(s->active) return; /* never free the currently loaded page tables */
    for(unsigned i=0;i<s->user_count;i++) page_free(s->user_pages[i]);
    for(unsigned i=0;i<s->table_count;i++) page_free(s->table_pages[i]);
    for(size_t i=0;i<sizeof(*s);i++)((uint8_t *)s)[i]=0;
}


/* Resolve a user virtual address to its leaf entry. User accesses are always
 * performed through the HHDM, never by dereferencing a CPL3 virtual pointer
 * while the kernel is active. */
static int user_leaf_entry(const vm_space_t *s, uint64_t va,
                           int require_write, uint64_t *leaf_out) {
    if (!s || !s->valid || !s->root || !leaf_out ||
        va < VM_USER_BASE || va > VM_USER_TOP)
        return -1;

    uint64_t *table = s->root;
    unsigned ix[4] = {
        (unsigned)((va >> 39) & 511u),
        (unsigned)((va >> 30) & 511u),
        (unsigned)((va >> 21) & 511u),
        (unsigned)((va >> 12) & 511u)
    };
    for (unsigned level = 0; level < 3; level++) {
        uint64_t e = table[ix[level]];
        if (!(e & PTE_P) || !(e & PTE_US)) return -1;
        table = phys_table(e);
        if (!table) return -1;
    }
    uint64_t leaf = table[ix[3]];
    if (!(leaf & PTE_P) || !(leaf & PTE_US) ||
        (require_write && !(leaf & PTE_RW)))
        return -1;
    *leaf_out = leaf;
    return 0;
}

int vm_space_copy_from_user(const vm_space_t *s, uint64_t src,
                            void *dst, size_t length) {
    if (length == 0) return 0;
    if (!dst || src < VM_USER_BASE || src > VM_USER_TOP ||
        (uint64_t)(length - 1u) > VM_USER_TOP - src)
        return -1;
    uint64_t hhdm = x86_64_get_hhdm_offset();
    if (!hhdm) return -1;

    uint8_t *out = (uint8_t *)dst;
    size_t done = 0;
    while (done < length) {
        uint64_t va = src + done;
        size_t page_offset = (size_t)(va & (VM_PAGE_SIZE - 1u));
        size_t chunk = VM_PAGE_SIZE - page_offset;
        if (chunk > length - done) chunk = length - done;
        uint64_t leaf;
        if (user_leaf_entry(s, va, 0, &leaf) != 0) return -1;
        uint64_t physical = (leaf & PTE_ADDR) + page_offset;
        const volatile uint8_t *in =
            (const volatile uint8_t *)(uintptr_t)(hhdm + physical);
        for (size_t i = 0; i < chunk; i++) out[done + i] = in[i];
        done += chunk;
    }
    return 0;
}

int vm_space_copy_to_user(const vm_space_t *s, uint64_t dst,
                          const void *src, size_t length) {
    if (length == 0) return 0;
    if (!src || dst < VM_USER_BASE || dst > VM_USER_TOP ||
        (uint64_t)(length - 1u) > VM_USER_TOP - dst)
        return -1;
    uint64_t hhdm = x86_64_get_hhdm_offset();
    if (!hhdm) return -1;

    const uint8_t *in = (const uint8_t *)src;
    size_t done = 0;
    while (done < length) {
        uint64_t va = dst + done;
        size_t page_offset = (size_t)(va & (VM_PAGE_SIZE - 1u));
        size_t chunk = VM_PAGE_SIZE - page_offset;
        if (chunk > length - done) chunk = length - done;
        uint64_t leaf;
        if (user_leaf_entry(s, va, 1, &leaf) != 0) {
            if (vm_space_handle_cow_fault((vm_space_t *)s, va & ~(uint64_t)(VM_PAGE_SIZE-1u), 3u) != 0 ||
                user_leaf_entry(s, va, 1, &leaf) != 0) return -1;
        }
        uint64_t physical = (leaf & PTE_ADDR) + page_offset;
        volatile uint8_t *out =
            (volatile uint8_t *)(uintptr_t)(hhdm + physical);
        for (size_t i = 0; i < chunk; i++) out[i] = in[done + i];
        done += chunk;
    }
    return 0;
}
