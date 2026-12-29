/* shell/shell.c — встроенная командная строка поверх RamFS.
 * Использует только hal.h и ramfs.h — работает одинаково на x86 и ARM64.
 *
 * ВАЖНО про cmd_edit(): полноэкранный редактор в apps/editor.c зовёт
 * hal_console_clear()/hal_console_goto(), которые пока реализованы только
 * для x86 (см. комментарий у их объявления в hal.h). Поэтому сборка
 * ARCH=arm64 text/run сейчас не слинкуется, пока в hal_console_arm64.c не
 * появятся такие же clear/goto — см. hal.h.
 */
#include "hal.h"
#include "ramfs.h"
#include "editor.h"
#include "ping.h"
#include "netcore.h"
#include "udp.h"
#include "dhcp.h"
#include "dns.h"
#include "tcp.h"
#include "lineedit.h"
#include "shell_netcmd.h"
#include "app_registry.h"
#include "poscc.h"
#include "pkg.h"
#include "sh.h"
#include "buildsys.h"
#include "elf_runtime.h"
#include "zip.h"
#include "hal_time.h"

#define CMD_BUF_SIZE   128
#define CMD_MAX_ARGS   16

static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}

static void put_ip(const uint8_t *ip);
static void put_mac(const uint8_t *m);
static void put_dec(unsigned v);
static void put_hex64(uint64_t value);
static int  parse_ip(const char *s, uint8_t out[4]);


/* Разбивает строку на аргументы по пробелу (in-place, без malloc). */
static int tokenize(char *line, char *argv[], int max_args) {
    int argc = 0;
    char *p = line;

    while (*p && argc < max_args) {
        while (*p == ' ') p++;
        if (!*p) break;

        argv[argc++] = p;
        while (*p && *p != ' ') p++;
        if (*p) { *p = '\0'; p++; }
    }
    return argc;
}

/* ---------------- Текущая папка ---------------- */

/* Текущая папка оболочки. Все команды с путями разбирают аргумент через
 * path_resolve(), так что относительные имена работают от неё. Домашняя
 * папка ("~") — корень, как и в оконном терминале. */
static char g_cwd[RAMFS_MAX_PATH_LEN] = "/";
static elf_image_t g_loaded_elf;
static int g_loaded_elf_valid;

/* Превращает аргумент-путь в канонический абсолютный: относительное имя
 * приклеивается к g_cwd, "." и пустые сегменты выбрасываются, ".." снимает
 * последний сегмент (выше корня не уйти). Слишком длинный путь молча
 * обрезается — RamFS всё равно отвергнет такой. max должен быть >= 2. */
static void path_resolve(const char *arg, char *out, size_t max) {
    char full[2 * RAMFS_MAX_PATH_LEN];
    size_t n = 0;

    const char *a = arg;
    if (a[0] == '~' && (a[1] == '\0' || a[1] == '/')) {
        a++;
        full[n++] = '/';
    } else if (a[0] != '/') {
        for (size_t i = 0; g_cwd[i] && n < sizeof(full) - 2; i++) full[n++] = g_cwd[i];
        full[n++] = '/';
    }
    for (size_t i = 0; a[i] && n < sizeof(full) - 1; i++) full[n++] = a[i];
    full[n] = '\0';

    size_t len = 1;
    out[0] = '/';
    out[1] = '\0';

    size_t i = 0;
    while (full[i]) {
        while (full[i] == '/') i++;
        size_t start = i;
        while (full[i] && full[i] != '/') i++;
        size_t sl = i - start;
        if (sl == 0) break;

        if (sl == 1 && full[start] == '.') continue;
        if (sl == 2 && full[start] == '.' && full[start + 1] == '.') {
            while (len > 1 && out[len - 1] != '/') len--;   /* снять сегмент */
            if (len > 1) len--;                             /* и слэш перед ним */
            out[len] = '\0';
            continue;
        }

        size_t need = len + (len > 1 ? 1 : 0) + sl;
        if (need >= max) break;
        if (len > 1) out[len++] = '/';
        for (size_t k = 0; k < sl; k++) out[len++] = full[start + k];
        out[len] = '\0';
    }
}

/* ---------------- Команды ---------------- */

static void cmd_ls(int argc, char *argv[]) {
    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argc > 1 ? argv[1] : ".", path, sizeof(path));

    if (!ramfs_is_dir(path)) {
        const ramfs_file_t *f = ramfs_lookup(path);
        if (!f) {
            hal_console_write("ls: нет такого файла или каталога: ");
            hal_console_write(argc > 1 ? argv[1] : path);
            hal_console_putc('\n');
            return;
        }
        hal_console_write(f->name);       /* ls <file> — просто его имя */
        hal_console_putc('\n');
        return;
    }

    const ramfs_file_t *files[RAMFS_MAX_FILES];
    size_t n = ramfs_list_dir(path, files, RAMFS_MAX_FILES);

    if (n == 0) {
        hal_console_write("(пусто)\n");
        return;
    }

    for (size_t i = 0; i < n; i++) {
        if (files[i]->is_dir) {
            hal_console_set_color(HAL_COLOR_LIGHT_CYAN, HAL_COLOR_BLACK);
            hal_console_write(files[i]->name);
            hal_console_putc('/');
        } else {
            hal_console_set_color(HAL_COLOR_LIGHT_GREEN, HAL_COLOR_BLACK);
            hal_console_write(files[i]->name);
        }
        hal_console_reset_color();
        hal_console_putc('\n');
    }
}

static void cmd_cd(int argc, char *argv[]) {
    const char *arg = (argc > 1) ? argv[1] : "~";    /* голый cd — домой */
    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(arg, path, sizeof(path));

    if (ramfs_is_dir(path)) {
        size_t i = 0;
        while (path[i] && i < sizeof(g_cwd) - 1) { g_cwd[i] = path[i]; i++; }
        g_cwd[i] = '\0';
        return;
    }

    hal_console_write("cd: ");
    hal_console_write(arg);
    hal_console_write(ramfs_lookup(path) ? ": это не каталог\n" : ": данный каталог отсутствует\n");
}

static void cmd_pwd(void) {
    hal_console_write(g_cwd);
    hal_console_putc('\n');
}

static void cmd_mkdir(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("использование: mkdir <каталог>\n");
        return;
    }
    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));
    if (ramfs_mkdir(path) != 0)
        hal_console_write("mkdir: не удалось создать каталог\n");
}

