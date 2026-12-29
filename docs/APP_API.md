# API для сторонних программ (`apps/app_api.h`)

`apps/app_api.h` — публичный, самодостаточный заголовок SDK/ABI для прикладных и сторонних программ в **proshivkaOS**. Он не зависит от внутренних заголовков ядра (`hal.h`, `ramfs.h`, `hal_gfx.h`) и подключает только freestanding-заголовки компилятора `<stdint.h>` и `<stddef.h>`.

## Два режима использования

### 1. Встроенное приложение (в составе образа ядра)

1. Создайте `.c`-файл в `apps/`, подключите `"app_api.h"`.
2. Реализуйте точку входа `int my_app_main(int argc, char **argv)`.
3. Зарегистрируйте приложение через `app_register("my_app", "описание", my_app_main)` в `apps_builtin_init()` (`apps/app_runtime.c`) и добавьте `.c`-файл в `CORE_SOURCES` в `Makefile`.
4. Запуск из `shell` и `terminal_app`:
   - `apps` — список зарегистрированных программ;
   - `run my_app [аргументы...]` или просто `my_app [аргументы...]`.

### 2. Автономный / сторонний модуль (`POS_APP_STANDALONE`)

При компиляции отдельно от ядра определите `POS_APP_STANDALONE` (и при необходимости `POS_APP_HAS_ARGS`):

```c
#define POS_APP_STANDALONE
#define POS_APP_HAS_ARGS
#include "app_api.h"

int app_main_args(int argc, char **argv) {
    app_print("Привет из сторонней программы!\n");
    return 0;
}
```

Заголовок генерирует точку входа `pos_app_entry(const pos_api_t *api, int argc, char **argv)`, которая проверяет размер структуры `pos_api_t`, сохраняет таблицу вызовов и передаёт управление в `app_main_args` (или `app_main`).

## Состав API (`POS_API_VERSION` 1.0)

- **Консоль**: `app_print`, `app_putc`, `app_getc`, `app_getc_nb`, `app_clear`, `app_goto`, `app_set_color`, `app_reset_color` (`POS_COLOR_*`, `POS_KEY_*`).
- **Память**: `app_alloc`, `app_free`, `app_mem_used`, `app_mem_total`.
- **Время**: `app_time_ms`, `app_time_us`, `app_uptime_s` (секунды с запуска системы, как команда `uptime`; для ядра без поля `uptime_s` в `pos_api_t` — запасной путь `app_time_ms() / 1000`), `app_sleep_ms`, `app_rtc`. Пример программы: `repo/uptime.c` (`cc -r uptime.c`, режим `-w` — пять замеров с интервалом в секунду).
- **Файловая система (RamFS)**: `app_fs_exists`, `app_fs_is_dir`, `app_fs_size`, `app_fs_read`, `app_fs_write`, `app_fs_touch`, `app_fs_mkdir`, `app_fs_list` (`pos_dirent_t`), `app_fs_space`, `app_fs_rm`, `app_fs_rename`, `app_fs_stream_begin`, `app_fs_stream_write`, `app_fs_stream_end`, `app_fs_stream_abort` (потоковая запись большого файла без буфера на весь файл; один открытый поток на систему).
- **Система**: `app_api_version`, `app_yield`, `app_os_version`, `app_arch_name`, `app_cpu_name`, `app_board_name`.
- **Графика и ввод** (доступны в профилях `gui` и `touch`, в `text` `app_gfx_available()` возвращает `0`): `app_gfx_available`, `app_gfx_width`, `app_gfx_height`, `app_gfx_clear`, `app_gfx_put_pixel`, `app_gfx_fill_rect`, `app_gfx_draw_rect`, `app_gfx_draw_string`, `app_gfx_present`, `app_input_poll` (`pos_input_event_t`, `POS_EV_*`).

## Встроенный компилятор C/C++ (`cc`, `c++`)

Внутри proshivkaOS доступен встроенный компилятор подмножества C и C++ (`apps/poscc.c`), который компилирует `.c` и `.cpp`/`.cc`/`.cxx`-файлы из RamFS в архитектурно-независимый байткод `.pbin` и исполняет их поверх `pos_api_t`:

```sh
cc prog.c                # скомпилировать prog.c -> prog.pbin
cc prog.c -o my.pbin     # указать имя выходного файла
cc -r prog.c [args...]   # скомпилировать и сразу выполнить в памяти
c++ prog.cpp             # скомпилировать C++ (также cxx, g++) -> prog.pbin
c++ -r prog.cpp [args..] # скомпилировать и сразу выполнить C++-программу
run prog.pbin [args...]  # выполнить скомпилированный .pbin
prog.pbin [args...]      # прямой запуск .pbin по имени файла
```

Поддерживаются функции (включая рекурсию и перегрузку в C++), `main(int argc, char **argv)` / `app_main()`, глобальные и локальные переменные, массивы, указатели, ссылки (`T&`), `class` / `struct` (поля, методы, `this`, конструкторы, деструкторы, одиночное наследование, `public`/`private`/`protected`), `new` / `delete` / `new[]` / `delete[]`, `namespace`, `using namespace std`, `std::cout << ... << std::endl`, `bool` (`true`/`false`), `nullptr`, `auto`, `static_cast`, `if/else`, `while`, `for`, `break`, `continue`, `sizeof`, `#define`, `#include`, все функции `app_*`, константы `POS_*`, а также базовые `strlen`, `strcmp`, `strcpy`, `memset`, `memcpy`.

## Проверка на хосте

```sh
make test-api
make test-cc
```
