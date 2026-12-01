/* apps/hello.c — пример сторонней программы поверх apps/app_api.h.
 * Не знает, x86, x86_64 или ARM64 под ней, и не подключает заголовков ядра.
 */
#include "app_api.h"

static void print_u32(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0) {
        app_putc('0');
        return;
    }
    while (v > 0 && i < (int)sizeof(buf)) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0) app_putc(buf[--i]);
}

int hello_app_main(int argc, char **argv) {
    app_print("proshivkaOS App API v");
    print_u32(app_api_version() >> 16);
    app_putc('.');
    print_u32(app_api_version() & 0xFFFFu);
    app_putc('\n');

    app_print("OS: ");
    app_print(app_os_version());
    app_print(" | ARCH: ");
    app_print(app_arch_name());
    app_print(" | CPU: ");
    app_print(app_cpu_name());
    app_putc('\n');

    app_print("Mem: ");
    print_u32((uint32_t)(app_mem_used() / 1024u));
    app_print("K / ");
    print_u32((uint32_t)(app_mem_total() / 1024u));
    app_print("K | Uptime: ");
    print_u32((uint32_t)(app_time_ms() / 1000u));
    app_print("s\n");

    if (argc > 1) {
        app_print("Args:");
        for (int i = 1; i < argc; i++) {
            app_putc(' ');
            app_print(argv[i]);
        }
        app_putc('\n');
    }

    void *buf = app_alloc(64);
    if (buf) app_free(buf);

    app_print("gotovo.\n");
    return 0;
}

void app_main(void) {
    hello_app_main(0, 0);
}