static void cmd_cat(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("usage: cat <file>\n");
        return;
    }

    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));

    const ramfs_file_t *f = ramfs_lookup(path);
    if (!f) {
        hal_console_write("cat: файл не найден: ");
        hal_console_write(argv[1]);
        hal_console_putc('\n');
        return;
    }

    uint8_t chunk[256], last = '\n';
    size_t off = 0;
    for (;;) {
        long n = ramfs_read(path, off, chunk, sizeof(chunk));
        if (n <= 0) break;
        for (long i = 0; i < n; i++) {
            uint8_t c = chunk[i];
            last = c;
            /* управляющие байты (бинарные файлы) — точкой */
            hal_console_putc((c < 32 && c != '\n' && c != '\t') || c == 127 ? '.' : (char)c);
        }
        off += (size_t)n;
    }
    if (f->size == 0 || last != '\n')
        hal_console_putc('\n');
}

static void cmd_touch(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("usage: touch <file>\n");
        return;
    }

    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));

    if (ramfs_touch(path) != 0)
        hal_console_write("touch: не удалось создать файл\n");
}

/* neofetch: логотип слева, сведения справа. Консоль у нас построчная, без
 * позиционирования курсора на всех платформах, поэтому экран собирается
 * построчно: строка логотипа (дополненная пробелами до одной ширины) и
 * следом строка сведений. */
#define LOGO_W 20

static const char *const NF_LOGO[] = {
    "         /\\         ",
    "        /  \\        ",
    "       / /\\ \\       ",
    "      / /  \\ \\      ",
    "     / /____\\ \\     ",
    "    /_/      \\_\\    ",
};
#define NF_LOGO_LINES ((int)(sizeof NF_LOGO / sizeof NF_LOGO[0]))

/* Одна строка сведений: подпись жёлтым-голубым, значение обычным цветом. */
static void nf_info(int row) {
    switch (row) {
    case 0:
        hal_console_set_color(HAL_COLOR_YELLOW, HAL_COLOR_BLACK);
        hal_console_write("proshivkaOS NEXT ");
        hal_console_write(PROSHIVKAOS_VERSION);
        hal_console_reset_color();
        return;
    case 1:
        hal_console_write("-----------------------");
        return;
    }

    const char *label = 0, *value = 0;
    switch (row) {
    case 2: label = "kernel"; value = PROSHIVKAOS_VERSION;    break;
    case 3: label = "hal   "; value = "console/mem/thread(stub)"; break;
    case 4: label = "fs    "; value = 0;                        break;
    case 5: label = "arch  "; value = hal_arch_name();          break;
    case 6: label = "cpu   "; value = hal_cpu_name();           break;
    default: return;
    }

    hal_console_set_color(HAL_COLOR_LIGHT_CYAN, HAL_COLOR_BLACK);
    hal_console_write(label);
    hal_console_reset_color();
    hal_console_write(" : ");
    if (row == 4) {
        hal_console_write("RamFS + ");
        hal_console_write(ramfs_persist_state_name());
    } else {
        hal_console_write(value);
    }
}

static void cmd_neofetch(void) {
    const int rows = 7;     /* строк сведений; логотип короче — добивается пробелами */

    for (int r = 0; r < rows || r < NF_LOGO_LINES; r++) {
        if (r < NF_LOGO_LINES) {
            hal_console_set_color(HAL_COLOR_LIGHT_CYAN, HAL_COLOR_BLACK);
            hal_console_write(NF_LOGO[r]);
            hal_console_reset_color();
        } else {
            for (int k = 0; k < LOGO_W; k++) hal_console_putc(' ');
        }
        if (r < rows) nf_info(r);
        hal_console_putc('\n');
    }
}

