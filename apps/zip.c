/* apps/zip.c — zip/unzip для proshivkaOS.
 *
 * ZIP32: zip создаёт стандартные архивы со Stored (без сжатия) записями;
 * unzip читает Stored и Deflate (метод 8), включая динамические Huffman-коды.
 * Архив и распакованные файлы пишутся потоково в RamFS, поэтому размер
 * ограничивается возможностями RamFS/диска, а не размером буфера в ОЗУ.
 * ZIP64, шифрование и многотомные архивы не поддерживаются.
 */
#include "zip.h"
#include "ramfs.h"
#include "hal.h"
#include "app_api.h"

#define ZIP_NAME_MAX       RAMFS_MAX_PATH_LEN
#define ZIP_CDIR_CAP       (RAMFS_MAX_ENTRIES * (46u + ZIP_NAME_MAX))
#define ZIP_IO_CHUNK       1024u
#define ZIP_IN_CHUNK       512u
#define ZIP_OUT_CHUNK      1024u
#define ZIP_EOCD_MAX       65557u
#define ZIP_SIG_LOCAL      0x04034B50u
#define ZIP_SIG_CENTRAL    0x02014B50u
#define ZIP_SIG_EOCD       0x06054B50u
#define ZIP_SIG_DESCRIPTOR 0x08074B50u

static uint8_t g_zip_cdir[ZIP_CDIR_CAP];
static uint32_t g_zip_cdir_size;
static uint16_t g_zip_entries;
static uint32_t g_zip_position;
static const char *g_zip_archive;
static int g_zip_error;

typedef struct {
    char path[RAMFS_MAX_PATH_LEN];
    char name[ZIP_NAME_MAX];
} zip_node_t;
static zip_node_t g_zip_stack[RAMFS_MAX_ENTRIES];
static size_t g_zip_stack_count;

static size_t z_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int z_eq(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static void z_copy(char *dst, const char *src, size_t max) {
    size_t i = 0;
    if (!max) return;
    while (src && src[i] && i + 1 < max) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void z_put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}

static void z_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint16_t z_get16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t z_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t z_crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc;
}

/* Вывод идёт через app_api, а не напрямую в hal_console: в GUI/тач-профиле
 * терминал подменяет консольный бэкенд на gconsole, и сообщения zip/unzip
 * попадают туда же, куда вывод остальных команд. */
static void z_print(const char *s) { app_print(s); }

static void z_print_u32(uint32_t v) {
    char b[16]; size_t n = 0;
    if (!v) { z_print("0"); return; }
    while (v && n < sizeof b) { b[n++] = (char)('0' + v % 10u); v /= 10u; }
    while (n) app_putc(b[--n]);
}

