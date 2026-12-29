/* net/netcmd.c — реализация сетевых команд поверх netcore/udp/dhcp/dns/tcp.
 * Вывод — только через net_out_t, поэтому один и тот же код работает и в
 * текстовой консоли, и в окне терминала. Все ожидания внутри можно
 * прервать (см. net_set_pump в netcore.h): тогда команда печатает
 * «interrupted» и возвращается. */
#include "netcore.h"
#include "udp.h"
#include "dhcp.h"
#include "dns.h"
#include "tcp.h"
#include "ping.h"
#include "ssh.h"
#include "http.h"
#include "git.h"
#include "ramfs.h"
#include "entropy.h"
#include "netcmd.h"
#include "hal_wifi_probe.h"
#include "hal_time.h"

/* ---------------- строка-сборщик ---------------- */

typedef struct { char b[200]; size_t n; } sb_t;

static void sb_init(sb_t *s) { s->n = 0; s->b[0] = '\0'; }
static void sb_str(sb_t *s, const char *t) {
    while (*t && s->n < sizeof s->b - 1) s->b[s->n++] = *t++;
    s->b[s->n] = '\0';
}
static void sb_dec(sb_t *s, unsigned v) {
    char t[11]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n && s->n < sizeof s->b - 1) s->b[s->n++] = t[--n];
    s->b[s->n] = '\0';
}
static void sb_hex(sb_t *s, uint32_t v, int digits) {
    static const char hx[] = "0123456789abcdef";
    char t[9];
    for (int i = 0; i < digits; i++) t[i] = hx[(v >> (4 * (digits - 1 - i))) & 0xF];
    t[digits] = '\0';
    sb_str(s, t);
}
static void sb_ip(sb_t *s, const uint8_t *ip) {
    for (int i = 0; i < 4; i++) { if (i) sb_str(s, "."); sb_dec(s, ip[i]); }
}
static void sb_mac(sb_t *s, const uint8_t *m) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 6; i++) {
        char t[3] = { hx[m[i] >> 4], hx[m[i] & 15], 0 };
        if (i) sb_str(s, ":");
        sb_str(s, t);
    }
}

/* ---------------- вывод ---------------- */

static void emit(const net_out_t *o, const char *s) {
    while (*s) o->putc(o->ctx, *s++);
}

static void line(const net_out_t *o, int style, const char *s) {
    if (o->lead_nl) o->putc(o->ctx, '\n');
    if (style && o->style) o->style(o->ctx, style);
    emit(o, s);
    if (style && o->style) o->style(o->ctx, NET_STYLE_NORMAL);
    if (!o->lead_nl) o->putc(o->ctx, '\n');
    if (o->flush) o->flush(o->ctx);
}

static void info(const net_out_t *o, const char *s)  { line(o, NET_STYLE_NORMAL, s); }
static void fail(const net_out_t *o, const char *s)  { line(o, NET_STYLE_ERROR, s); }
static void say(const net_out_t *o, const sb_t *s)   { line(o, NET_STYLE_NORMAL, s->b); }

/* ---------------- разбор аргументов ---------------- */

static size_t str_len(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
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

/* Печатает «interrupted», если пользователь прервал операцию. */
static int was_interrupted(const net_out_t *o) {
    if (!net_aborted()) return 0;
    fail(o, "^C interrupted");
    return 1;
}

static void dns_error(const net_out_t *o, int r) {
    switch (r) {
    case DNS_ERR_NAME:     fail(o, "dns: bad name"); break;
    case DNS_ERR_TIMEOUT:  fail(o, "dns: no answer (run dhcp?)"); break;
    case DNS_ERR_NXDOMAIN: fail(o, "dns: no such name"); break;
    case DNS_ERR_NOADDR:   fail(o, "dns: no A record"); break;
    case DNS_ERR_NET:      fail(o, "dns: send error"); break;
    default:               fail(o, "dns: server error"); break;
    }
}

/* Имя или IP-литерал -> адрес. 0 — успех (иначе сообщение уже выведено). */
static int resolve_host(const net_out_t *o, const char *host, uint8_t ip[4]) {
    if (parse_ip(host, ip) == 0) return 0;
    int r = dns_resolve(host, ip);
    if (r == DNS_OK) return 0;
    if (!was_interrupted(o)) dns_error(o, r);
    return -1;
}

/* ---------------- команды ---------------- */

static void cmd_ifconfig(const net_out_t *o) {
    sb_t s;
    sb_init(&s); sb_str(&s, "mac : "); sb_mac(&s, net_cfg.mac); say(o, &s);
    sb_init(&s); sb_str(&s, "ip  : "); sb_ip(&s, net_cfg.ip);
    sb_str(&s, net_cfg.from_dhcp ? " (dhcp)" : " (default)"); say(o, &s);
    sb_init(&s); sb_str(&s, "mask: "); sb_ip(&s, net_cfg.mask); say(o, &s);
    sb_init(&s); sb_str(&s, "gw  : "); sb_ip(&s, net_cfg.gw);   say(o, &s);
    sb_init(&s); sb_str(&s, "dns : "); sb_ip(&s, net_cfg.dns);  say(o, &s);
}

static void cmd_arping(const net_out_t *o, int argc, char *argv[]) {
    uint8_t ip[4], mac[6];
    if (argc >= 2) {
        if (parse_ip(argv[1], ip) != 0) { fail(o, "usage: arping [a.b.c.d]"); return; }
    } else {
        net_copy(ip, net_cfg.gw, 4);
    }

    net_arp_flush();
    int r = net_arp_resolve(ip, mac);
    if (r == NET_OK) {
        sb_t s; sb_init(&s);
        sb_str(&s, "reply from "); sb_ip(&s, ip); sb_str(&s, ": "); sb_mac(&s, mac);
        say(o, &s);
    } else if (!was_interrupted(o)) {
        fail(o, r == NET_ERR_TX ? "arping: send error" : "arping: no reply");
    }
}

static void cmd_ping(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 2) { fail(o, "usage: ping <ip|name>"); return; }

    uint8_t ip[4];
    if (resolve_host(o, argv[1], ip) != 0) return;

    int ok = 0;
    for (uint16_t seq = 1; seq <= 4; seq++) {
        int r = net_ping(ip, seq);
        sb_t s; sb_init(&s);

        if (r == PING_OK) {
            ok++;
            sb_str(&s, "reply from "); sb_ip(&s, ip);
            sb_str(&s, ": seq="); sb_dec(&s, seq);
            say(o, &s);
        } else if (was_interrupted(o)) {
            return;
        } else if (r == PING_NO_ARP) {
            fail(o, "ping: no route (ARP failed)");
            return;
        } else if (r == PING_TX_ERR) {
            fail(o, "ping: send error");
            return;
        } else {
            sb_str(&s, "timeout: seq="); sb_dec(&s, seq);
            line(o, NET_STYLE_ERROR, s.b);
        }
    }

    sb_t s; sb_init(&s);
    sb_str(&s, "--- "); sb_ip(&s, ip); sb_str(&s, ": ");
    sb_dec(&s, (unsigned)ok); sb_str(&s, "/4 received");
    say(o, &s);
}