static void print_uint(unsigned v) {
    char buf[12]; int n = 0;
    do { buf[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    char out[12]; int k = 0;
    while (n) out[k++] = buf[--n];
    out[k] = 0;
    hal_console_write(out);
}

/* Состояние постоянного хранилища: подключился ли диск и сколько операций
 * с ним не удалось. Первое, что стоит посмотреть, если файлы пропадают. */
static void print_size_human(uint32_t bytes) {
    if (bytes >= 1024u * 1024u) {
        print_uint((unsigned)(bytes / (1024u * 1024u)));
        hal_console_write("M");
    } else if (bytes >= 1024u) {
        print_uint((unsigned)(bytes / 1024u));
        hal_console_write("K");
    } else {
        print_uint((unsigned)bytes);
        hal_console_write("B");
    }
}

static void ramfs_walk_stats(const char *dir, size_t *entries, uint32_t *bytes) {
    const ramfs_file_t *list[RAMFS_MAX_FILES];
    size_t n = ramfs_list_dir(dir, list, RAMFS_MAX_FILES);
    for (size_t i = 0; i < n; i++) {
        (*entries)++;
        if (list[i]->is_dir) {
            ramfs_walk_stats(list[i]->path, entries, bytes);
        } else {
            *bytes += (uint32_t)list[i]->size;
        }
    }
}

static void cmd_df(void) {
    uint32_t free_b = 0, total_b = 0;
    ramfs_space(&free_b, &total_b);
    size_t used_entries = 1;
    uint32_t ram_bytes = 0;
    ramfs_walk_stats("/", &used_entries, &ram_bytes);

    if (total_b > 0) {
        uint32_t used_b = total_b - free_b;
        hal_console_write("disk   : total "); print_size_human(total_b);
        hal_console_write("  used "); print_size_human(used_b);
        hal_console_write("  free "); print_size_human(free_b);
        hal_console_putc('\n');
    } else {
        hal_console_write("диск   : отсутствует (только RamFS)\n");
    }
    hal_console_write("ramfs  : "); print_size_human(ram_bytes);
    hal_console_write(" занято, "); print_uint((unsigned)used_entries);
    hal_console_write("/"); print_uint(RAMFS_MAX_ENTRIES);
    hal_console_write(" записей\n");
    hal_console_write("состояние : "); hal_console_write(ramfs_persist_state_name());
    hal_console_putc('\n');
}

static void cmd_fsinfo(void) {
    hal_console_write("fs     : RamFS + ");
    hal_console_write(ramfs_persist_state_name());
    hal_console_write("\n");
    if (ramfs_persist_errors()) {
        hal_console_write("ошибок диска: ");
        print_uint(ramfs_persist_errors());
        hal_console_write("\n");
    }
}

static void cmd_clear(void) {
    hal_console_clear();
}

static void cmd_echo(int argc, char *argv[]) {
    for (int i = 1; i < argc; i++) {
        if (i > 1)
            hal_console_putc(' ');
        hal_console_write(argv[i]);
    }
    hal_console_putc('\n');
}

static void put_hex8(uint8_t v) {
    const char *h = "0123456789abcdef";
    hal_console_putc(h[v >> 4]);
    hal_console_putc(h[v & 15]);
}

static void put_mac(const uint8_t *m) {
    for (int i = 0; i < 6; i++) {
        if (i) hal_console_putc(':');
        put_hex8(m[i]);
    }
}

static void cmd_ifconfig(void) {
    hal_console_write("mac : "); put_mac(net_cfg.mac); hal_console_putc('\n');
    hal_console_write("ip  : "); put_ip(net_cfg.ip);
    hal_console_write(net_cfg.from_dhcp ? "  (dhcp)\n" : "  (default)\n");
    hal_console_write("mask: "); put_ip(net_cfg.mask); hal_console_putc('\n');
    hal_console_write("gw  : "); put_ip(net_cfg.gw);   hal_console_putc('\n');
    hal_console_write("dns : "); put_ip(net_cfg.dns);  hal_console_putc('\n');
}

static void cmd_dhcp(void) {
    hal_console_write("dhcp: запрос адреса...\n");
    if (dhcp_acquire() != 0) {
        hal_console_write("dhcp: нет ответа\n");
        return;
    }
    hal_console_write("dhcp: адрес получен ");
    put_ip(net_cfg.ip);
    hal_console_putc('\n');
}

/* "9999" -> 9999. 0 = успех. */
static int parse_port(const char *s, uint16_t *out) {
    unsigned v = 0;
    if (*s < '0' || *s > '9') return -1;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (unsigned)(*s - '0');
        if (v > 65535) return -1;
        s++;
    }
    if (*s || v == 0) return -1;
    *out = (uint16_t)v;
    return 0;
}

/* udpsend <ip> <port> <text...> — одна датаграмма, ответ не ждём.
 * Проверка с хоста при запуске в QEMU (10.0.2.2 — это сам хост):
 *     nc -u -l 9999        и в системе:   udpsend 10.0.2.2 9999 privet */
static void cmd_udpsend(int argc, char *argv[]) {
    uint8_t ip[4];
    uint16_t port;
    if (argc < 4 || parse_ip(argv[1], ip) != 0 || parse_port(argv[2], &port) != 0) {
        hal_console_write("usage: udpsend <a.b.c.d> <port> <text>\n");
        return;
    }

    char text[128];
    size_t len = 0;
    for (int i = 3; i < argc; i++) {
        if (i > 3 && len < sizeof text - 1) text[len++] = ' ';
        for (const char *p = argv[i]; *p && len < sizeof text - 1; p++)
            text[len++] = *p;
    }
    text[len++] = '\n';

    int r = udp_send(ip, 40000, port, text, len);
    if (r == NET_OK)           hal_console_write("отправлено\n");
    else if (r == NET_ERR_ARP) hal_console_write("udpsend: нет MAC-адреса для next-hop (arp)\n");
    else                       hal_console_write("udpsend: ошибка отправки\n");
}

static void print_dns_error(int r) {
    switch (r) {
    case DNS_ERR_NAME:     hal_console_write("dns: неправильное имя\n"); break;
    case DNS_ERR_TIMEOUT:  hal_console_write("dns: нет ответа от сервера (проверьте адрес)\n"); break;
    case DNS_ERR_NXDOMAIN: hal_console_write("dns: имя не найдено\n"); break;
    case DNS_ERR_NOADDR:   hal_console_write("dns: нет A-записи\n"); break;
    case DNS_ERR_NET:      hal_console_write("dns: ошибка отправки\n"); break;
    default:               hal_console_write("dns: сервер вернул ошибку\n"); break;
    }
}

/* nslookup <имя> */
static void cmd_nslookup(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("usage: nslookup <name>\n");
        return;
    }
    uint8_t ip[4];
    int r = dns_resolve(argv[1], ip);
    if (r != DNS_OK) { print_dns_error(r); return; }

    hal_console_write(argv[1]);
    hal_console_write(" -> ");
    put_ip(ip);
    hal_console_putc('\n');
}

/* Дописывает строку в буфер запроса без выхода за границы. */
static void req_add(char *buf, size_t *len, size_t cap, const char *s) {
    while (*s && *len < cap - 1) buf[(*len)++] = *s++;
    buf[*len] = '\0';
}

/* http <хост> [путь] — HTTP/1.0 GET по порту 80, вывод ответа на экран.
 * HTTPS не поддерживается: пробуй сайты, которые отвечают по http
 * (example.com, neverssl.com). */
static void cmd_http(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("usage: http <host> [path]\n");
        return;
    }
    const char *host = argv[1];
    const char *path = argc > 2 ? argv[2] : "/";

    uint8_t ip[4];
    if (parse_ip(host, ip) != 0) {
        int r = dns_resolve(host, ip);
        if (r != DNS_OK) { print_dns_error(r); return; }
    }

    hal_console_write("connect "); put_ip(ip); hal_console_write(":80\n");
    int r = tcp_connect(ip, 80);
    if (r != TCP_OK) {
        hal_console_write(r == TCP_ERR_RESET   ? "http: порт закрыт (RST)\n"
                        : r == TCP_ERR_TIMEOUT ? "http: таймаут соединения\n"
                                               : "http: ошибка соединения\n");
        return;
    }

    char req[256];
    size_t rl = 0;
    req[0] = '\0';
    req_add(req, &rl, sizeof req, "GET ");
    req_add(req, &rl, sizeof req, path);
    req_add(req, &rl, sizeof req, " HTTP/1.0\r\nHost: ");
    req_add(req, &rl, sizeof req, host);
    req_add(req, &rl, sizeof req, "\r\nUser-Agent: proshivkaos\r\nConnection: close\r\n\r\n");

    if (tcp_send(req, rl) < 0) {
        hal_console_write("http: ошибка отправки\n");
        tcp_close();
        return;
    }

    enum { SHOW_MAX = 2000 };
    uint8_t buf[512];
    unsigned total = 0, shown = 0;
    for (;;) {
        int n = tcp_recv(buf, sizeof buf, NET_POLL_LIMIT);
        if (n < 0) { hal_console_write("\nhttp: таймаут/ошибка приёма\n"); break; }
        if (n == 0) break;                     /* сервер закрыл соединение */

        for (int i = 0; i < n; i++) {
            if (shown >= SHOW_MAX) break;
            char c = (char)buf[i];
            if (c == '\r') continue;
            hal_console_putc((c == '\n' || (c >= 32 && c < 127)) ? c : '.');
            shown++;
        }
        total += (unsigned)n;
    }
    tcp_close();

    hal_console_write("\n--- получено ");
    put_dec(total);
    hal_console_write(" bayt");
    if (total > shown) hal_console_write(" (показаны первые 2000)");
    hal_console_putc('\n');
}

/* ARP-запрос шлюзу QEMU (10.0.2.2) с нашего адреса 10.0.2.15.
 * Если пришёл ответ — передача и приём работают. */