static int z_read_exact(const char *path, uint32_t off, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        long n = ramfs_read(path, (size_t)off + done, p + done, len - done);
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static int z_stream_write(const void *p, size_t n) {
    if (n == 0) return 0;
    if (g_zip_position > 0xFFFFFFFFu - n) return -1;
    if (ramfs_stream_write(p, n) != 0) return -1;
    g_zip_position += (uint32_t)n;
    return 0;
}

/* Приводит имя источника к относительному имени внутри архива. */
static int z_archive_name(const char *in, char *out, size_t max, int directory) {
    size_t n = 0;
    if (!in || !in[0] || !max) return -1;
    while (*in == '/') in++;
    while (in[0] == '.' && in[1] == '/') in += 2;
    while (*in) {
        char c = *in++;
        if (c == '\\') c = '/';
        if (n + 2 >= max) return -1;
        out[n++] = c;
    }
    while (n && out[n - 1] == '/') n--;
    if (!n) return -1;
    if (directory) out[n++] = '/';
    out[n] = '\0';
    /* Запретим имена, которые потом невозможно безопасно распаковать. */
    for (size_t i = 0, start = 0; i <= n; i++) {
        if (out[i] == '/' || out[i] == '\0') {
            size_t len = i - start;
            if (len == 2 && out[start] == '.' && out[start + 1] == '.') return -1;
            if (len == 1 && out[start] == '.') return -1;
            start = i + 1;
        }
        if (out[i] == ':') return -1;
    }
    return 0;
}

static int z_cdir_add(const char *name, uint32_t crc, uint32_t csize,
                      uint32_t usize, uint32_t local_off, int is_dir,
                      uint16_t flags) {
    size_t nl = z_strlen(name);
    size_t need = 46 + nl;
    if (!nl || nl > 0xFFFFu || g_zip_entries >= RAMFS_MAX_ENTRIES ||
        need > ZIP_CDIR_CAP - g_zip_cdir_size)
        return -1;
    uint8_t *p = &g_zip_cdir[g_zip_cdir_size];
    for (size_t i = 0; i < need; i++) p[i] = 0;
    z_put32(p + 0, ZIP_SIG_CENTRAL);
    z_put16(p + 4, 20);             /* version made by */
    z_put16(p + 6, 20);             /* version needed */
    z_put16(p + 8, flags);
    z_put16(p + 10, 0);            /* Stored */
    z_put16(p + 12, 0);            /* DOS time */
    z_put16(p + 14, 0x0021);       /* 1980-01-01 */
    z_put32(p + 16, crc);
    z_put32(p + 20, csize);
    z_put32(p + 24, usize);
    z_put16(p + 28, (uint16_t)nl);
    z_put16(p + 30, 0);            /* extra length */
    z_put16(p + 32, 0);            /* comment length */
    z_put16(p + 34, 0);            /* disk number */
    z_put16(p + 36, 0);            /* internal attrs */
    z_put32(p + 38, is_dir ? 0x10u : 0u);
    z_put32(p + 42, local_off);
    for (size_t i = 0; i < nl; i++) p[46 + i] = (uint8_t)name[i];
    g_zip_cdir_size += (uint32_t)need;
    g_zip_entries++;
    return 0;
}

static int z_add_file(const char *abs_path, const char *archive_name) {
    const ramfs_file_t *f = ramfs_lookup(abs_path);
    if (!f || f->is_dir) return -1;
    if (z_strlen(archive_name) >= ZIP_NAME_MAX) return -1;

    uint32_t local_off = g_zip_position;
    uint8_t h[30];
    for (size_t i = 0; i < sizeof h; i++) h[i] = 0;
    z_put32(h + 0, ZIP_SIG_LOCAL);
    z_put16(h + 4, 20);
    z_put16(h + 6, 0x0008);         /* data descriptor follows */
    z_put16(h + 8, 0);              /* Stored */
    z_put16(h + 10, 0);
    z_put16(h + 12, 0x0021);
    z_put16(h + 26, (uint16_t)z_strlen(archive_name));
    if (z_stream_write(h, sizeof h) != 0 ||
        z_stream_write(archive_name, z_strlen(archive_name)) != 0) return -1;

    uint8_t buf[ZIP_IO_CHUNK];
    size_t off = 0;
    uint32_t crc = 0xFFFFFFFFu;
    while (off < f->size) {
        size_t want = f->size - off;
        if (want > sizeof buf) want = sizeof buf;
        long n = ramfs_read(abs_path, off, buf, want);
        if (n <= 0) return -1;
        crc = z_crc32_update(crc, buf, (size_t)n);
        if (z_stream_write(buf, (size_t)n) != 0) return -1;
        off += (size_t)n;
    }
    crc = ~crc;

    uint8_t dd[16];
    z_put32(dd + 0, ZIP_SIG_DESCRIPTOR);
    z_put32(dd + 4, crc);
    z_put32(dd + 8, (uint32_t)f->size);
    z_put32(dd + 12, (uint32_t)f->size);
    if (z_stream_write(dd, sizeof dd) != 0) return -1;
    return z_cdir_add(archive_name, crc, (uint32_t)f->size,
                      (uint32_t)f->size, local_off, 0, 0x0008);
}

static int z_add_dir(const char *abs_path, const char *archive_name) {
    g_zip_stack_count = 0;
    z_copy(g_zip_stack[0].path, abs_path, sizeof g_zip_stack[0].path);
    z_copy(g_zip_stack[0].name, archive_name, sizeof g_zip_stack[0].name);
    g_zip_stack_count = 1;

    while (g_zip_stack_count) {
        zip_node_t node = g_zip_stack[--g_zip_stack_count];
        const ramfs_file_t *f = ramfs_lookup(node.path);
        if (!f) return -1;
        if (!f->is_dir) {
            if (z_eq(node.path, g_zip_archive)) continue;
            if (z_add_file(node.path, node.name) != 0) return -1;
            continue;
        }

        size_t nl = z_strlen(node.name);
        if (nl == 0 || nl >= ZIP_NAME_MAX) return -1;
        if (node.name[nl - 1] != '/') {
            if (nl + 1 >= ZIP_NAME_MAX) return -1;
            node.name[nl++] = '/';
            node.name[nl] = '\0';
        }

        uint32_t local_off = g_zip_position;
        uint8_t h[30];
        for (size_t i = 0; i < sizeof h; i++) h[i] = 0;
        z_put32(h + 0, ZIP_SIG_LOCAL);
        z_put16(h + 4, 20);
        z_put16(h + 6, 0);
        z_put16(h + 8, 0);
        z_put16(h + 12, 0x0021);
        z_put16(h + 26, (uint16_t)nl);
        if (z_stream_write(h, sizeof h) != 0 || z_stream_write(node.name, nl) != 0)
            return -1;
        if (z_cdir_add(node.name, 0, 0, 0, local_off, 1, 0) != 0) return -1;

        const ramfs_file_t *items[RAMFS_MAX_ENTRIES];
        size_t count = ramfs_list_dir(node.path, items, RAMFS_MAX_ENTRIES);
        for (size_t i = 0; i < count; i++) {
            if (z_eq(items[i]->path, g_zip_archive)) continue;
            if (g_zip_stack_count >= RAMFS_MAX_ENTRIES) return -1;
            zip_node_t *child = &g_zip_stack[g_zip_stack_count];
            size_t ap = z_strlen(node.path), an = nl, cn = z_strlen(items[i]->name);
            if (ap + cn + 2 >= sizeof child->path || an + cn + 1 >= sizeof child->name)
                return -1;
            z_copy(child->path, node.path, sizeof child->path);
            if (ap > 1) child->path[ap++] = '/';
            for (size_t k = 0; k < cn; k++) child->path[ap++] = items[i]->name[k];
            child->path[ap] = '\0';
            z_copy(child->name, node.name, sizeof child->name);
            for (size_t k = 0; k < cn; k++) child->name[an++] = items[i]->name[k];
            child->name[an] = '\0';
            g_zip_stack_count++;
        }
    }
    return 0;
}

int zip_create(const char *archive, int item_count,
               const char *const *paths, const char *const *names,
               int recursive) {
    if (!archive || item_count <= 0 || !paths || !names) {
        z_print("zip: usage: zip [-r] <archive.zip> <file|directory...>\n");
        return 2;
    }
    const ramfs_file_t *existing = ramfs_lookup(archive);
    if (existing && existing->is_dir) {
        z_print("zip: destination is a directory\n");
        return 1;
    }
    if (existing) ramfs_rm_force(archive);
    if (ramfs_stream_begin(archive) != 0) {
        z_print("zip: cannot create archive\n");
        return 1;
    }

    g_zip_archive = archive;
    g_zip_error = 0;
    g_zip_cdir_size = 0;
    g_zip_entries = 0;
    g_zip_position = 0;

    for (int i = 0; i < item_count; i++) {
        const ramfs_file_t *f = ramfs_lookup(paths[i]);
        char name[ZIP_NAME_MAX];
        if (!f) {
            z_print("zip: not found: "); z_print(paths[i]); z_print("\n");
            g_zip_error = 1; break;
        }
        if (z_archive_name(names[i], name, sizeof name, f->is_dir) != 0) {
            z_print("zip: invalid entry name: "); z_print(names[i]); z_print("\n");
            g_zip_error = 1; break;
        }
        if (f->is_dir) {
            if (!recursive) {
                z_print("zip: directory requires -r: "); z_print(paths[i]); z_print("\n");
                g_zip_error = 1; break;
            }
            if (z_add_dir(paths[i], name) != 0) { g_zip_error = 1; break; }
        } else {
            if (z_add_file(paths[i], name) != 0) { g_zip_error = 1; break; }
        }
    }

    if (!g_zip_error) {
        uint32_t cd_off = g_zip_position;
        if (z_stream_write(g_zip_cdir, g_zip_cdir_size) != 0) g_zip_error = 1;
        if (!g_zip_error) {
            uint8_t e[22];
            for (size_t i = 0; i < sizeof e; i++) e[i] = 0;
            z_put32(e + 0, ZIP_SIG_EOCD);
            z_put16(e + 8, g_zip_entries);
            z_put16(e + 10, g_zip_entries);
            z_put32(e + 12, g_zip_cdir_size);
            z_put32(e + 16, cd_off);
            if (z_stream_write(e, sizeof e) != 0) g_zip_error = 1;
        }
    }

    if (g_zip_error || ramfs_stream_end() != 0) {
        ramfs_stream_abort();
        z_print("zip: archive creation failed (check RamFS space and paths)\n");
        return 1;
    }
    z_print("created: "); z_print(archive); z_print(" (");
    z_print_u32(g_zip_entries); z_print(" entries, ");
    z_print_u32(g_zip_position); z_print(" bytes)\n");
    return 0;
}

/* ---------------- ZIP input and raw DEFLATE decoder ---------------- */
typedef struct {
    const char *path;
    uint32_t start;
    uint32_t length;
    uint32_t fetched;
    uint8_t buf[ZIP_IN_CHUNK];
    size_t pos, used;
} zip_input_t;

static int zi_byte(zip_input_t *in) {
    if (in->pos >= in->used) {
        if (in->fetched >= in->length) return -1;
        size_t want = in->length - in->fetched;
        if (want > sizeof in->buf) want = sizeof in->buf;
        long n = ramfs_read(in->path, (size_t)in->start + in->fetched, in->buf, want);
        if (n <= 0) return -1;
        in->fetched += (uint32_t)n;
        in->pos = 0;
        in->used = (size_t)n;
    }
    return in->buf[in->pos++];
}

typedef struct {
    zip_input_t *in;
    uint32_t bits;
    int bit_count;
    int error;
} zip_bits_t;

static int zb_read(zip_bits_t *br, int n) {
    if (n == 0) return 0;
    while (br->bit_count < n) {
        int b = zi_byte(br->in);
        if (b < 0) { br->error = 1; return -1; }
        br->bits |= (uint32_t)b << br->bit_count;
        br->bit_count += 8;
    }
    uint32_t mask = (1u << n) - 1u;
    int v = (int)(br->bits & mask);
    br->bits >>= n;
    br->bit_count -= n;
    return v;
}

static void zb_align(zip_bits_t *br) {
    int drop = br->bit_count & 7;
    br->bits >>= drop;
    br->bit_count -= drop;
}

typedef struct {
    uint16_t counts[16];
    uint16_t symbols[288];
} zip_huff_t;

static int zh_build(zip_huff_t *h, const uint8_t *lens, int n) {
    for (int i = 0; i < 16; i++) h->counts[i] = 0;
    for (int i = 0; i < n; i++) {
        if (lens[i] > 15) return -1;
        h->counts[lens[i]]++;
    }
    h->counts[0] = 0;
    uint16_t offs[16], sum = 0;
    offs[0] = 0;
    for (int b = 1; b <= 15; b++) { offs[b] = sum; sum += h->counts[b]; }
    for (int i = 0; i < n; i++) if (lens[i]) h->symbols[offs[lens[i]]++] = (uint16_t)i;
    return 0;
}

static int zh_decode(zip_bits_t *br, const zip_huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        int bit = zb_read(br, 1);
        if (bit < 0) return -1;
        code |= bit;
        int count = h->counts[len];
        if (code - count < first) {
            int at = index + (code - first);
            if (at < 0 || at >= 288) return -1;
            return h->symbols[at];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

typedef struct {
    uint8_t window[32768];
    uint32_t win_pos;
    uint32_t total;
    uint32_t expected;
    uint32_t crc;
    uint8_t out[ZIP_OUT_CHUNK];
    size_t out_used;
} zip_output_t;

static zip_output_t g_zip_output;

static int zo_flush(zip_output_t *o) {
    if (!o->out_used) return 0;
    if (ramfs_stream_write(o->out, o->out_used) != 0) return -1;
    o->out_used = 0;
    return 0;
}

static int zo_push(zip_output_t *o, uint8_t b) {
    if (o->total >= o->expected) return -1;
    o->window[o->win_pos] = b;
    o->win_pos = (o->win_pos + 1u) & 32767u;
    o->out[o->out_used++] = b;
    o->crc = z_crc32_update(o->crc, &b, 1);
    o->total++;
    if (o->out_used == sizeof o->out) return zo_flush(o);
    return 0;
}

static int z_inflate_raw(zip_input_t *in, uint32_t expected_size, uint32_t *crc_out) {
    static const uint16_t len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,
        131,163,195,227,258
    };
    static const uint8_t len_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

    zip_bits_t br = { in, 0, 0, 0 };
    zip_output_t *out = &g_zip_output;
    for (size_t i = 0; i < sizeof *out; i++) ((uint8_t *)out)[i] = 0;
    out->expected = expected_size;
    out->crc = 0xFFFFFFFFu;

    int final = 0;
    do {
        int bfinal = zb_read(&br, 1);
        int btype = zb_read(&br, 2);
        if (bfinal < 0 || btype < 0) return -1;
        final = bfinal;
        if (btype == 0) {
            zb_align(&br);
            int len0 = zb_read(&br, 8), len1 = zb_read(&br, 8);
            int n0 = zb_read(&br, 8), n1 = zb_read(&br, 8);
            if (len0 < 0 || len1 < 0 || n0 < 0 || n1 < 0) return -1;
            uint16_t len = (uint16_t)(len0 | (len1 << 8));
            uint16_t nlen = (uint16_t)(n0 | (n1 << 8));
            if ((uint16_t)~len != nlen) return -1;
            for (uint32_t i = 0; i < len; i++) {
                int b = zb_read(&br, 8);
                if (b < 0 || zo_push(out, (uint8_t)b) != 0) return -1;
            }
        } else if (btype == 1 || btype == 2) {
            zip_huff_t lit, dist;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i <= 143; i++) ll[i] = 8;
                for (int i = 144; i <= 255; i++) ll[i] = 9;
                for (int i = 256; i <= 279; i++) ll[i] = 7;
                for (int i = 280; i <= 287; i++) ll[i] = 8;
                for (int i = 0; i < 32; i++) dl[i] = 5;
                if (zh_build(&lit, ll, 288) || zh_build(&dist, dl, 32)) return -1;
            } else {
                int hlit = zb_read(&br, 5), hdist = zb_read(&br, 5), hclen = zb_read(&br, 4);
                if (hlit < 0 || hdist < 0 || hclen < 0) return -1;
                hlit += 257; hdist += 1; hclen += 4;
                if (hlit > 286 || hdist > 32 || hclen > 19) return -1;
                uint8_t cl[19];
                for (int i = 0; i < 19; i++) cl[i] = 0;
                for (int i = 0; i < hclen; i++) {
                    int v = zb_read(&br, 3);
                    if (v < 0) return -1;
                    cl[cl_order[i]] = (uint8_t)v;
                }
                zip_huff_t ch;
                if (zh_build(&ch, cl, 19) != 0) return -1;
                uint8_t lens[318];
                int total = hlit + hdist, at = 0;
                while (at < total) {
                    int sym = zh_decode(&br, &ch);
                    if (sym < 0) return -1;
                    if (sym < 16) {
                        lens[at++] = (uint8_t)sym;
                    } else {
                        int rep, val = 0;
                        if (sym == 16) {
                            if (at == 0) return -1;
                            val = lens[at - 1];
                            int x = zb_read(&br, 2); if (x < 0) return -1;
                            rep = 3 + x;
                        } else if (sym == 17) {
                            int x = zb_read(&br, 3); if (x < 0) return -1;
                            rep = 3 + x;
                        } else if (sym == 18) {
                            int x = zb_read(&br, 7); if (x < 0) return -1;
                            rep = 11 + x;
                        } else return -1;
                        if (at + rep > total) return -1;
                        while (rep--) lens[at++] = (uint8_t)val;
                    }
                }
                if (zh_build(&lit, lens, hlit) != 0 ||
                    zh_build(&dist, lens + hlit, hdist) != 0) return -1;
            }

            for (;;) {
                int sym = zh_decode(&br, &lit);
                if (sym < 0) return -1;
                if (sym < 256) {
                    if (zo_push(out, (uint8_t)sym) != 0) return -1;
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) return -1;
                    int le = zb_read(&br, len_extra[li]);
                    if (le < 0) return -1;
                    uint32_t length = len_base[li] + (uint32_t)le;
                    int ds = zh_decode(&br, &dist);
                    if (ds < 0 || ds >= 30) return -1;
                    int de = zb_read(&br, dist_extra[ds]);
                    if (de < 0) return -1;
                    uint32_t distance = dist_base[ds] + (uint32_t)de;
                    if (!distance || distance > 32768 || distance > out->total) return -1;
                    for (uint32_t k = 0; k < length; k++) {
                        uint8_t b = out->window[(out->win_pos - distance) & 32767u];
                        if (zo_push(out, b) != 0) return -1;
                    }
                }
            }
        } else {
            return -1;
        }
        if (br.error) return -1;
    } while (!final);

    if (out->total != expected_size || zo_flush(out) != 0) return -1;
    *crc_out = ~out->crc;
    return 0;
}

