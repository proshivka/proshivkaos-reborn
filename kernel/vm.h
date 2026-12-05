#ifndef PROSHIVKAOS_VM_H
#define PROSHIVKAOS_VM_H
#include <stdint.h>
#include <stddef.h>

#define VM_PAGE_SIZE 4096u
#define VM_USER_BASE 0x0000000000400000ULL
#define VM_USER_TOP  0x00007FFFFFFFF000ULL
#define VM_USER_STACK_TOP 0x00007FFFFFFFE000ULL
#define VM_USER_STACK_PAGES 8u
#define VM_USER_STACK_BASE (VM_USER_STACK_TOP - (uint64_t)VM_USER_STACK_PAGES * VM_PAGE_SIZE)
#define VM_USER_STACK_GUARD_BASE (VM_USER_STACK_BASE - VM_PAGE_SIZE)
#define VM_PROT_READ  0x01u
#define VM_PROT_WRITE 0x02u
#define VM_PROT_EXEC  0x04u
#define VM_MAX_USER_PAGES 2048u
#define VM_MAX_TABLE_PAGES 256u

typedef struct vm_space {
    uint64_t *root;                 /* kernel virtual pointer to PML4 */
    void *user_pages[VM_MAX_USER_PAGES];
    uint64_t user_vaddr[VM_MAX_USER_PAGES];
    uint8_t user_prot[VM_MAX_USER_PAGES];
    uint8_t user_shared[VM_MAX_USER_PAGES];
    uint8_t user_cow[VM_MAX_USER_PAGES];
    uint16_t user_count;
    void *table_pages[VM_MAX_TABLE_PAGES];
    uint16_t table_count;
    uint64_t previous_cr3;
    uint8_t active;
    uint8_t valid;
    uint64_t fs_base; /* x86_64 user thread pointer (FS.base) */
} vm_space_t;

/* Available only on x86_64 in this stage. Other architectures return -1. */
int vm_arch_supported(void);
int vm_space_create(vm_space_t *space);
int vm_space_map(vm_space_t *space, uint64_t vaddr, uint32_t prot,
                 const void *initial_data, size_t data_len);
int vm_space_map_shared(vm_space_t *space, uint64_t vaddr, uint32_t prot);
int vm_space_handle_cow_fault(vm_space_t *space, uint64_t vaddr, uint64_t error_code);
int vm_space_unmap(vm_space_t *space, uint64_t vaddr);
int vm_space_protect(vm_space_t *space, uint64_t vaddr, uint32_t prot);
int vm_space_get_prot(const vm_space_t *space, uint64_t vaddr, uint32_t *prot_out);
int vm_space_activate(vm_space_t *space);
int vm_space_deactivate(void);
void vm_space_destroy(vm_space_t *space);
int vm_space_clone(const vm_space_t *source, vm_space_t *destination);
int vm_space_translate(const vm_space_t *space, uint64_t vaddr,
                       uint64_t *physical_out);
int vm_space_copy_from_user(const vm_space_t *space, uint64_t user_source,
                            void *kernel_destination, size_t length);
int vm_space_copy_to_user(const vm_space_t *space, uint64_t user_destination,
                          const void *kernel_source, size_t length);

#endif