static void cmd_arping(void) {
    static const uint8_t ip_me[4] = {10, 0, 2, 15};
    static const uint8_t ip_gw[4] = {10, 0, 2, 2};
    uint8_t mac[6], f[60] = {0};
    hal_net_get_mac(mac);

    for (int i = 0; i < 6; i++) { f[i] = 0xFF; f[6 + i] = mac[i]; }
    f[12] = 0x08; f[13] = 0x06;          /* ethertype ARP */
    f[14] = 0x00; f[15] = 0x01;          /* Ethernet */
    f[16] = 0x08; f[17] = 0x00;          /* IPv4 */
    f[18] = 6;    f[19] = 4;
    f[20] = 0x00; f[21] = 0x01;          /* request */
    for (int i = 0; i < 6; i++) f[22 + i] = mac[i];
    for (int i = 0; i < 4; i++) { f[28 + i] = ip_me[i]; f[38 + i] = ip_gw[i]; }

    if (hal_net_send(f, 42) != 0) {
        hal_console_write("arping: ошибка отправки\n");
        return;
    }

    uint8_t r[1536];
    for (long t = 0; t < 20000000; t++) {
        size_t n = hal_net_recv(r, sizeof r);
        if (n >= 42 && r[12] == 0x08 && r[13] == 0x06 && r[21] == 0x02) {
            hal_console_write("ответ от 10.0.2.2, mac ");
            put_mac(r + 22);
            hal_console_putc('\n');
            return;
        }
    }
    hal_console_write("arping: нет ответа\n");
}

static int parse_ip(const char *s, uint8_t out[4]) {
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9') return -1;
        unsigned v = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (unsigned)(*s - '0');
            if (v > 255) return -1;
            s++;
        }
        out[i] = (uint8_t)v;
        if (i < 3) { if (*s != '.') return -1; s++; }
    }
    return *s == '\0' ? 0 : -1;
}

static void put_dec(unsigned v) {
    char b[11]; int n = 0;
    do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) hal_console_putc(b[--n]);
}

static void put_hex64(uint64_t value) {
    static const char digits[] = "0123456789abcdef";
    char b[16];
    for (int i = 15; i >= 0; i--) {
        b[i] = digits[value & 15u];
        value >>= 4;
    }
    for (unsigned i = 0; i < sizeof(b); i++) hal_console_putc(b[i]);
}

static void put_ip(const uint8_t *ip) {
    for (int i = 0; i < 4; i++) { if (i) hal_console_putc('.'); put_dec(ip[i]); }
}

static void cmd_ping(int argc, char *argv[]) {
    uint8_t ip[4];
    if (argc < 2 || parse_ip(argv[1], ip) != 0) {
        hal_console_write("usage: ping <a.b.c.d>\n");
        return;
    }

    int ok = 0;
    for (uint16_t seq = 1; seq <= 4; seq++) {
        int r = net_ping(ip, seq);
        if (r == PING_OK) {
            ok++;
            hal_console_write("ответ от "); put_ip(ip);
            hal_console_write(": seq="); put_dec(seq); hal_console_putc('\n');
        } else if (r == PING_NO_ARP) {
            hal_console_write("ping: нет MAC-адреса для next-hop (arp)\n");
            return;
        } else if (r == PING_TX_ERR) {
            hal_console_write("ping: ошибка отправки\n");
            return;
        } else {
            hal_console_write("seq="); put_dec(seq);
            hal_console_write(": нет ответа\n");
        }
    }
    hal_console_write("--- "); put_ip(ip); hal_console_write(": ");
    put_dec((unsigned)ok); hal_console_write("/4 получено\n");
}

static void ed_hal_get_size(void *ctx, int *r, int *c) { (void)ctx; hal_console_get_size(r, c); }
static void ed_hal_goto(void *ctx, int r, int c) { (void)ctx; hal_console_goto(r, c); }
static void ed_hal_color(void *ctx, uint8_t fg, uint8_t bg) { (void)ctx; hal_console_set_color(fg, bg); }
static void ed_hal_reset(void *ctx) { (void)ctx; hal_console_reset_color(); }
static void ed_hal_putc(void *ctx, char c) { (void)ctx; hal_console_putc(c); }

void editor_run(const char *path) {
    editor_io_t io = {
        ed_hal_get_size, 0, ed_hal_goto, ed_hal_color, ed_hal_reset, ed_hal_putc, 0, 0
    };
    editor_open(path);
    for (;;) {
        editor_render(&io);
        int c;
        do { c = hal_console_getc(); } while (c < 0);
        if (!editor_handle_key(c)) break;
    }
    hal_console_clear();
}

/* Полноэкранный редактор (apps/editor.c) — бинды в стиле micro:
 * Ctrl+S sohranit, Ctrl+Q vyhod, Ctrl+F poisk. Файл создаётся при
 * отсутствии автоматически внутри editor_run() при первом сохранении. */
static void cmd_edit(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("usage: edit <file>\n");
        return;
    }

    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));

    ramfs_touch(path);
    editor_run(path);
}

static void cmd_apps(void) {
    size_t n = app_count();
    if (n == 0) {
        hal_console_write("нет зарегистрированных программ\n");
        return;
    }
    hal_console_write("Программы:\n");
    for (size_t i = 0; i < n; i++) {
        const pos_app_desc_t *a = app_get(i);
        hal_console_write("  ");
        hal_console_write(a->name);
        if (a->desc && a->desc[0]) {
            hal_console_write(" - ");
            hal_console_write(a->desc);
        }
        hal_console_putc('\n');
    }
}

static void make_pbin_path(const char *src_path, char *out, size_t max) {
    size_t len = 0;
    while (src_path[len] && len < max - 6) { out[len] = src_path[len]; len++; }
    out[len] = '\0';
    if (len >= 4 && out[len - 4] == '.' && out[len - 3] == 'c' &&
        ((out[len - 2] == 'p' && out[len - 1] == 'p') ||
         (out[len - 2] == 'x' && out[len - 1] == 'x'))) {
        len -= 4;
    } else if (len >= 3 && out[len - 3] == '.' && out[len - 2] == 'c' && out[len - 1] == 'c') {
        len -= 3;
    } else if (len >= 2 && out[len - 2] == '.' && (out[len - 1] == 'c' || out[len - 1] == 'C')) {
        len -= 2;
    }
    const char *ext = ".pbin";
    for (size_t i = 0; ext[i] && len < max - 1; i++) out[len++] = ext[i];
    out[len] = '\0';
}