/* Безопасное имя из ZIP: абсолютные пути, '..' и drive-prefix запрещены. */
static int z_safe_name(const uint8_t *raw, size_t raw_len, char *out,
                       size_t max, int *is_dir) {
    if (!raw_len || raw_len >= max || !max) return -1;
    char tmp[ZIP_NAME_MAX];
    if (raw_len >= sizeof tmp) return -1;
    for (size_t i = 0; i < raw_len; i++) {
        char c = (char)raw[i];
        if (c == '\\') c = '/';
        if (c == ':' || c == '\0') return -1;
        tmp[i] = c;
    }
    tmp[raw_len] = '\0';
    if (tmp[0] == '/') return -1;
    *is_dir = raw_len && tmp[raw_len - 1] == '/';

    size_t op = 0, i = 0;
    while (i < raw_len) {
        while (i < raw_len && tmp[i] == '/') i++;
        size_t start = i;
        while (i < raw_len && tmp[i] != '/') i++;
        size_t n = i - start;
        if (!n) continue;
        if (n == 1 && tmp[start] == '.') continue;
        if (n == 2 && tmp[start] == '.' && tmp[start + 1] == '.') return -1;
        if (op && op + 1 < max) out[op++] = '/';
        if (op + n >= max) return -1;
        for (size_t k = 0; k < n; k++) out[op++] = tmp[start + k];
    }
    if (!op) return -1;
    if (*is_dir && op + 1 < max) out[op++] = '/';
    out[op] = '\0';
    return 0;
}