static void cmd_dhcp(const net_out_t *o) {
    info(o, "dhcp: requesting address...");
    if (dhcp_acquire() != 0) {
        if (!was_interrupted(o)) fail(o, "dhcp: no server answered");
        return;
    }
    sb_t s; sb_init(&s);
    sb_str(&s, "dhcp: got "); sb_ip(&s, net_cfg.ip);
    sb_str(&s, ", gw "); sb_ip(&s, net_cfg.gw);
    sb_str(&s, ", dns "); sb_ip(&s, net_cfg.dns);
    say(o, &s);
}

static void cmd_udpsend(const net_out_t *o, int argc, char *argv[]) {
    uint8_t ip[4];
    uint16_t port;
    if (argc < 4 || parse_ip(argv[1], ip) != 0 || parse_port(argv[2], &port) != 0) {
        fail(o, "usage: udpsend <ip> <port> <text>");
        return;
    }

    char text[128];
    size_t len = 0;
    for (int i = 3; i < argc; i++) {
        if (i > 3 && len < sizeof text - 2) text[len++] = ' ';
        for (const char *p = argv[i]; *p && len < sizeof text - 2; p++) text[len++] = *p;
    }
    text[len++] = '\n';

    int r = udp_send(ip, 40000, port, text, len);
    if (r == NET_OK)           info(o, "sent");
    else if (was_interrupted(o)) { }
    else if (r == NET_ERR_ARP) fail(o, "udpsend: no route (ARP failed)");
    else                       fail(o, "udpsend: send error");
}

static void cmd_nslookup(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 2) { fail(o, "usage: nslookup <name>"); return; }

    uint8_t ip[4];
    int r = dns_resolve(argv[1], ip);
    if (r != DNS_OK) {
        if (!was_interrupted(o)) dns_error(o, r);
        return;
    }
    sb_t s; sb_init(&s);
    sb_str(&s, argv[1]); sb_str(&s, " -> "); sb_ip(&s, ip);
    say(o, &s);
}

static void req_add(char *buf, size_t *len, size_t cap, const char *s) {
    while (*s && *len < cap - 1) buf[(*len)++] = *s++;
    buf[*len] = '\0';
}

#define HTTP_SHOW_MAX 2000

static void cmd_http(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 2) { fail(o, "usage: http <host> [path]"); return; }
    const char *host = argv[1];
    const char *path = argc > 2 ? argv[2] : "/";

    uint8_t ip[4];
    if (resolve_host(o, host, ip) != 0) return;

    sb_t s; sb_init(&s);
    sb_str(&s, "connecting to "); sb_ip(&s, ip); sb_str(&s, ":80");
    say(o, &s);

    int r = tcp_connect(ip, 80);
    if (r != TCP_OK) {
        if (!was_interrupted(o))
            fail(o, r == TCP_ERR_RESET   ? "http: port closed (RST)"
                  : r == TCP_ERR_TIMEOUT ? "http: connect timeout"
                                         : "http: connect error");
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
        if (!was_interrupted(o)) fail(o, "http: send error");
        tcp_close();
        return;
    }

    /* Тело ответа идёт «сплошным потоком» — перевод строки перед ним один. */
    if (o->lead_nl) o->putc(o->ctx, '\n');

    uint8_t buf[512];
    unsigned total = 0, shown = 0;
    int aborted = 0, err = 0;
    for (;;) {
        int n = tcp_recv(buf, sizeof buf, NET_POLL_LIMIT);
        if (n < 0) { if (net_aborted()) aborted = 1; else err = 1; break; }
        if (n == 0) break;                         /* сервер закрыл соединение */

        for (int i = 0; i < n && shown < HTTP_SHOW_MAX; i++) {
            char c = (char)buf[i];
            if (c == '\r') continue;
            o->putc(o->ctx, (c == '\n' || (c >= 32 && c < 127)) ? c : '.');
            shown++;
        }
        total += (unsigned)n;
        if (o->flush) o->flush(o->ctx);
    }
    tcp_close();

    if (!o->lead_nl) o->putc(o->ctx, '\n');
    if (aborted) { was_interrupted(o); return; }
    if (err) fail(o, "http: receive timeout/error");

    sb_init(&s);
    sb_str(&s, "--- received "); sb_dec(&s, total); sb_str(&s, " bytes");
    if (total > shown) sb_str(&s, " (first 2000 shown)");
    say(o, &s);
}

/* ---------------- https & wget ---------------- */

typedef struct {
    const net_out_t *o;
    unsigned         shown;
} https_print_ctx_t;