static void cmd_cc_mode(int argc, char *argv[], int cpp_mode) {
    const char *cmd = cpp_mode ? "c++" : "cc";
    const char *fext = cpp_mode ? "file.cpp" : "file.c";
    if (argc < 2) {
        hal_console_write("использование: ");
        hal_console_write(cmd);
        hal_console_write(" <");
        hal_console_write(fext);
        hal_console_write("> [-o out.pbin] | ");
        hal_console_write(cmd);
        hal_console_write(" -r <");
        hal_console_write(fext);
        hal_console_write("> [args...]\n");
        return;
    }
    if (str_eq(argv[1], "-r")) {
        if (argc < 3) {
            hal_console_write("использование: ");
            hal_console_write(cmd);
            hal_console_write(" -r <");
            hal_console_write(fext);
            hal_console_write("> [args...]\n");
            return;
        }
        char src_path[RAMFS_MAX_PATH_LEN];
        path_resolve(argv[2], src_path, sizeof(src_path));
        if (cpp_mode) poscxx_compile_and_run(src_path, argc - 2, &argv[2]);
        else          poscc_compile_and_run(src_path, argc - 2, &argv[2]);
        return;
    }
    char src_path[RAMFS_MAX_PATH_LEN];
    char out_path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], src_path, sizeof(src_path));
    if (argc >= 4 && str_eq(argv[2], "-o")) {
        path_resolve(argv[3], out_path, sizeof(out_path));
    } else {
        make_pbin_path(src_path, out_path, sizeof(out_path));
    }
    int rc = cpp_mode ? poscxx_compile_file(src_path, out_path)
                      : poscc_compile_file(src_path, out_path);
    if (rc == 0) {
        hal_console_write("собрано: ");
        hal_console_write(out_path);
        hal_console_putc('\n');
    }
}

static void cmd_cc(int argc, char *argv[])  { cmd_cc_mode(argc, argv, 0); }
static void cmd_cxx(int argc, char *argv[]) { cmd_cc_mode(argc, argv, 1); }

static int resolve_bin_pbin(const char *name, char *out, size_t max) {
    if (!name || !name[0]) return 0;
    size_t n = 0;
    const char *pfx = "/bin/";
    for (size_t i = 0; pfx[i] && n < max - 1; i++) out[n++] = pfx[i];
    for (size_t i = 0; name[i] && n < max - 6; i++) out[n++] = name[i];
    const char *ext = ".pbin";
    for (size_t i = 0; ext[i] && n < max - 1; i++) out[n++] = ext[i];
    out[n] = '\0';
    return poscc_is_pbin(out);
}

static int cmd_rm(int argc, char *argv[]) {
    int force = 0;
    int first_arg = 1;
    for (int i = 1; i < argc; i++) {
        if (str_eq(argv[i], "-f") || str_eq(argv[i], "-rf") || str_eq(argv[i], "-fr")) {
            force = 1;
            if (i == first_arg) first_arg++;
        }
    }
    if (first_arg >= argc) {
        if (force) return 0;
        hal_console_write("использование: rm [-f] <файл|каталог>\n");
        return 2;
    }
    int err = 0;
    for (int i = 1; i < argc; i++) {
        if (str_eq(argv[i], "-f") || str_eq(argv[i], "-rf") || str_eq(argv[i], "-fr"))
            continue;
        char path[RAMFS_MAX_PATH_LEN];
        path_resolve(argv[i], path, sizeof(path));
        int rc = force ? ramfs_rm_force(path) : ramfs_rm(path);
        if (rc == -2) { hal_console_write("rm: каталог не пуст\n"); err = 1; }
        else if (rc != 0) { hal_console_write("rm: не удалось удалить\n"); err = 1; }
    }
    return err;
}

static void cmd_mv(int argc, char *argv[]) {
    if (argc < 3) {
        hal_console_write("использование: mv <откуда> <куда>\n");
        return;
    }
    char src[RAMFS_MAX_PATH_LEN], dst[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], src, sizeof(src));
    path_resolve(argv[2], dst, sizeof(dst));
    if (ramfs_rename(src, dst) != 0) {
        hal_console_write("mv: не удалось переместить\n");
    }
}

static void cmd_elf(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("использование: elf <info|load|run|unload> [файл]\n");
        return;
    }

    if (str_eq(argv[1], "unload")) {
        if (!g_loaded_elf_valid) {
            hal_console_write("ELF: нет загруженного образа\n");
            return;
        }
        elf_runtime_unload(&g_loaded_elf);
        g_loaded_elf_valid = 0;
        hal_console_write("ELF: staging image unloaded\n");
        return;
    }

    if (str_eq(argv[1], "run")) {
#if defined(__x86_64__)
        if (argc < 3) {
            hal_console_write("использование: elf run <файл> [аргументы...]\n");
            return;
        }
        char run_path[RAMFS_MAX_PATH_LEN];
        path_resolve(argv[2], run_path, sizeof(run_path));
        elf_image_t run_image;
        elf_load_error_t load_rc = elf_runtime_load_file(run_path, &run_image);
        if (load_rc != ELF_LOAD_OK) {
            hal_console_write("ELF: загрузка отклонена: ");
            hal_console_write(elf_load_error_string(load_rc));
            hal_console_putc('\n');
            return;
        }
        hal_console_write("ELF: entering x86_64 user mode (CPL3)...\n");
        int status = 0;
        const char *user_argv[CMD_MAX_ARGS];
        int user_argc = 1;
        user_argv[0] = run_path;
        for (int ai = 3; ai < argc && user_argc < CMD_MAX_ARGS; ai++)
            user_argv[user_argc++] = argv[ai];
        /* Минимальное окружение: libc-программы (getenv, getpwuid через
         * USER, std::filesystem по PWD) ожидают хотя бы эти имена. */
        static const char *const user_envp[] = {
            "PATH=/bin:/usr/bin",
            "HOME=/",
            "USER=root",
            "LOGNAME=root",
            "SHELL=/bin/sh",
            "TERM=vt100",
            "PWD=/",
        };
        int run_rc = elf_runtime_execute_argv(&run_image,
                                               user_argc, user_argv,
                                               (int)(sizeof(user_envp) /
                                                     sizeof(user_envp[0])),
                                               user_envp, &status);
        elf_runtime_unload(&run_image);
        if (run_rc == 0) {
            hal_console_write("ELF: user process exited, status=");
            put_dec((unsigned)status);
            hal_console_putc('\n');
        } else {
            hal_console_write("ELF: could not start user process\n");
        }
#else
        hal_console_write("ELF: запуск CPL3 пока доступен только на x86_64\n");
#endif
        return;
    }

    if (!str_eq(argv[1], "info") && !str_eq(argv[1], "load")) {
        hal_console_write("elf: неизвестная операция\n");
        return;
    }
    if (argc < 3) {
        hal_console_write("использование: elf <info|load|run> <файл>\n");
        return;
    }

    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[2], path, sizeof(path));
    elf_image_t image;
    elf_image_t *target = &image;
    if (str_eq(argv[1], "load")) {
        if (g_loaded_elf_valid) {
            hal_console_write("ELF: сначала выполните elf unload\n");
            return;
        }
        target = &g_loaded_elf;
    }

    elf_load_error_t rc = elf_runtime_load_file(path, target);
    if (rc != ELF_LOAD_OK) {
        hal_console_write("ELF: загрузка отклонена: ");
        hal_console_write(elf_load_error_string(rc));
        hal_console_putc('\n');
        return;
    }

    if (str_eq(argv[1], "load")) g_loaded_elf_valid = 1;
    hal_console_write("ELF64: статический образ\n  entry: 0x");
    put_hex64(target->entry);
    hal_console_write("\n  segments: ");
    put_dec(target->segment_count);
    hal_console_write("\n  memory: ");
    put_dec((unsigned)target->image_bytes);
    hal_console_write(" bytes\n");
    for (uint16_t i = 0; i < target->segment_count; i++) {
        const elf_segment_t *seg = &target->segments[i];
        hal_console_write("  ["); put_dec(i); hal_console_write("] vaddr=0x");
        put_hex64(seg->vaddr);
        hal_console_write(" mem="); put_dec((unsigned)seg->memsz);
        hal_console_write(" file="); put_dec((unsigned)seg->filesz);
        hal_console_write(" flags=");
        hal_console_putc((seg->flags & ELF64_PF_R) ? 'r' : '-');
        hal_console_putc((seg->flags & ELF64_PF_W) ? 'w' : '-');
        hal_console_putc((seg->flags & ELF64_PF_X) ? 'x' : '-');
        hal_console_putc('\n');
    }

    if (str_eq(argv[1], "info")) {
        elf_runtime_unload(target);
    } else {
        hal_console_write("ELF: сегменты загружены в staging-память; запуск пока недоступен (нет VM/address-space и user mode).\n");
    }
}