static int z_join_path(const char *base, const char *name, char *out, size_t max) {
    size_t n = z_strlen(base), m = z_strlen(name), p = 0;
    if (n == 0 || m == 0 || n + m + 2 > max) return -1;
    for (size_t i = 0; i < n; i++) out[p++] = base[i];
    if (p > 1 && out[p - 1] == '/') p--;
    if (p == 0 || out[p - 1] != '/') out[p++] = '/';
    for (size_t i = 0; i < m && p + 1 < max; i++) out[p++] = name[i];
    out[p] = '\0';
    return 0;
}

static int z_mkdir_parents(const char *path, int include_last) {
    char tmp[RAMFS_MAX_PATH_LEN];
    size_t n = z_strlen(path);
    if (!n || n >= sizeof tmp) return -1;
    z_copy(tmp, path, sizeof tmp);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (!ramfs_lookup(tmp) && ramfs_mkdir(tmp) != 0) return -1;
            else if (ramfs_lookup(tmp) && !ramfs_is_dir(tmp)) return -1;
            tmp[i] = '/';
        }
    }
    if (include_last) {
        if (!ramfs_lookup(tmp)) return ramfs_mkdir(tmp);
        return ramfs_is_dir(tmp) ? 0 : -1;
    }
    return 0;
}

static int z_find_eocd(const char *archive, uint32_t size, uint8_t eocd[22],
                       uint32_t *cd_off, uint32_t *cd_size, uint16_t *entries) {
    static uint8_t tail[ZIP_EOCD_MAX];
    size_t n = size < ZIP_EOCD_MAX ? size : ZIP_EOCD_MAX;
    if (n < 22 || z_read_exact(archive, size - (uint32_t)n, tail, n) != 0) return -1;
    for (size_t pos = n - 22 + 1; pos-- > 0;) {
        if (z_get32(tail + pos) != ZIP_SIG_EOCD) continue;
        uint16_t comment = z_get16(tail + pos + 20);
        if (pos + 22u + comment > n) continue;
        if (z_get16(tail + pos + 4) != 0 || z_get16(tail + pos + 6) != 0) return -1;
        if (z_get16(tail + pos + 8) != z_get16(tail + pos + 10)) return -1;
        for (size_t i = 0; i < 22; i++) eocd[i] = tail[pos + i];
        *entries = z_get16(tail + pos + 10);
        *cd_size = z_get32(tail + pos + 12);
        *cd_off = z_get32(tail + pos + 16);
        return 0;
    }
    return -1;
}