static int https_print_cb(void *ctx, const uint8_t *data, size_t len) {
    https_print_ctx_t *p = (https_print_ctx_t *)ctx;
    for (size_t i = 0; i < len && p->shown < HTTP_SHOW_MAX; i++) {
        char c = (char)data[i];
        if (c == '\r') continue;
        p->o->putc(p->o->ctx, (c == '\n' || (c >= 32 && c < 127)) ? c : '.');
        p->shown++;
    }
    if (p->o->flush) p->o->flush(p->o->ctx);
    return 0;
}

static void cmd_https(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 2) { fail(o, "usage: https <host|url> [path]"); return; }
    char url[320];
    size_t ul = 0;
    url[0] = '\0';
    if (str_len(argv[1]) >= 8 && argv[1][0] == 'h' && argv[1][4] == 's') {
        req_add(url, &ul, sizeof url, argv[1]);
    } else {
        req_add(url, &ul, sizeof url, "https://");
        req_add(url, &ul, sizeof url, argv[1]);
        if (argc > 2) req_add(url, &ul, sizeof url, argv[2]);
    }

    if (o->lead_nl) o->putc(o->ctx, '\n');
    https_print_ctx_t pctx = { o, 0 };
    http_resp_t resp;
    int r = http_request("GET", url, 0, 0, 0, &resp, https_print_cb, &pctx, 0, 0);
    if (!o->lead_nl) o->putc(o->ctx, '\n');

    if (r == HTTP_ERR_ABORT || net_aborted()) { was_interrupted(o); return; }
    if (r != HTTP_OK) { fail(o, http_strerror(r)); return; }

    sb_t s; sb_init(&s);
    sb_str(&s, "--- HTTP "); sb_dec(&s, (unsigned)resp.status_code);
    sb_str(&s, ", received "); sb_dec(&s, (unsigned)resp.total_len); sb_str(&s, " bytes");
    if (resp.total_len > pctx.shown) sb_str(&s, " (first 2000 shown)");
    say(o, &s);
}

static void cmd_wget(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 2) { fail(o, "usage: wget <url> [-O file]"); return; }
    const char *url = argv[1];
    char out_path[RAMFS_MAX_PATH_LEN];
    out_path[0] = '\0';

    for (int i = 2; i < argc - 1; i++) {
        if (str_eq(argv[i], "-O")) {
            const char *dst = argv[i + 1];
            size_t dl = 0;
            if (dst[0] != '/') req_add(out_path, &dl, sizeof out_path, "/");
            req_add(out_path, &dl, sizeof out_path, dst);
            break;
        }
    }
    if (!out_path[0]) {
        http_url_t u;
        if (http_parse_url(url, &u) != HTTP_OK) { fail(o, "wget: invalid URL"); return; }
        const char *last = u.path, *p = u.path;
        while (*p) { if (*p == '/' && p[1]) last = p + 1; p++; }
        if (!*last || *last == '/') last = "index.html";
        size_t dl = 0;
        req_add(out_path, &dl, sizeof out_path, "/");
        for (size_t i = 0; last[i] && last[i] != '?' && dl < sizeof out_path - 1; i++) {
            out_path[dl++] = last[i];
        }
        out_path[dl] = '\0';
    }

    uint8_t *buf = (uint8_t *)hal_mem_alloc(65536);
    if (!buf) { fail(o, "wget: out of memory"); return; }

    sb_t s; sb_init(&s);
    sb_str(&s, "wget: downloading "); sb_str(&s, url);
    say(o, &s);

    http_resp_t resp;
    int r = http_request("GET", url, 0, 0, 0, &resp, 0, 0, buf, 65536);
    if (r == HTTP_ERR_ABORT || net_aborted()) {
        hal_mem_free(buf);
        was_interrupted(o);
        return;
    }
    if (r != HTTP_OK) {
        hal_mem_free(buf);
        fail(o, http_strerror(r));
        return;
    }

    size_t save_len = resp.total_len < 65536 ? resp.total_len : 65536;
    ramfs_touch(out_path);
    int wr = ramfs_write(out_path, (const char *)buf, save_len);
    hal_mem_free(buf);
    if (wr != 0) {
        fail(o, "wget: failed to write file in RamFS");
        return;
    }

    sb_init(&s);
    sb_str(&s, "wget: saved "); sb_dec(&s, (unsigned)save_len);
    sb_str(&s, " bytes -> "); sb_str(&s, out_path);
    say(o, &s);
}


/* ---------------- ssh ---------------- */

/* Известные хосты: «хост:порт» → SHA-256 ключа. Живут только до перезагрузки. */
#define KNOWN_MAX 8
static struct { char host[48]; uint8_t hash[32]; int used; } known[KNOWN_MAX];
static int known_next;

typedef struct {
    const net_out_t *o;
    char host[48];
    int  esc;               /* состояние разбора escape-последовательностей */
} ssh_ctx_t;

static void raw(const net_out_t *o, int on) { if (o->raw_mode) o->raw_mode(o->ctx, on); }

/* Читает строку с клавиатуры. echo=0 — пароль. Возвращает длину, -1 — отмена (Ctrl+C). */
static int read_keys_line(const net_out_t *o, char *buf, size_t max, int echo) {
    size_t len = 0;
    raw(o, 1);
    for (;;) {
        net_yield();                                   /* интерфейс живёт, пока ждём нажатия */
        if (net_aborted()) { raw(o, 0); return -1; }
        int k = o->getkey(o->ctx);
        if (k < 0) continue;
        if (k == '\n' || k == '\r') break;
        if (k == 3) { raw(o, 0); return -1; }
        if (k == '\b' || k == 127) {
            if (len) { len--; if (echo) { o->putc(o->ctx, '\b'); if (o->flush) o->flush(o->ctx); } }
            continue;
        }
        if (k >= 32 && k < 127 && len < max - 1) {
            buf[len++] = (char)k;
            if (echo) { o->putc(o->ctx, (char)k); if (o->flush) o->flush(o->ctx); }
        }
    }
    raw(o, 0);
    buf[len] = '\0';
    if (!o->lead_nl) o->putc(o->ctx, '\n');            /* Enter не эхо-ится: закрываем строку сами */
    return (int)len;
}

