# VMP / PAS — x86_64

This stage adds a real x86_64 four-level paging backend and per-process address
space objects. It is an infrastructure layer; it does not yet execute code in
CPL3 and is not a complete process subsystem.

## Address-space layout

- User virtual range: `0x0000000000400000..0x00007FFFFFFFFFFF`.
- Page size: 4 KiB.
- Kernel half: PML4 entries 256..511 are copied from the active Limine address
  space, preserving the kernel image and HHDM mappings.
- User half: entries 0..255 start empty and are populated per `vm_space_t`.
- Leaf permissions: user/supervisor, writable, and NX (when CPU NX is present).

## API

`kernel/vm.h` exposes:

- `vm_space_create()` — creates a private PML4 root.
- `vm_space_map()` — allocates and maps one user page, optionally copying up to
  one page of initial contents.
- `vm_space_unmap()` — unmaps and releases an owned user page.
- `vm_space_activate()` — loads the address space into CR3.
- `vm_space_deactivate()` — restores the kernel CR3 captured at first create.
- `vm_space_translate()` — page-table walk for diagnostics.
- `vm_space_destroy()` — releases a non-active address space.

`elf_runtime_map_image()` maps the validated ELF loader's PT_LOAD staging
segments into a fresh x86_64 address space, including zero-filled BSS and
segment permissions.

## Current limitations

- Backend is x86_64 only. x86-32 and ARM64 do not yet have PAS implementations.
- A fixed 4 MiB aligned page pool supplies both page-table pages and user frames;
  it is not a general physical frame allocator and is not derived from Limine's
  memory map. A later stage must replace it with a real physical page allocator.
- Up to 512 user pages and 64 page-table pages per address space.
- No demand paging, COW, shared memory, swap, guard pages, or page-fault recovery.
- No user-mode entry, user stack setup, TSS/RSP0, syscall entry, context switch,
  or process scheduler. CR3 activation is currently a low-level primitive.
- Do not call `vm_space_destroy()` for the currently active address space.
- The VM page pool and allocator are not SMP-locked; use on one CPU only until
  locking and shootdown support are added.

Build:

```sh
make ARCH=x86_64 text
```