int unzip_extract(const char *archive, const char *destination,
                  int list_only, int overwrite) {
    const ramfs_file_t *af = ramfs_lookup(archive);
    if (!af || af->is_dir) {
        z_print("unzip: archive not found\n");
        return 1;
    }
    if (!ramfs_is_dir(destination)) {
        z_print("unzip: destination directory not found\n");
        return 1;
    }
    uint8_t eocd[22];
    uint32_t cd_off = 0, cd_size = 0;
    uint16_t entries = 0;
    if (af->size > 0xFFFFFFFFu || z_find_eocd(archive, (uint32_t)af->size,
                                              eocd, &cd_off, &cd_size, &entries) != 0 ||
        (uint64_t)cd_off + cd_size > af->size) {
        z_print("unzip: invalid ZIP archive\n");
        return 1;
    }

    uint32_t pos = cd_off;
    int errors = 0;
    for (uint16_t index = 0; index < entries; index++) {
        uint8_t h[46];
        if (z_read_exact(archive, pos, h, sizeof h) != 0 || z_get32(h) != ZIP_SIG_CENTRAL) {
            z_print("unzip: corrupt central directory\n");
            return 1;
        }
        uint16_t flags = z_get16(h + 8), method = z_get16(h + 10);
        uint32_t crc_expected = z_get32(h + 16);
        uint32_t csize = z_get32(h + 20), usize = z_get32(h + 24);
        uint16_t nlen = z_get16(h + 28), xlen = z_get16(h + 30), clen = z_get16(h + 32);
        uint32_t local_off = z_get32(h + 42);
        uint64_t next64 = (uint64_t)pos + 46u + nlen + xlen + clen;
        if (next64 > (uint64_t)cd_off + cd_size || nlen == 0 || nlen >= ZIP_NAME_MAX) {
            z_print("unzip: invalid central entry\n"); return 1;
        }
        uint8_t raw_name[ZIP_NAME_MAX];
        if (z_read_exact(archive, pos + 46, raw_name, nlen) != 0) return 1;
        pos = (uint32_t)next64;

        char entry[ZIP_NAME_MAX], out_path[RAMFS_MAX_PATH_LEN];
        int is_dir = 0;
        if (z_safe_name(raw_name, nlen, entry, sizeof entry, &is_dir) != 0) {
            z_print("unzip: unsafe entry path rejected\n"); errors++; continue;
        }
        if (list_only) {
            z_print(entry);
            if (!is_dir) { z_print("  "); z_print_u32(usize); z_print(" bytes"); }
            z_print("\n");
            continue;
        }
        if ((flags & 1u) || (method != 0 && method != 8)) {
            z_print("unzip: unsupported encryption/compression: "); z_print(entry); z_print("\n");
            errors++; continue;
        }
        if (z_join_path(destination, entry, out_path, sizeof out_path) != 0) {
            z_print("unzip: path too long: "); z_print(entry); z_print("\n"); errors++; continue;
        }
        if (is_dir) {
            if (z_mkdir_parents(out_path, 1) != 0) { z_print("unzip: cannot create directory\n"); errors++; }
            continue;
        }
        if (z_mkdir_parents(out_path, 0) != 0) { z_print("unzip: cannot create parent directory\n"); errors++; continue; }
        const ramfs_file_t *old = ramfs_lookup(out_path);
        if (old) {
            if (old->is_dir || !overwrite) {
                z_print("unzip: exists, skipped: "); z_print(out_path); z_print("\n");
                continue;
            }
            ramfs_rm_force(out_path);
        }

        uint8_t local[30];
        if (z_read_exact(archive, local_off, local, sizeof local) != 0 ||
            z_get32(local) != ZIP_SIG_LOCAL) {
            z_print("unzip: bad local header: "); z_print(entry); z_print("\n"); errors++; continue;
        }
        uint16_t lname = z_get16(local + 26), lextra = z_get16(local + 28);
        uint64_t data_off64 = (uint64_t)local_off + 30u + lname + lextra;
        if (data_off64 + csize > af->size || data_off64 > 0xFFFFFFFFu) {
            z_print("unzip: entry exceeds archive bounds: "); z_print(entry); z_print("\n"); errors++; continue;
        }
        uint32_t data_off = (uint32_t)data_off64;
        if (ramfs_stream_begin(out_path) != 0) {
            z_print("unzip: cannot create file: "); z_print(out_path); z_print("\n"); errors++; continue;
        }

        uint32_t crc = 0;
        int rc = 0;
        if (method == 0) {
            if (csize != usize) rc = -1;
            uint8_t buf[ZIP_IO_CHUNK];
            uint32_t off = 0, state = 0xFFFFFFFFu;
            while (rc == 0 && off < csize) {
                size_t want = csize - off;
                if (want > sizeof buf) want = sizeof buf;
                long n = ramfs_read(archive, (size_t)data_off + off, buf, want);
                if (n <= 0) { rc = -1; break; }
                state = z_crc32_update(state, buf, (size_t)n);
                if (ramfs_stream_write(buf, (size_t)n) != 0) { rc = -1; break; }
                off += (uint32_t)n;
            }
            crc = ~state;
        } else {
            zip_input_t in;
            in.path = archive; in.start = data_off; in.length = csize;
            in.fetched = 0; in.pos = in.used = 0;
            rc = z_inflate_raw(&in, usize, &crc);
        }

        if (rc != 0 || crc != crc_expected) {
            ramfs_stream_abort();
            z_print("unzip: data/CRC error: "); z_print(entry); z_print("\n"); errors++;
            continue;
        }
        if (ramfs_stream_end() != 0) {
            ramfs_stream_abort();
            z_print("unzip: write failed: "); z_print(entry); z_print("\n"); errors++;
            continue;
        }
        z_print("  extracted: "); z_print(entry); z_print("\n");
    }
    if (list_only) return 0;
    if (errors) {
        z_print("unzip: completed with "); z_print_u32((uint32_t)errors); z_print(" error(s)\n");
        return 1;
    }
    z_print("unzip: done ( "); z_print_u32(entries); z_print(" entries )\n");
    return 0;
}