static int resolve_bin_elf(const char *name, char *out, size_t max) {
    size_t n = 0;
    const char *parts[3] = { "/bin/", name, ".elf" };
    for (int p = 0; p < 3; p++)
        for (size_t i = 0; parts[p][i]; i++) {
            if (n + 1 >= max) return 0;
            out[n++] = parts[p][i];
        }
    out[n] = '\0';
    return ramfs_lookup(out) != 0;
}

static int rx_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void cmd_rx(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("использование: rx <путь>\n");
        return;
    }
    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));

    static uint8_t rx_buf[16384];
    size_t rx_len = 0;
    int hi = -1;

    hal_console_write("READY\n");
    for (;;) {
        char c = hal_console_getc_blocking();
        if (c == '.') break;
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        int v = rx_hex_val(c);
        if (v < 0) continue;
        if (hi < 0) {
            hi = v;
        } else {
            if (rx_len < sizeof(rx_buf)) rx_buf[rx_len++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }

    ramfs_touch(path);
    if (ramfs_write(path, (const char *)rx_buf, rx_len) == 0) {
        hal_console_write("OK ");
        put_dec((unsigned)rx_len);
        hal_console_putc('\n');
    } else {
        hal_console_write("ERR write\n");
    }
}

static void cmd_pkg(int argc, char *argv[]) {
    if (argc >= 3 && str_eq(argv[1], "install")) {
        char path[RAMFS_MAX_PATH_LEN];
        path_resolve(argv[2], path, sizeof(path));
        if (ramfs_lookup(path)) {
            char *new_argv[4] = { argv[0], argv[1], path, 0 };
            pkg_cmd(3, new_argv);
            return;
        }
    }
    pkg_cmd(argc, argv);
}

static void cmd_zip(int argc, char *argv[]) {
    int recursive = 0;
    int i = 1;
    if (i < argc && str_eq(argv[i], "-r")) { recursive = 1; i++; }
    if (argc - i < 2) {
        hal_console_write("использование: zip [-r] <архив.zip> <файл|каталог...>\n");
        return;
    }

    static char archive[RAMFS_MAX_PATH_LEN];
    static char resolved[CMD_MAX_ARGS][RAMFS_MAX_PATH_LEN];
    const char *paths[CMD_MAX_ARGS];
    const char *names[CMD_MAX_ARGS];

    path_resolve(argv[i], archive, sizeof(archive));
    int count = 0;
    for (int k = i + 1; k < argc && count < CMD_MAX_ARGS; k++) {
        path_resolve(argv[k], resolved[count], sizeof(resolved[count]));
        paths[count] = resolved[count];
        names[count] = argv[k];
        count++;
    }
    zip_create(archive, count, paths, names, recursive);
}

static void cmd_unzip(int argc, char *argv[]) {
    int list_only = 0, overwrite = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1]) {
        if (str_eq(argv[i], "-l"))      list_only = 1;
        else if (str_eq(argv[i], "-o")) overwrite = 1;
        else break;
        i++;
    }
    if (i >= argc) {
        hal_console_write("использование: unzip [-l] [-o] <архив.zip> [каталог]\n");
        return;
    }

    static char archive[RAMFS_MAX_PATH_LEN];
    static char dest[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[i], archive, sizeof(archive));
    path_resolve(i + 1 < argc ? argv[i + 1] : ".", dest, sizeof(dest));
    unzip_extract(archive, dest, list_only, overwrite);
}

static void cmd_run(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("использование: run <программа|файл.pbin> [аргументы...]\n");
        return;
    }
    if (app_find(argv[1])) {
        app_run(argv[1], argc - 1, &argv[1]);
        return;
    }
    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));
    if (poscc_is_pbin(path) || resolve_bin_pbin(argv[1], path, sizeof(path))) {
        poscc_exec_file(path, argc - 1, &argv[1]);
        return;
    }
    hal_console_write("программа не найдена: ");
    hal_console_write(argv[1]);
    hal_console_putc('\n');
}