static void prompt(const net_out_t *o, const char *text) {
    if (o->lead_nl) o->putc(o->ctx, '\n');
    emit(o, text);
    if (o->flush) o->flush(o->ctx);
}

static int cb_send(void *c, const uint8_t *d, size_t n) {
    (void)c;
    return tcp_send(d, n) == (int)n ? 0 : -1;
}

static int cb_recv(void *c, uint8_t *b, size_t max, long wait) {
    (void)c;
    int r = tcp_recv(b, max, wait);
    if (r >= 0) return r;                              /* байты или 0 — закрыто */
    return r == TCP_ERR_TIMEOUT ? SSH_RECV_TIMEOUT : -1;
}

/* Вывод удалённой стороны: наш экран не понимает escape-последовательностей,
 * поэтому они вырезаются; табуляция раскрывается пробелами. */
static void cb_put(void *c, const uint8_t *d, size_t n) {
    ssh_ctx_t *s = (ssh_ctx_t *)c;
    const net_out_t *o = s->o;
    for (size_t i = 0; i < n; i++) {
        uint8_t ch = d[i];
        switch (s->esc) {
        case 0:
            if (ch == 0x1b) s->esc = 1;
            else if (ch == '\n') o->putc(o->ctx, '\n');
            else if (ch == '\t') { for (int k = 0; k < 4; k++) o->putc(o->ctx, ' '); }
            else if (ch == 8) o->putc(o->ctx, '\b');
            else if (ch >= 32 && ch < 127) o->putc(o->ctx, (char)ch);
            else if (ch >= 0xC0) o->putc(o->ctx, '?');            /* начало многобайтового символа */
            break;                                                 /* \r, BEL и продолжения UTF-8 — пропуск */
        case 1:
            s->esc = (ch == '[') ? 2 : (ch == ']') ? 3 : (ch == '(' || ch == ')') ? 4 : 0;
            break;
        case 2: if (ch >= 0x40 && ch <= 0x7e) s->esc = 0; break;   /* CSI до финального байта */
        case 3: if (ch == 7) s->esc = 0; else if (ch == 0x1b) s->esc = 1; break;   /* OSC до BEL / ESC \ */
        default: s->esc = 0; break;
        }
    }
    if (o->flush) o->flush(o->ctx);
}

static int cb_key(void *c) {
    const net_out_t *o = ((ssh_ctx_t *)c)->o;
    return o->getkey ? o->getkey(o->ctx) : -1;
}
static int cb_abort(void *c) { (void)c; return net_aborted(); }
static void cb_log(void *c, const char *m) { info(((ssh_ctx_t *)c)->o, m); }
static int cb_entropy(void *c, uint8_t *b, size_t n) { (void)c; return hal_entropy(b, n); }
static void cb_session(void *c, int on) { raw(((ssh_ctx_t *)c)->o, on); }

static int cb_password(void *c, char *buf, size_t max) {
    const net_out_t *o = ((ssh_ctx_t *)c)->o;
    prompt(o, "password: ");
    return read_keys_line(o, buf, max, 0);
}

static int cb_confirm(void *c, const char *fp, const uint8_t hash[32]) {
    ssh_ctx_t *s = (ssh_ctx_t *)c;
    const net_out_t *o = s->o;
    sb_t m;

    for (int i = 0; i < KNOWN_MAX; i++) {
        if (!known[i].used || !str_eq(known[i].host, s->host)) continue;
        int same = 1;
        for (int k = 0; k < 32; k++) if (known[i].hash[k] != hash[k]) same = 0;
        if (same) return 1;
        fail(o, "WARNING: HOST KEY HAS CHANGED!");
        fail(o, "someone may be eavesdropping, or the server was reinstalled");
        sb_init(&m); sb_str(&m, "new key: "); sb_str(&m, fp); fail(o, m.b);
        fail(o, "host key verification failed");
        return 0;
    }

    sb_init(&m); sb_str(&m, "host "); sb_str(&m, s->host); sb_str(&m, " is not known yet");
    info(o, m.b);
    sb_init(&m); sb_str(&m, "ed25519 key: "); sb_str(&m, fp);
    info(o, m.b);
    prompt(o, "continue connecting? (yes/no) ");

    char ans[8];
    if (read_keys_line(o, ans, sizeof ans, 1) < 0 || !str_eq(ans, "yes")) return 0;

    int slot = known_next++ % KNOWN_MAX;
    known[slot].used = 1;
    for (int k = 0; k < 47 && s->host[k]; k++) { known[slot].host[k] = s->host[k]; known[slot].host[k + 1] = 0; }
    for (int k = 0; k < 32; k++) known[slot].hash[k] = hash[k];
    return 1;
}

