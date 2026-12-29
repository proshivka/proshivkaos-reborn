#include "client.h"
#include "protocol.h"

#include <proshivkaos/syscall.h>
#include <proshivkaos/ini.h>

#define CONFIG_BUFFER_SIZE 8192u
#define INPUT_BUFFER_SIZE  4096u
#define RX_BUFFER_SIZE     JMSG_JSON_BUFFER

static jmsg_client_t g_client;

static void out_bytes(const char *s, size_t n) {
    while (n) {
        long w = pos_write(POS_STDOUT_FILENO, s, n);
        if (w <= 0) return;
        s += (size_t)w;
        n -= (size_t)w;
    }
}
static void out(const char *s) {
    size_t n = 0; if (s) while (s[n]) ++n;
    out_bytes(s ? s : "", n);
}
static void err(const char *s) {
    size_t n = 0; if (s) while (s[n]) ++n;
    while (n) {
        long w = pos_write(POS_STDERR_FILENO, s, n);
        if (w <= 0) return;
        s += (size_t)w; n -= (size_t)w;
    }
}
static void out_u32(uint32_t value) {
    char b[11]; size_t n = 0;
    do { b[n++] = (char)('0' + value % 10u); value /= 10u; } while (value && n < sizeof(b));
    while (n) out_bytes(&b[--n], 1);
}
static int streq(const char *a, const char *b) {
    size_t i = 0;
    if (!a || !b) return 0;
    while (a[i] && a[i] == b[i]) ++i;
    return a[i] == b[i];
}
static size_t str_len(const char *s) {
    size_t n = 0; if (s) while (s[n]) ++n; return n;
}
static int copy_string(char *dst, size_t cap, const char *src) {
    size_t n = str_len(src);
    if (!dst || !src || !cap || n >= cap) return -1;
    for (size_t i = 0; i <= n; ++i) dst[i] = src[i];
    return 0;
}
static void copy_default(char *dst, size_t cap, const char *src) {
    (void)copy_string(dst, cap, src);
}
static int read_file(const char *path, char *buffer, size_t cap) {
    long fd = pos_open(path, POS_O_RDONLY);
    if (fd < 0) return -1;
    size_t used = 0;
    while (used + 1 < cap) {
        long n = pos_read((int)fd, buffer + used, cap - used - 1);
        if (n < 0) { (void)pos_close((int)fd); return -1; }
        if (n == 0) break;
        used += (size_t)n;
    }
    (void)pos_close((int)fd);
    if (used + 1 == cap) return -2;
    buffer[used] = '\0';
    return (int)used;
}
static void config_defaults(jmsg_config_t *cfg) {
    copy_default(cfg->host, sizeof(cfg->host), "127.0.0.1");
    copy_default(cfg->path, sizeof(cfg->path), "/ws");
    cfg->port = 8080;
    cfg->use_tls = 0;
    cfg->nickname[0] = '\0';
    cfg->max_message_bytes = JMSG_MAX_MESSAGE_BYTES;
}
static int load_config(const char *path, jmsg_config_t *cfg) {
    static char text[CONFIG_BUFFER_SIZE];
    pos_ini_t ini;
    int n = read_file(path, text, sizeof(text));
    if (n < 0) return n;
    if (pos_ini_parse(&ini, text) != 0) {
        out("Invalid INI configuration at line ");
        out_u32((uint32_t)ini.error_line);
        out(".\n");
        return -1;
    }
    const char *v = pos_ini_get(&ini, "connection", "host");
    if (v && copy_string(cfg->host, sizeof(cfg->host), v) != 0) return -1;
    v = pos_ini_get(&ini, "connection", "path");
    if (v && copy_string(cfg->path, sizeof(cfg->path), v) != 0) return -1;
    int64_t port;
    if (pos_ini_get_int(&ini, "connection", "port", &port) == 0) {
        if (port < 1 || port > 65535) return -1;
        cfg->port = (uint16_t)port;
    }
    int tls;
    if (pos_ini_get_bool(&ini, "connection", "tls", &tls) == 0)
        cfg->use_tls = tls;
    v = pos_ini_get(&ini, "user", "nickname");
    if (v && copy_string(cfg->nickname, sizeof(cfg->nickname), v) != 0) return -1;
    int64_t max;
    if (pos_ini_get_int(&ini, "client", "max_message_bytes", &max) == 0) {
        if (max < 1 || max > JMSG_MAX_MESSAGE_BYTES) return -1;
        cfg->max_message_bytes = (size_t)max;
    }
    return 0;
}
static void help(void) {
    out("Available commands:\n");
    out("  /help   - show this help message\n");
    out("  /clear  - clear terminal screen\n");
    out("  /quit   - exit chat\n");
}
static void clear_screen(void) {
    /* Newlines work on the built-in text console without an ANSI parser. */
    for (unsigned i = 0; i < 48; ++i) out("\n");
}
static void prompt(const char *nick) {
    out("["); out(nick); out("] > ");
}
static int read_line(char *out_line, size_t capacity) {
    size_t used = 0;
    size_t overflow = 0;
    if (!out_line || capacity == 0) return -1;
    out("Choose nickname: ");
    for (;;) {
        char c;
        long n = pos_read(POS_STDIN_FILENO, &c, 1);
        if (n < 0) return -1;
        if (n == 0) continue;
        if (c == '\n') { out("\n"); break; }
        if (c == '\r') continue;
        if (c == 8 || c == 127) {
            if (overflow) --overflow;
            else if (used) { --used; out("\b \b"); }
            continue;
        }
        if (used + 1 < capacity) {
            out_bytes(&c, 1);
            out_line[used++] = c;
        } else {
            ++overflow;
            out("\a");
        }
    }
    out_line[used] = '\0';
    return overflow ? -2 : 0;
}
static void print_time_prefix(const char *time) {
    if (time && str_len(time) >= 19 && time[10] == 'T') {
        out("["); out_bytes(time + 11, 8); out("] ");
    } else {
        out("[--:--:--] ");
    }
}
static void print_server_message(const char *wire, size_t length) {
    static jmsg_json_t json;
    static char type[32], nick[64], text[RX_BUFFER_SIZE], time[64], server[128];
    if (jmsg_json_parse(&json, wire, length) != 0 ||
        jmsg_json_get_string(&json, "type", type, sizeof(type)) != 0) {
        out("[jmsg] Invalid JSON message received.\n");
        return;
    }
    (void)jmsg_json_get_string(&json, "nick", nick, sizeof(nick));
    (void)jmsg_json_get_string(&json, "text", text, sizeof(text));
    (void)jmsg_json_get_string(&json, "time", time, sizeof(time));
    (void)jmsg_json_get_string(&json, "server", server, sizeof(server));
    print_time_prefix(time);
    if (streq(type, "welcome")) {
        out("*** Welcome to ");
        out(server[0] ? server : "jmsg");
        out("! Connected");
        if (nick[0]) { out(" as "); out(nick); }
        out("\n");
        if (text[0]) { out(text); out("\n"); }
    } else if (streq(type, "message")) {
        out("<"); out(nick[0] ? nick : "?"); out("> ");
        out(text); out("\n");
    } else if (streq(type, "system")) {
        out("*** "); out(text); out("\n");
    } else if (streq(type, "error")) {
        out("*** ERROR: "); out(text); out("\n");
    } else {
        out("*** "); out(type); out(": "); out(text); out("\n");
    }
}
static int process_line(jmsg_client_t *client, const jmsg_config_t *cfg,
                        const char *nick, char *line) {
    size_t n = str_len(line);
    while (n && (line[n - 1] == '\r' || line[n - 1] == '\n')) line[--n] = '\0';
    if (!n) return 0;
    if (streq(line, "/help")) { help(); return 0; }
    if (streq(line, "/clear")) { clear_screen(); return 0; }
    if (streq(line, "/quit")) return 1;
    if (line[0] == '/') { out("Unknown command. Use /help.\n"); return 0; }
    if (jmsg_validate_text(line, cfg->max_message_bytes) != 0) {
        out("Message must contain 1-"); out_u32((uint32_t)cfg->max_message_bytes);
        out(" bytes and must not contain line breaks.\n");
        return 0;
    }
    if (jmsg_client_send_message(client, line) != POS_WS_OK) {
        out("Failed to send message.\n");
        return 1;
    }
    (void)nick;
    return 0;
}
static int connect_and_join(jmsg_client_t *client, jmsg_config_t *cfg) {
    out("Connecting to ");
    out(cfg->use_tls ? "wss://" : "ws://");
    out(cfg->host); out(":"); out_u32(cfg->port); out(cfg->path);
    out(" as "); out(cfg->nickname); out("...\n");
    if (cfg->use_tls) {
        out("WARNING: current TLS API does not authenticate server certificates.\n");
    }
    int rc = jmsg_client_connect(client, cfg);
    if (rc < 0) {
        out("Connection failed (error ");
        if (rc < 0) out("-");
        out_u32((uint32_t)(rc < 0 ? -rc : rc)); out(").\n");
        return -1;
    }
    rc = jmsg_client_send_join(client, cfg->nickname);
    if (rc < 0) { out("Failed to send join message.\n"); return -1; }

    static char rx[RX_BUFFER_SIZE];
    static jmsg_json_t json;
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        size_t length = 0;
        rc = jmsg_client_receive(client, rx, sizeof(rx) - 1, &length, 10000);
        if (rc == POS_WS_TEXT) {
            rx[length] = '\0';
            char type[32];
            if (jmsg_json_parse(&json, rx, length) == 0 &&
                jmsg_json_get_string(&json, "type", type, sizeof(type)) == 0) {
                print_server_message(rx, length);
                if (streq(type, "welcome")) return 0;
                if (streq(type, "error")) return -1;
            }
        } else if (rc == POS_WS_CONTROL) {
            continue;
        } else {
            out("Timed out waiting for server welcome.\n");
            return -1;
        }
    }
    out("Server did not send a welcome message.\n");
    return -1;
}
static int chat_loop(jmsg_client_t *client, const jmsg_config_t *cfg) {
    static char line[INPUT_BUFFER_SIZE];
    static char incoming[RX_BUFFER_SIZE];
    char readbuf[256];
    size_t line_used = 0;
    int overflow = 0;
    struct pos_pollfd fds[2];
    fds[0].fd = POS_STDIN_FILENO; fds[0].events = POS_POLLIN;
    fds[1].fd = client->stream.fd; fds[1].events = POS_POLLIN;
    prompt(cfg->nickname);
    for (;;) {
        fds[0].revents = 0; fds[1].revents = 0;
        long ready = pos_poll(fds, 2, -1);
        if (ready < 0) { out("Input/network poll failed.\n"); return -1; }
        if (fds[1].revents & (POS_POLLIN | POS_POLLHUP | POS_POLLERR)) {
            for (;;) {
                size_t received = 0;
                int rc = jmsg_client_receive(client, incoming, sizeof(incoming) - 1,
                                             &received, -1);
                if (rc == POS_WS_TEXT) {
                    incoming[received] = '\0';
                    out("\n");
                    print_server_message(incoming, received);
                    prompt(cfg->nickname);
                    out_bytes(line, line_used);
                } else if (rc == POS_WS_BINARY) {
                    out("\n[jmsg] Binary message ignored.\n");
                    prompt(cfg->nickname);
                    out_bytes(line, line_used);
                } else if (rc == POS_WS_CONTROL) {
                    /* Ping was answered automatically; pong can be ignored. */
                } else if (rc == POS_WS_CLOSED) {
                    out("Connection closed by server.\n");
                    return 1;
                } else {
                    out("Connection lost (WebSocket error ");
                    out_u32((uint32_t)(-rc)); out(").\n");
                    return 1;
                }
                /* A TLS record may contain more than one WebSocket frame.
                 * Drain the decrypted tail before sleeping in poll again. */
                if (!client->use_tls || client->tls.pt_off >= client->tls.pt_len)
                    break;
            }
        }
        if (fds[0].revents & POS_POLLIN) {
            long got = pos_read(POS_STDIN_FILENO, readbuf, sizeof(readbuf));
            if (got < 0) { out("Input error.\n"); return -1; }
            for (long i = 0; i < got; ++i) {
                char c = readbuf[i];
                if (c == '\n') {
                    line[line_used] = '\0';
                    if (overflow) out("Input line is too long.\n");
                    else if (process_line(client, cfg, cfg->nickname, line)) return 0;
                    line_used = 0; overflow = 0;
                    prompt(cfg->nickname);
                } else if (c == 8 || c == 127) {
                    if (line_used) { --line_used; out("\b \b"); }
                } else if (c != '\r') {
                    if (line_used + 1 < sizeof(line)) {
                        line[line_used++] = c;
                        out_bytes(&c, 1);
                    } else {
                        overflow = 1;
                        out("\a");
                    }
                }
            }
        }
    }
}
static void usage(void) {
    out("jmsg - proshivkaOS CLI chat client\n");
    out("Usage: jmsg [config.ini] [nickname]\n");
}