static void cmd_help(void) {
    hal_console_write(
        "Доступные команды:\n"
        "  ls [каталог]         - список файлов\n"
        "  cd [каталог]         - перейти в каталог (cd .., cd ~, cd /)\n"
        "  pwd                  - текущий каталог\n"
        "  mkdir <каталог>      - создать каталог\n"
        "  cat <файл>           - вывести содержимое файла\n"
        "  touch <файл>         - создать пустой файл\n"
        "  rm [-f] <путь>       - удалить файл или каталог (-f: рекурсивно)\n"
        "  mv <откуда> <куда>   - переименовать/переместить\n"
        "  clear                - очистить вывод консоли\n"
        "  echo                 - выводит текст\n"
        "  edit <файл>          - полноэкранный редактор\n"
        "                         (^S сохранить, ^Q выход, ^F поиск)\n"
        "  neofetch             - информация об устройстве\n"
        "  df                   - свободное место на диске\n"
        "  fsinfo               - состояние диска (сохранение файлов)\n"
        "  apps                 - список встроенных/сторонних программ\n"
        "  cc <f.c> [-o out]    - компилятор C (или cc -r <f.c>)\n"
        "  c++ <f.cpp> [-o out] - компилятор C++ (также cxx, g++, c++ -r)\n"
        "  pkg <cmd>            - пакетный менеджер (pkg help)\n"
        "  rx <путь>            - приём файла по UART (hex + '.')\n"
        "  run <app> [args...]  - запустить программу или .pbin\n"
        "  elf <info|load|run|unload> [файл] - ELF64 / запуск CPL3\n"
        "  sh <файл.sh> [args]  - выполнить .sh скрипт\n"
        "  cmake [-S s] [-B b]  - генерация build.ninja из CMakeLists.txt\n"
        "  ninja [-C dir]       - инкрементальная сборка по build.ninja\n"
        "  help                 - эта справка\n"
        "  ifconfig             - MAC-адрес сетевой карты\n"
        "  arping               - проверка сети (ARP к 10.0.2.2)\n"
        "  ping <ip>            - ICMP echo\n"
        "  dhcp                 - получить адрес по DHCP\n"
        "  udpsend <ip> <p> <text> - отправить UDP\n"
        "  nslookup <name>      - узнать IP-адрес по имени (DNS)\n"
        "  http <host> [path]   - HTTP GET по порту 80\n"
        "  https <host|url> [p] - HTTPS GET (TLS 1.3)\n"
        "  wget <url> [-O f]    - скачать файл по HTTP/HTTPS в RamFS\n"
        "  zip [-r] <архив> <путь...> - упаковать файлы/каталоги в ZIP\n"
        "  unzip [-l] [-o] <архив> [каталог] - распаковать/показать ZIP\n"
        "  git <clone|init|status|log> - Git-клиент (HTTPS/HTTP)\n"
        "  ssh [-p port] user@host [cmd] - SSH\n"
    );
}

static void print_prompt(void) {
    hal_console_set_color(HAL_COLOR_LIGHT_MAGENTA, HAL_COLOR_BLACK);
    if (g_cwd[0] == '/' && g_cwd[1] == '\0') {
        hal_console_write("proshivkaos> ");
    } else {
        hal_console_write("proshivkaos ");
        hal_console_write(g_cwd);
        hal_console_write("> ");
    }
    hal_console_reset_color();
}

/* Имена команд для Tab. ДЕРЖАТЬ В СИНХРОНЕ с цепочкой else-if в shell_run():
 * добавил команду — добавь её имя сюда. */
static const char *const COMMANDS[] = {
    "ls", "cd", "pwd", "mkdir", "cat", "touch", "rm", "mv", "edit", "neofetch", "df", "fsinfo",
    "apps", "cc", "c++", "cxx", "g++", "pkg", "rx", "run", "sh", "cmake", "ninja", "help",
    "clear", "echo", "zip", "unzip",
    "ifconfig", "arping", "ping", "dhcp", "udpsend", "nslookup", "http", "https", "wget", "git", "ssh",
    "wifiprobe", "wifiprepare", "wifistart", "wifirx", "wifichan"
};

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} shell_redir_t;

static void shell_capture_putc(char c, void *ctx) {
    shell_redir_t *rc = (shell_redir_t *)ctx;
    if (rc->len < rc->cap) rc->buf[rc->len++] = c;
}

static char g_shell_redir_buf[RAMFS_MAX_FILE_SIZE];
static char g_shell_redir_merge[RAMFS_MAX_FILE_SIZE];

static int split_redirect(char *line, char **out_file, int *append) {
    for (char *p = line; *p; p++) {
        if (*p == '>') {
            int is_app = (p[1] == '>');
            *p = '\0';
            char *f = p + (is_app ? 2 : 1);
            while (*f == ' ') f++;
            if (!*f) return -1;
            *out_file = f;
            char *end = f;
            while (*end && *end != ' ') end++;
            *end = '\0';
            *append = is_app;
            return 1;
        }
    }
    return 0;
}

static sh_env_t g_shell_sh;
static int shell_run_line_rc(void *user, char *line);

static void shell_sh_print(void *user, const char *s) {
    (void)user;
    hal_console_write(s);
}

static void shell_sh_sleep(void *user, uint32_t ms) {
    (void)user;
    hal_time_delay_ms(ms);
}

static void shell_sh_resolve(void *user, const char *in, char *out, size_t max) {
    (void)user;
    path_resolve(in, out, max);
}

static int shell_sh_readline(void *user, char *buf, size_t max) {
    (void)user;
    if (!max) return -1;
    size_t n = 0;
    for (;;) {
        char c = hal_console_getc();
        if (c == '\r' || c == '\n') {
            hal_console_putc('\n');
            buf[n] = '\0';
            return 0;
        }
        if ((c == '\b' || c == 127) && n > 0) {
            n--;
            hal_console_write("\b \b");
            continue;
        }
        if ((unsigned char)c >= 32 && n + 1 < max) {
            buf[n++] = c;
            hal_console_putc(c);
        }
    }
}

static void cmd_sh(int argc, char *argv[]) {
    if (argc < 2) {
        hal_console_write("использование: sh <файл.sh> [аргументы...] | sh -c <команда>\n");
        return;
    }
    if (str_eq(argv[1], "-c")) {
        if (argc < 3) {
            hal_console_write("использование: sh -c <команда>\n");
            return;
        }
        sh_eval_line(&g_shell_sh, argv[2]);
        return;
    }
    char path[RAMFS_MAX_PATH_LEN];
    path_resolve(argv[1], path, sizeof(path));
    sh_run_file(&g_shell_sh, path, argc - 1, (const char **)&argv[1]);
}

static void shell_make_buildsys_ctx(buildsys_ctx_t *bc) {
    bc->user         = 0;
    bc->cwd          = g_cwd;
    bc->print        = shell_sh_print;
    bc->exec_line    = shell_run_line_rc;
    bc->resolve_path = shell_sh_resolve;
    bc->check_cancel = 0;
}