/* ssh [-p порт] пользователь@хост [команда...] */
static void cmd_ssh(const net_out_t *o, int argc, char *argv[]) {
    if (!o->getkey) { fail(o, "ssh: keyboard input is not available here"); return; }

    uint16_t port = 22;
    int i = 1;
    if (i + 1 < argc && str_eq(argv[i], "-p")) {
        if (parse_port(argv[i + 1], &port) != 0) { fail(o, "ssh: bad port"); return; }
        i += 2;
    }
    if (i >= argc) { fail(o, "usage: ssh [-p port] user@host [command]"); return; }

    char user[40];
    const char *at = argv[i];
    size_t ul = 0;
    while (at[ul] && at[ul] != '@') ul++;
    if (!at[ul] || ul == 0 || ul >= sizeof user || str_len(at + ul + 1) == 0 || str_len(at + ul + 1) >= 40) {
        fail(o, "usage: ssh [-p port] user@host [command]");
        return;
    }
    for (size_t k = 0; k < ul; k++) user[k] = at[k];
    user[ul] = '\0';
    const char *hname = at + ul + 1;
    i++;

    char command[200];
    size_t cl = 0;
    for (; i < argc; i++) {
        if (cl && cl < sizeof command - 1) command[cl++] = ' ';
        for (const char *p = argv[i]; *p && cl < sizeof command - 1; p++) command[cl++] = *p;
    }
    command[cl] = '\0';

    uint8_t ip[4];
    if (resolve_host(o, hname, ip) != 0) return;

    sb_t s;
    sb_init(&s); sb_str(&s, "connecting to "); sb_ip(&s, ip); sb_str(&s, ":"); sb_dec(&s, port);
    say(o, &s);

    int r = tcp_connect(ip, port);
    if (r != TCP_OK) {
        if (!was_interrupted(o))
            fail(o, r == TCP_ERR_RESET   ? "ssh: connection refused"
                  : r == TCP_ERR_TIMEOUT ? "ssh: connect timeout"
                                         : "ssh: connect error");
        return;
    }

    static ssh_ctx_t ctx;
    ctx.o = o;
    ctx.esc = 0;
    sb_init(&s); sb_str(&s, hname); sb_str(&s, ":"); sb_dec(&s, port);
    for (size_t k = 0; k < sizeof ctx.host - 1 && s.b[k]; k++) { ctx.host[k] = s.b[k]; ctx.host[k + 1] = 0; }

    ssh_io_t io = { &ctx, cb_send, cb_recv, cb_put, cb_key, cb_abort, cb_log, cb_confirm,
                    cb_entropy, cb_session, cb_password };
    ssh_params_t p = { 0 };
    p.user = user;
    p.password = 0;                                    /* спросим после проверки ключа сервера */
    p.command = cl ? command : 0;
    p.pty = cl ? 0 : 1;
    p.cols = 40;                                       /* ширина экрана терминала: подстройте под gconsole */
    p.rows = 12;
    p.term = "dumb";

    r = ssh_run(&io, &p);
    tcp_close();

    if (r == SSH_OK) {
        if (!o->lead_nl) { /* строка закончилась сама */ }
        if (p.exit_status > 0) {
            sb_init(&s); sb_str(&s, "ssh: remote exit status "); sb_dec(&s, (unsigned)p.exit_status);
            say(o, &s);
        } else {
            info(o, "ssh: connection closed");
        }
    } else if (r == SSH_ERR_ABORT || net_aborted()) {
        was_interrupted(o);
    } else {
        sb_init(&s); sb_str(&s, "ssh: "); sb_str(&s, ssh_strerror(r));
        fail(o, s.b);
    }
}

/* ---------------- wifiprobe: обнаружение RTL8821CE ---------------- */

/* В сборках без драйвера (x86, arm64) — заглушка; в x86_64 её заменяет
 * arch/x86_64/rtw8821ce.c. */
__attribute__((weak)) int hal_wifi_probe(hal_wifi_probe_t *out) {
    (void)out;
    return -1;
}

__attribute__((weak)) int hal_wifi_prepare(hal_wifi_init_t *out) {
    (void)out;
    return -1;
}

__attribute__((weak)) int hal_wifi_set_channel(unsigned channel, hal_wifi_channel_t *out) {
    (void)channel; (void)out;
    return -4;
}
__attribute__((weak)) unsigned hal_wifi_current_channel(void) { return 0; }
__attribute__((weak)) int hal_wifi_rx_poll(hal_wifi_rx_handler_t handler, void *ctx, unsigned limit) {
    (void)handler; (void)ctx; (void)limit;
    return -3;
}
__attribute__((weak)) void hal_wifi_rx_stats(hal_wifi_rx_stats_t *out) {
    if (out) *out = (hal_wifi_rx_stats_t){0};
}
__attribute__((weak)) int hal_wifi_start(hal_wifi_start_status_t *out) {
    (void)out;
    return -1;
}

static void cmd_wifiprobe(const net_out_t *o) {
    hal_wifi_probe_t p;
    if (hal_wifi_probe(&p) != 0) { fail(o, "wifiprobe: not supported on this architecture"); return; }
    sb_t s;
    if (!p.found) { fail(o, "wifiprobe: no RTL8821CE (10ec:c821 / 10ec:b821) on the PCI bus"); return; }

    sb_init(&s); sb_str(&s, "RTL8821CE 10ec:"); sb_hex(&s, p.device_id, 4);
    sb_str(&s, " at pci "); sb_hex(&s, p.bus, 2); sb_str(&s, ":"); sb_hex(&s, p.dev, 2);
    sb_str(&s, "."); sb_dec(&s, p.func); say(o, &s);

    sb_init(&s); sb_str(&s, "pci cmd 0x"); sb_hex(&s, p.pci_cmd, 4);
    if (p.mem_enabled_by_us) sb_str(&s, " (memory space enabled by us)");
    say(o, &s);

    sb_init(&s); sb_str(&s, "power  : ");
    if (p.pm_state < 0) sb_str(&s, "no PM capability");
    else { sb_str(&s, "D"); sb_dec(&s, (unsigned)p.pm_state); if (p.pm_state == 3) sb_str(&s, "hot"); }
    say(o, &s);

    if (!p.bar_is_mem || p.bar2 == 0) { fail(o, "BAR2 is not a memory BAR (or not assigned)"); return; }
    sb_init(&s); sb_str(&s, "BAR2   : 0x"); sb_hex(&s, (uint32_t)(p.bar2 >> 32), 8);
    sb_hex(&s, (uint32_t)p.bar2, 8); say(o, &s);
    if (!p.mapped) { fail(o, "BAR2 mapping failed"); return; }

    sb_init(&s); sb_str(&s, "SYS_CFG1: 0x"); sb_hex(&s, p.sys_cfg1, 8); say(o, &s);
    if (!p.regs_ok) {
        fail(o, "chip does not respond (power state / ASPM?)");
        return;
    }
    sb_init(&s); sb_str(&s, "chip   : cut ");
    { char c[2] = { p.cut < 7 ? (char)('A' + p.cut) : '?', 0 }; sb_str(&s, c); }
    sb_str(&s, ", vendor "); sb_dec(&s, p.vendor);
    sb_str(&s, p.mp_chip ? ", MP" : ", test chip");
    sb_str(&s, p.rf_2t2r ? ", 2T2R" : ", 1T1R");
    if (p.ldo) sb_str(&s, ", LDO");
    say(o, &s);
}

