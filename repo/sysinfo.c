// pkg: name=sysinfo version=1.0.0 desc="System info utility"
#include "app_api.h"

static void print_u(uint64_t v) {
    char buf[24];
    int i = 0;
    if (v == 0) { app_putc('0'); return; }
    while (v > 0 && i < 24) {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0) app_putc(buf[--i]);
}

int main(void) {
    app_print("proshivkaOS ");
    app_print(app_os_version());
    app_print("\nArch : ");
    app_print(app_arch_name());
    app_print("\nCPU  : ");
    app_print(app_cpu_name());
    app_print("\nBoard: ");
    app_print(app_board_name());
    app_print("\nMem  : ");
    print_u(app_mem_used() / 1024);
    app_print("K / ");
    print_u(app_mem_total() / 1024);
    app_print("K\nUp   : ");
    print_u(app_time_ms() / 1000);
    app_print("s\n");
    return 0;
}
