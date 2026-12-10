#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

/* Itanium C++ ABI support for the static, single-process proshivkaOS runtime.
 * Exception propagation/RTTI are deliberately not faked here: those require
 * the matching libgcc unwinder and are handled as a separate porting layer. */
extern "C" {
void *__dso_handle = &__dso_handle;

int __cxa_guard_acquire(uint64_t *guard)
{
    uint64_t value;
    for (;;) {
        value = __atomic_load_n(guard, __ATOMIC_ACQUIRE);
        if (value & 1u) return 0;             // already initialized
        if (!(value & 2u)) {
            uint64_t desired = value | 2u;    // initialization in progress
            if (__atomic_compare_exchange_n(guard, &value, desired, 0,
                                            __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return 1;
            continue;
        }
        /* No scheduler-aware wait primitive is required for the single-thread
         * bring-up path. Yield while another initializer owns the guard. */
        __asm__ volatile("pause" ::: "memory");
    }
}

void __cxa_guard_release(uint64_t *guard)
{
    __atomic_store_n(guard, 1u, __ATOMIC_RELEASE);
}

void __cxa_guard_abort(uint64_t *guard)
{
    __atomic_store_n(guard, 0u, __ATOMIC_RELEASE);
}

__attribute__((noreturn)) void __cxa_pure_virtual(void) { abort(); }
__attribute__((noreturn)) void __cxa_deleted_virtual(void) { abort(); }
}

/* Allocation operators use musl's allocator. Without a working exception
 * runtime, allocation failure terminates rather than throwing bad_alloc. */
void *operator new(size_t n) { void *p = malloc(n ? n : 1); if (!p) abort(); return p; }
void *operator new[](size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }

#if __cplusplus >= 201703L
void *operator new(size_t n, std::align_val_t a) {
    void *p = 0;
    size_t alignment = static_cast<size_t>(a);
    if (posix_memalign(&p, alignment, n ? n : 1) != 0) abort();
    return p;
}
void *operator new[](size_t n, std::align_val_t a) { return ::operator new(n, a); }
void operator delete(void *p, std::align_val_t) noexcept { free(p); }
void operator delete[](void *p, std::align_val_t) noexcept { free(p); }
void operator delete(void *p, size_t, std::align_val_t) noexcept { free(p); }
void operator delete[](void *p, size_t, std::align_val_t) noexcept { free(p); }
#endif