static void cmd_wifiprepare(const net_out_t *o) {
    hal_wifi_init_t st;
    int rc = hal_wifi_prepare(&st);
    if (rc != 0) {
        sb_t e; sb_init(&e); sb_str(&e, "wifiprepare: initialization failed (code ");
        sb_dec(&e, (unsigned)(-rc)); sb_str(&e, ")"); fail(o, e.b); return;
    }
    info(o, "RTL8821CE: PCI D0, memory decode and bus mastering enabled");
    info(o, "eFuse: physical 512-byte map read and logical map decoded");
    if (st.mac_valid) {
        static const char hex[] = "0123456789abcdef";
        char line[] = "MAC: 00:00:00:00:00:00";
        for (unsigned i = 0; i < 6; i++) {
            line[5 + i * 3] = hex[st.mac[i] >> 4];
            line[6 + i * 3] = hex[st.mac[i] & 15];
        }
        info(o, line);
    } else fail(o, "eFuse MAC address is blank/invalid; check eFuse decoding");
    info(o, "RF/firmware/DMA queues are not started by this command");
}

static void cmd_wifistart(const net_out_t *o) {
    hal_wifi_start_status_t st;
    int rc = hal_wifi_start(&st);
    if (rc != 0) {
        sb_t e; sb_init(&e); sb_str(&e, "wifistart: failed at stage ");
        sb_dec(&e, (unsigned)st.failed_stage); sb_str(&e, " (code ");
        sb_dec(&e, (unsigned)(-rc)); sb_str(&e, ")"); fail(o, e.b);
        if (st.failed_stage == 4) {
            static const char *const steps[] = { "none", "send firmware page (BCN_VALID wait)",
                "DDMA copy", "section checksum", "MCU checksum flags", "firmware ready wait",
                "firmware image info" };
            static const char *const secs[] = { "DMEM", "IMEM", "EMEM" };
            sb_t f; sb_init(&f);
            sb_str(&f, "FW: step '");
            sb_str(&f, st.fw_fail_step < 7 ? steps[st.fw_fail_step] : "?");
            sb_str(&f, "' failed (sub -"); sb_dec(&f, (unsigned)(-(int)st.fw_fail_sub));
            sb_str(&f, ") in "); sb_str(&f, st.fw_fail_section < 3 ? secs[st.fw_fail_section] : "?");
            sb_str(&f, " at offset "); sb_dec(&f, st.fw_fail_offset);
            fail(o, f.b);
            sb_init(&f); sb_str(&f, "FW regs: FIFOPAGE_CTRL_2 0x"); sb_hex(&f, st.fw_reg_fifopage2, 4);
            sb_str(&f, "  DDMA_CH0CTRL 0x"); sb_hex(&f, st.fw_reg_ddma, 8); say(o, &f);
            sb_init(&f); sb_str(&f, "FW regs: MCUFW_CTRL 0x"); sb_hex(&f, st.fw_reg_mcufw, 8);
            sb_str(&f, "  FW_DBG7 0x"); sb_hex(&f, st.fw_reg_dbg7, 8); say(o, &f);
            sb_init(&f); sb_str(&f, "FW regs: TXBD_BCN_WORK 0x"); sb_hex(&f, st.fw_reg_bcn_work, 2);
            sb_str(&f, "  BCN BD psb_len 0x"); sb_hex(&f, st.fw_bd_psb_len, 4); say(o, &f);
        }
        if (st.failed_stage == 6) {
            const char *why =
                st.mac_error == -1 ? "TX FIFO page layout does not add up" :
                st.mac_error == -2 ? "AUTO_LLT did not finish (TX page table init)" :
                st.mac_error == -3 ? "H2C queue is not empty" : "unknown MAC init error";
            sb_t d; sb_init(&d); sb_str(&d, "MAC: "); sb_str(&d, why); fail(o, d.b);
            sb_init(&d); sb_str(&d, "MAC regs: CR 0x"); sb_hex(&d, st.mac_reg_cr, 4);
            sb_str(&d, "  AUTO_LLT 0x"); sb_hex(&d, st.mac_reg_llt, 8); say(o, &d);
        }
        if (st.failed_stage == 7) {
            const char *why =
                st.phy_error == HAL_WIFI_PHY_E_NOEFUSE ? "logical eFuse was not decoded" :
                st.phy_error == HAL_WIFI_PHY_E_RFE     ? "RFE option in eFuse is not supported (only 0, 2, 4, 6)" :
                st.phy_error == HAL_WIFI_PHY_E_RFTYPE  ? "chip is not 1T1R: PHY tables cover one RF path only" :
                st.phy_error == HAL_WIFI_PHY_E_NORESP  ? "BB/RF registers do not respond after power-up" :
                                                         "unknown PHY error";
            sb_t d; sb_init(&d); sb_str(&d, "PHY: "); sb_str(&d, why); fail(o, d.b);
            sb_init(&d); sb_str(&d, "PHY: cut "); sb_dec(&d, st.phy_cut);
            sb_str(&d, ", pkg "); sb_dec(&d, st.phy_pkg);
            sb_str(&d, ", RFE byte 0x"); sb_hex(&d, st.phy_rfe_full, 2); say(o, &d);
        }
        return;
    }
    info(o, st.card_active ? "RTL8821C PCIe card power sequence: ACTIVE" : "RTL8821C card power sequence not confirmed");
    info(o, st.firmware_downloaded ? "RTL8821C firmware sections transferred" : "RTL8821C firmware not transferred");
    info(o, st.firmware_ready ? "RTL8821C MCU reports firmware ready" : "RTL8821C MCU not ready");
    info(o, st.dma_rings_ready ? "PCIe TX/RX descriptor ring bases programmed; data path remains gated" : "PCIe DMA rings unavailable");
    if (st.msi_ready) {
        info(o, "PCIe MSI configured (firmware events only)");
    } else {
        sb_t m; sb_init(&m);
        sb_str(&m, "PCIe MSI not enabled, card interrupts stay masked (");
        sb_str(&m, st.msi_error == -1 ? "kernel has no APIC/MSI support yet" :
                   st.msi_error == -2 ? "card has no PCI capability list" :
                   st.msi_error == -3 ? "card has no MSI capability" : "unknown reason");
        sb_str(&m, ")");
        info(o, m.b);
    }
    if (st.phy_tables_ready) {
        sb_t p; sb_init(&p);
        sb_str(&p, "PHY: BB/RF domain powered, MAC/BB/AGC/RF tables loaded (");
        sb_dec(&p, st.phy_cfg_count); sb_str(&p, " writes)");
        info(o, p.b);
        sb_init(&p); sb_str(&p, "PHY: cut "); sb_dec(&p, st.phy_cut);
        sb_str(&p, ", pkg "); sb_dec(&p, st.phy_pkg);
        sb_str(&p, ", RFE byte 0x"); sb_hex(&p, st.phy_rfe_full, 2);
        sb_str(&p, ", crystal cap "); sb_dec(&p, st.phy_crystal_cap);
        info(o, p.b);
    } else {
        fail(o, "PHY/RF initialization did not complete");
    }
    if (st.mac_domain_ready) {
        sb_t m; sb_init(&m);
        sb_str(&m, "MAC: TX/RX DMA enabled, TX FIFO reserved from page "); sb_dec(&m, st.mac_rsvd_boundary);
        sb_str(&m, ", public queue "); sb_dec(&m, st.mac_pubq_pages); sb_str(&m, " pages, H2C queue page ");
        sb_dec(&m, st.mac_h2cq_addr);
        info(o, m.b);
        sb_init(&m); sb_str(&m, "MAC regs: CR 0x"); sb_hex(&m, st.mac_reg_cr, 4);
        sb_str(&m, "  TXDMA_PQ_MAP 0x"); sb_hex(&m, st.mac_reg_txdma_map, 4);
        sb_str(&m, "  RCR 0x"); sb_hex(&m, st.mac_reg_rcr, 8);
        info(o, m.b);
    } else {
        fail(o, "MAC initialization did not complete");
    }
    if (st.rx_path_ready)
        info(o, "RX ring polling ready: select a channel with wifichan, then run wifirx");
    else
        fail(o, "RX ring polling is not available");
    info(o, "scanning needs the antenna path (coex) and 802.11 frame parsing (not ported yet)");
}

