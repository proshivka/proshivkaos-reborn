# ELF Runtime — x86_64

Текущий ELF Runtime умеет проверять и загружать статические ELF64 `ET_EXEC` в
отдельное адресное пространство x86_64 и запускать их в пользовательском
режиме CPL3 (Ring 3).

## Поддержка ELF

- ELF64, little-endian, архитектура текущей сборки;
- статические `ET_EXEC` без динамического интерпретатора;
- до 32 program headers и до 16 `PT_LOAD` сегментов;
- копирование `p_filesz` и обнуление остатка `p_memsz` (BSS);
- проверка границ файла, переполнений адресов, выравнивания и точки входа;
- поддержка одного `PT_TLS` как шаблона начального статического TLS; отклонение
  `PT_INTERP`, `PT_DYNAMIC`, W+X сегментов и пересекающихся диапазонов;
- ограничение суммарного `p_memsz` до 8 MiB на образ (статическая C++-программа
  с `libstdc++` уже занимает ~1.6 MiB, поэтому прежние 2 MiB были впритык);
- отображение страниц с правами RX/RW; стек размещается отдельно в верхней
  части пользовательского адресного пространства.

`ET_DYN`/PIE, ELF32, динамические релокации, динамические TLS-модули,
разделяемые библиотеки и динамический загрузчик пока не поддерживаются.

## Команды оболочки

```text
elf info /path/program.elf    # проверить ELF и показать параметры сегментов
elf load /path/program.elf    # загрузить образ в staging-память ядра
elf run /path/program.elf     # запустить x86_64 ELF в Ring 3
elf unload                    # освободить staging-образ
```

`elf run` доступна только в сборке `ARCH=x86_64`. Для запуска RamFS должен
содержать подходящий статический ELF64-файл.

## Syscall ABI и начальный стек

Программа вызывает `int $0x80`. Номер вызова передаётся в `RAX`, аргументы —
в `RDI`, `RSI`, `RDX`; результат возвращается в `RAX`. Это собственный ABI
proshivkaOS, не Linux syscall ABI. Полная таблица и ограничения описаны в
[SYSCALL_ABI.md](SYSCALL_ABI.md).

| RAX | Операция | Назначение |
|---:|---|---|
| `1` | `write` | stdout/stderr |
| `2` | `exit` | завершение процесса |
| `3` | `read` | stdin или открытый файл RamFS |
| `4` | `open` | открытие файла RamFS с доступом по `O_*` флагам |
| `5` | `close` | закрытие дескриптора |
| `6` | `lseek` | изменение позиции чтения |
| `7` | `getpid` | PID единственного активного процесса |
| `8` | `clock_gettime` | монотонное время |

Неизвестный номер возвращает `-ENOSYS`. Ошибки представлены отрицательными
errno. Перед чтением и записью ядро проверяет пользовательские страницы;
copyout требует RW-страницы. В `userland/include/proshivkaos/syscall.h` лежат
inline C wrappers `pos_read`, `pos_write`, `pos_open`, `pos_close`,
`pos_lseek`, `pos_getpid`, `pos_clock_gettime` и `pos_exit`.

Начальный пользовательский `RSP` выровнен на 16 байт и содержит `argc`,
NULL-terminated `argv`, NULL-terminated `envp` и auxv с `AT_PAGESZ`,
`AT_ENTRY`, `AT_EXECFN` и `AT_NULL`. Команда `elf run <file> [args...]`
передаёт путь исполняемого файла как `argv[0]`, а оставшиеся параметры —
как аргументы приложения. Стек занимает восемь RW/NX страниц; ниже находится
незамапленная защитная страница.

## Архитектура

- `arch/x86_64/cpu.c` — GDT с kernel/user code и data descriptors, 64-битный
  TSS, `RSP0` и IDT;
- `arch/x86_64/user_entry.S` — `iretq` в CPL3, вход через `int 0x80`, stubs
  исключений и безопасный возврат к сохранённому kernel stack;
- `arch/x86_64/vm.c`, `kernel/vm.h` — 4-level paging, пользовательские страницы,
  RX/RW/NX и копирование данных из адресного пространства пользователя;
- `kernel/user_mode.c` — однозадачный CPL3 runner, syscall dispatcher,
  таблица файловых дескрипторов и завершение при исключении;
- `apps/elf_runtime.c` — загрузка сегментов, начального Variant-II TLS/TCB,
  построение argc/argv/envp/auxv на user stack и запуск ELF;
- `tests/user_hello.S`, `tests/user_hello.ld` — небольшой статический ELF-тест.

Для передачи управления ядру используется отдельный TSS transition stack.
Пользовательский стек состоит из восьми страниц; непосредственно под ним
остаётся незамапленная защитная область. Прерывания в user mode пока выключены
(`IF=0`), так как полноценный IRQ/PIC/APIC путь и планировщик ещё не интегрированы.

## Сборка и тестирование

```sh
make ARCH=x86_64 text
make ARCH=x86_64 user-test-elf
make ARCH=x86_64 user-abi-check
make test-elf
make test-mem
```

Цель `user-test-elf` создаёт `build/x86_64-qemu/user_hello.elf`. После загрузки
файла в RamFS командой `elf run /user_hello.elf demo` программа проверяет
начальный `argc/argv`, `getpid`, `clock_gettime`, `open/read/lseek/close` и
`write`, затем выводит сообщение и завершает работу со статусом `42`.

## Ограничения

- только x86_64; реализации для i386 и AArch64 нет;
- один пользовательский процесс за раз, без планировщика и переключения задач;
- только статический `ET_EXEC`; начальный `PT_TLS` поддерживается, но без libc/musl,
  динамической линковки и загрузки разделяемых библиотек;
- файловые дескрипторы ограничены 16 RamFS handles; `read`/`write` работают
  с файлами, stdin блокируется до Enter;
- пользовательские IRQ выключены, многопоточность и SMP не поддерживаются;
- syscall ABI уже включает базовые `brk`/`mmap`, файловую запись и метаданные,
  но не включает полноценное управление процессами, потоки, сигналы и futex;
- ранний page-frame allocator использует статический пул на 64 MiB (16384
  страницы), общий для всех адресных пространств, до 2048 страниц на процесс;
- это первый рабочий контур User Mode, а не законченная POSIX-среда.

Список выше относится к первому контуру; актуальное состояние процессов,
потоков и сигналов описано в разделах stage ниже и в [SYSCALL_ABI.md](SYSCALL_ABI.md).


## Initial TLS (stage 2)

For x86_64 static ELF images, one `PT_TLS` template is loaded separately from
`PT_LOAD`. At process setup the runtime copies the template and zero-fills its
BSS tail into a Variant-II static TLS area. `FS.base` points to a minimal TCB;
the TCB self pointer and a bootstrap two-entry DTV are initialized. The TLS
area is currently allocated once per process at `0x60000000`. The assembly
entry path saves the kernel `FS.base`, installs the process value on CPL3
entry, and restores the kernel value before calling kernel C code. This is
only the initial thread bootstrap: full musl `struct pthread`, thread-local
allocation, dynamic TLS, and pthread are not implemented yet.