static int exec_shell_cmd(int argc, char *argv[]) {
        if (str_eq(argv[0], "ls"))            cmd_ls(argc, argv);
        else if (str_eq(argv[0], "cd"))       cmd_cd(argc, argv);
        else if (str_eq(argv[0], "pwd"))      cmd_pwd();
        else if (str_eq(argv[0], "mkdir"))    cmd_mkdir(argc, argv);
        else if (str_eq(argv[0], "cat"))      cmd_cat(argc, argv);
        else if (str_eq(argv[0], "touch"))    cmd_touch(argc, argv);
        else if (str_eq(argv[0], "rm"))       return cmd_rm(argc, argv);
        else if (str_eq(argv[0], "mv"))       cmd_mv(argc, argv);
        else if (str_eq(argv[0], "edit"))     cmd_edit(argc, argv);
        else if (str_eq(argv[0], "neofetch")) cmd_neofetch();
        else if (str_eq(argv[0], "df"))       cmd_df();
        else if (str_eq(argv[0], "fsinfo"))   cmd_fsinfo();
        else if (str_eq(argv[0], "apps"))     cmd_apps();
        else if (str_eq(argv[0], "cc"))       cmd_cc(argc, argv);
        else if (str_eq(argv[0], "c++") || str_eq(argv[0], "cxx") || str_eq(argv[0], "g++"))
                                              cmd_cxx(argc, argv);
        else if (str_eq(argv[0], "pkg"))      cmd_pkg(argc, argv);
        else if (str_eq(argv[0], "rx"))       cmd_rx(argc, argv);
        else if (str_eq(argv[0], "run"))      cmd_run(argc, argv);
        else if (str_eq(argv[0], "zip"))      cmd_zip(argc, argv);
        else if (str_eq(argv[0], "unzip"))    cmd_unzip(argc, argv);
        else if (str_eq(argv[0], "elf"))      cmd_elf(argc, argv);
        else if (str_eq(argv[0], "sh"))       { cmd_sh(argc, argv); return g_shell_sh.last_status; }
        else if (str_eq(argv[0], "cmake"))    { buildsys_ctx_t bc; shell_make_buildsys_ctx(&bc); return cmake_main(&bc, argc, argv); }
        else if (str_eq(argv[0], "ninja"))    { buildsys_ctx_t bc; shell_make_buildsys_ctx(&bc); return ninja_main(&bc, argc, argv); }
        else if (str_eq(argv[0], "ifconfig")) cmd_ifconfig();
        else if (str_eq(argv[0], "arping"))   cmd_arping();
        else if (str_eq(argv[0], "help"))     cmd_help();
        else if (str_eq(argv[0], "clear"))    cmd_clear();
        else if (str_eq(argv[0], "echo"))    cmd_echo(argc, argv);
        else if (str_eq(argv[0], "ping")) cmd_ping(argc, argv);
        else if (str_eq(argv[0], "dhcp"))    cmd_dhcp();
        else if (str_eq(argv[0], "udpsend")) cmd_udpsend(argc, argv);
        else if (str_eq(argv[0], "nslookup")) cmd_nslookup(argc, argv);
        else if (str_eq(argv[0], "http"))     cmd_http(argc, argv);
        else if (shell_try_netcmd(argc, argv)) {}
        else if (app_find(argv[0])) {
            app_run(argv[0], argc, argv);
        } else {
            char pbin_path[RAMFS_MAX_PATH_LEN];
            path_resolve(argv[0], pbin_path, sizeof(pbin_path));
            char elf_path[RAMFS_MAX_PATH_LEN];
            if (resolve_bin_elf(argv[0], elf_path, sizeof(elf_path))) {
                char *elf_argv[CMD_MAX_ARGS];
                int n = 0;
                elf_argv[n++] = "elf";
                elf_argv[n++] = "run";
                elf_argv[n++] = elf_path;
                for (int i = 1; i < argc && n < CMD_MAX_ARGS; i++)
                    elf_argv[n++] = argv[i];
                cmd_elf(n, elf_argv);
            } else if (poscc_is_pbin(pbin_path) || resolve_bin_pbin(argv[0], pbin_path, sizeof(pbin_path))) {
                poscc_exec_file(pbin_path, argc, argv);
            } else if (sh_is_script_file(pbin_path)) {
                return sh_run_file(&g_shell_sh, pbin_path, argc, (const char **)argv);
            } else {
                hal_console_write("неизвестная команда: ");
                hal_console_write(argv[0]);
                hal_console_putc('\n');
                return 127;
            }
        }
        return 0;
}

static int shell_run_line_rc(void *user, char *line) {
    (void)user;
    char *argv[CMD_MAX_ARGS];
    char *redir_file = 0;
    int append = 0;
    int has_redir = split_redirect(line, &redir_file, &append);
    if (has_redir < 0) {
        hal_console_write("ошибка синтаксиса: укажите файл после >\n");
        return 2;
    }

    int argc = tokenize(line, argv, CMD_MAX_ARGS);
    if (argc == 0)
        return 0;

    if (has_redir == 0)
        return exec_shell_cmd(argc, argv);

    char redir_path[RAMFS_MAX_PATH_LEN];
    path_resolve(redir_file, redir_path, sizeof(redir_path));

    shell_redir_t cap = { g_shell_redir_buf, 0, sizeof(g_shell_redir_buf) };
    hal_console_set_capture(shell_capture_putc, &cap);
    int rc = exec_shell_cmd(argc, argv);
    hal_console_set_capture(0, 0);

    if (ramfs_is_dir(redir_path)) {
        hal_console_write("ошибка: это каталог\n");
        return 1;
    }

    int wr = -1;
    if (append) {
        size_t cur_len = 0;
        if (ramfs_lookup(redir_path)) {
            long r = ramfs_read(redir_path, 0, g_shell_redir_merge, sizeof(g_shell_redir_merge));
            if (r > 0) cur_len = (size_t)r;
        } else {
            ramfs_touch(redir_path);
        }
        size_t copy_len = cap.len;
        if (cur_len + copy_len > sizeof(g_shell_redir_merge))
            copy_len = sizeof(g_shell_redir_merge) - cur_len;
        for (size_t i = 0; i < copy_len; i++)
            g_shell_redir_merge[cur_len + i] = cap.buf[i];
        wr = ramfs_write(redir_path, g_shell_redir_merge, cur_len + copy_len);
    } else {
        ramfs_touch(redir_path);
        wr = ramfs_write(redir_path, cap.buf, cap.len);
    }
    if (wr != 0) {
        hal_console_write("ошибка записи в файл\n");
        return 1;
    }
    return rc;
}

/* ---------------- Главный цикл ---------------- */

void shell_run(void) {
    char line[CMD_BUF_SIZE];

    app_backend_console_init();
    apps_builtin_init();
    pkg_backend_net_init();
    sh_env_init(&g_shell_sh);
    g_shell_sh.exec_line    = shell_run_line_rc;
    g_shell_sh.print        = shell_sh_print;
    g_shell_sh.read_line    = shell_sh_readline;
    g_shell_sh.sleep_ms     = shell_sh_sleep;
    g_shell_sh.resolve_path = shell_sh_resolve;

    cmd_help();

    if (hal_net_init() != 0)
            hal_console_write("net: карта не найдена\n");
    if (hal_net_init() == 0) net_cfg_init();
    else hal_console_write("net: карта не найдена\n");

    for (;;) {
        print_prompt();
        line_read(line, CMD_BUF_SIZE, print_prompt,
                  COMMANDS, sizeof COMMANDS / sizeof COMMANDS[0]);

        g_shell_sh.exit_requested = 0;
        sh_eval_line(&g_shell_sh, line);
    }
}