/* ---------------- wifirx: опрос кольца приёма ---------------- */

typedef struct { const net_out_t *o; unsigned shown; } rx_dump_t;

static void rx_dump_frame(const hal_wifi_rx_frame_t *f, void *ctx) {
    rx_dump_t *d = (rx_dump_t *)ctx;
    if (d->shown >= 10) return;
    d->shown++;
    sb_t s; sb_init(&s);
    if (f->is_c2h) {
        sb_str(&s, "C2H len "); sb_dec(&s, f->len);
        if (f->len) { sb_str(&s, " id 0x"); sb_hex(&s, f->data[0], 2); }
    } else {
        sb_str(&s, "frame len "); sb_dec(&s, f->len);
        sb_str(&s, " rate "); sb_dec(&s, f->rate);
        if (f->has_signal) {
            sb_str(&s, " signal ");
            if (f->signal_dbm < 0) { sb_str(&s, "-"); sb_dec(&s, (unsigned)(-(int)f->signal_dbm)); }
            else sb_dec(&s, (unsigned)f->signal_dbm);
            sb_str(&s, " dBm");
        }
        if (f->len >= 2) {
            unsigned fc = (unsigned)f->data[0] | ((unsigned)f->data[1] << 8);
            static const char *const types[] = { "mgmt", "ctrl", "data", "ext" };
            sb_str(&s, " fc 0x"); sb_hex(&s, fc, 4);
            sb_str(&s, " ("); sb_str(&s, types[(fc >> 2) & 3u]);
            sb_str(&s, " subtype "); sb_dec(&s, (fc >> 4) & 0xFu); sb_str(&s, ")");
        }
        if (f->crc_err) sb_str(&s, " CRC-ERR");
    }
    say(d->o, &s);
}