int main(int argc, char **argv) {
    jmsg_config_t config;
    jmsg_client_t *client = &g_client;
    config_defaults(&config);
    if (argc > 1 && (streq(argv[1], "--help") || streq(argv[1], "-h"))) {
        usage(); return 0;
    }
    const char *config_path = argc > 1 ? argv[1] : "/etc/jmsg.ini";
    int cfg_rc = load_config(config_path, &config);
    if (cfg_rc < 0 && argc == 1) {
        cfg_rc = load_config("./jmsg.ini", &config);
    }
    if (cfg_rc == -2) {
        err("jmsg: configuration file is too large\n"); return 2;
    }
    if (argc > 2) {
        if (copy_string(config.nickname, sizeof(config.nickname), argv[2]) != 0) {
            err("jmsg: nickname is too long\n"); return 2;
        }
    }
    if (!config.nickname[0]) {
        int input_rc = read_line(config.nickname, sizeof(config.nickname));
        if (input_rc == -2) {
            err("jmsg: nickname is too long (maximum 32 UTF-8 bytes)\n");
            return 2;
        }
        if (input_rc != 0) return 2;
    }
    if (jmsg_validate_nick(config.nickname) != 0) {
        err("jmsg: nickname must be 1-32 UTF-8 bytes and use letters, digits, '_' or '-'\n");
        return 2;
    }
    if (cfg_rc < 0) out("Configuration not found; using built-in defaults.\n");

    int rc = connect_and_join(client, &config);
    if (rc != 0) { jmsg_client_close(client); return 1; }
    rc = chat_loop(client, &config);
    jmsg_client_close(client);
    return rc < 0 ? 1 : 0;
}