static void cmd_wifirx(const net_out_t *o, int argc, char *argv[]) {
    unsigned secs = 2;
    if (argc >= 2) {
        secs = 0;
        for (const char *p = argv[1]; *p; p++) {
            if (*p < '0' || *p > '9') { fail(o, "usage: wifirx [seconds 1..30]"); return; }
            secs = secs * 10 + (unsigned)(*p - '0');
            if (secs > 1000) break;
        }
        if (secs < 1 || secs > 30) { fail(o, "usage: wifirx [seconds 1..30]"); return; }
    }

    rx_dump_t d = { o, 0 };
    const uint64_t end = hal_time_ms() + (uint64_t)secs * 1000u;
    int polled = 0;
    do {
        int n = hal_wifi_rx_poll(rx_dump_frame, &d, 16);
        if (n == -3) { fail(o, "wifirx: not supported on this architecture"); return; }
        if (n == -1) { fail(o, "wifirx: RX path is not ready (run wifistart first)"); return; }
        if (n == -2) { fail(o, "wifirx: card does not respond (RX ring index out of range)"); return; }
        polled++;
        if (n == 0) hal_time_delay_ms(1);
    } while (hal_time_ms() < end);

    hal_wifi_rx_stats_t st;
    hal_wifi_rx_stats(&st);
    sb_t s; sb_init(&s);
    unsigned chan = hal_wifi_current_channel();
    if (chan) { sb_str(&s, "channel "); sb_dec(&s, chan); }
    else sb_str(&s, "channel not selected (use wifichan)");
    say(o, &s);
    sb_init(&s);
    sb_str(&s, "RX ring: elements "); sb_dec(&s, st.elements); sb_str(&s, ", frames "); sb_dec(&s, st.frames);
    sb_str(&s, ", C2H "); sb_dec(&s, st.c2h); sb_str(&s, ", CRC errors "); sb_dec(&s, st.crc_err);
    say(o, &s);
    sb_init(&s);
    sb_str(&s, "RX ring: invalid "); sb_dec(&s, st.invalid); sb_str(&s, ", oversized "); sb_dec(&s, st.oversized);
    sb_str(&s, ", tag errors "); sb_dec(&s, st.tag_errors); sb_str(&s, ", bad index "); sb_dec(&s, st.bad_hw_index);
    say(o, &s);
    sb_init(&s);
    sb_str(&s, "RX ring: read index "); sb_dec(&s, st.rp); sb_str(&s, ", hardware index "); sb_dec(&s, st.hw_idx);
    sb_str(&s, ", next tag "); sb_dec(&s, st.tag); sb_str(&s, ", polls "); sb_dec(&s, (unsigned)polled);
    say(o, &s);
}

/* ---------------- wifichan: выбор канала ---------------- */

static void cmd_wifichan(const net_out_t *o, int argc, char *argv[]) {
    unsigned ch = 0;
    if (argc >= 2) {
        for (const char *p = argv[1]; *p; p++) {
            if (*p < '0' || *p > '9' || ch > 1000) { ch = 0; break; }
            ch = ch * 10 + (unsigned)(*p - '0');
        }
    }
    if (ch == 0) { fail(o, "usage: wifichan <1..14, 36..64, 100..144, 149..177>"); return; }

    hal_wifi_channel_t c;
    int rc = hal_wifi_set_channel(ch, &c);
    if (rc == -4) { fail(o, "wifichan: not supported on this architecture"); return; }
    if (rc == -1) { fail(o, "wifichan: radio is not ready (run wifistart first)"); return; }
    if (rc == -2) { fail(o, "wifichan: invalid channel"); return; }
    if (rc != 0)  { fail(o, "wifichan: card does not respond"); return; }

    sb_t s; sb_init(&s);
    sb_str(&s, "channel "); sb_dec(&s, c.channel); sb_str(&s, c.band5 ? " (5 GHz)" : " (2.4 GHz)");
    sb_str(&s, ", 20 MHz: radio reports channel "); sb_dec(&s, c.rf18 & 0xFFu);
    say(o, &s);
    sb_init(&s); sb_str(&s, "RF18 0x"); sb_hex(&s, c.rf18, 5); sb_str(&s, "  RXPSEL 0x"); sb_hex(&s, c.rxpsel, 8);
    sb_str(&s, "  RFECTL 0x"); sb_hex(&s, c.rfectl, 8); say(o, &s);
    sb_init(&s); sb_str(&s, "CLKTRK 0x"); sb_hex(&s, c.clktrk, 8); sb_str(&s, "  CCK_CHECK 0x"); sb_hex(&s, c.cck_check, 2);
    say(o, &s);
    if ((c.rf18 & 0xFFu) != c.channel) fail(o, "wifichan: the radio did not accept the channel");
}

/* ---------------- таблица и вход ---------------- */

static const char *const NAMES[] = {
    "ifconfig", "arping", "ping", "dhcp", "udpsend", "nslookup", "http", "https", "wget", "git", "ssh",
    "wifiprobe", "wifiprepare", "wifistart", "wifirx", "wifichan"
};

size_t netcmd_count(void) { return sizeof NAMES / sizeof NAMES[0]; }
const char *netcmd_name(size_t i) { return i < netcmd_count() ? NAMES[i] : 0; }

int netcmd_is(const char *name) {
    for (size_t i = 0; i < netcmd_count(); i++)
        if (str_eq(name, NAMES[i])) return 1;
    return 0;
}

int netcmd_exec(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 1 || !netcmd_is(argv[0])) return 0;

    net_abort_clear();
    const char *c = argv[0];
    if      (str_eq(c, "ifconfig")) cmd_ifconfig(o);
    else if (str_eq(c, "arping"))   cmd_arping(o, argc, argv);
    else if (str_eq(c, "ping"))     cmd_ping(o, argc, argv);
    else if (str_eq(c, "dhcp"))     cmd_dhcp(o);
    else if (str_eq(c, "udpsend"))  cmd_udpsend(o, argc, argv);
    else if (str_eq(c, "nslookup")) cmd_nslookup(o, argc, argv);
    else if (str_eq(c, "http"))     cmd_http(o, argc, argv);
    else if (str_eq(c, "https"))    cmd_https(o, argc, argv);
    else if (str_eq(c, "wget"))     cmd_wget(o, argc, argv);
    else if (str_eq(c, "git"))      git_cmd(o, argc, argv);
    else if (str_eq(c, "ssh"))      cmd_ssh(o, argc, argv);
    else if (str_eq(c, "wifiprobe")) cmd_wifiprobe(o);
    else if (str_eq(c, "wifiprepare")) cmd_wifiprepare(o);
    else if (str_eq(c, "wifistart")) cmd_wifistart(o);
    else if (str_eq(c, "wifirx"))    cmd_wifirx(o, argc, argv);
    else if (str_eq(c, "wifichan"))  cmd_wifichan(o, argc, argv);
    return 1;
}
