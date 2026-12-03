/* net/git.c — клиент Git (Smart HTTP поверх HTTPS/TLS 1.3 и HTTP) для proshivkaOS.
 *
 * Поддерживает:
 *   - git clone <url> [dir]   (скачивает refs + packfile, распаковывает zlib/DEFLATE,
 *                              разворачивает дерево коммита HEAD в RamFS)
 *   - git init [dir]          (инициализирует .git в RamFS)
 *   - git status [dir]        (показывает ветку и файлы в каталоге)
 *   - git log [dir]           (показывает журнал коммита)
 */
#include "git.h"
#include "http.h"
#include "ramfs.h"
#include "hal.h"

/* ---------------- Мелкие утилиты ---------------- */

static size_t g_strlen(const char *s) { size_t n = 0; while (s && s[n]) n++; return n; }

static int g_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static int g_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        if (!a[i]) return 0;
    }
    return 0;
}

static void g_strcpy(char *dst, const char *src, size_t max) {
    if (!dst || max == 0) return;
    size_t i = 0;
    while (src && src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void g_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static void g_memset(void *dst, uint8_t v, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = v;
}

static void g_append(char *dst, size_t *len, size_t max, const char *s) {
    while (*s && *len < max - 1) dst[(*len)++] = *s++;
    dst[*len] = '\0';
}

static void g_emit(const net_out_t *o, const char *s) {
    while (*s) o->putc(o->ctx, *s++);
}

static void g_line(const net_out_t *o, int style, const char *s) {
    if (o->lead_nl) o->putc(o->ctx, '\n');
    if (style && o->style) o->style(o->ctx, style);
    g_emit(o, s);
    if (style && o->style) o->style(o->ctx, NET_STYLE_NORMAL);
    if (!o->lead_nl) o->putc(o->ctx, '\n');
    if (o->flush) o->flush(o->ctx);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int parse_hex40(const char *s, uint8_t out[20]) {
    for (int i = 0; i < 20; i++) {
        int hi = hex_val(s[i * 2]);
        int lo = hex_val(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

/* ---------------- Компактный SHA-1 для хешей объектов Git ---------------- */

static uint32_t rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static void git_sha1_obj(const char *type, const uint8_t *data, size_t len, uint8_t out[20]) {
    char hdr[48];
    size_t hl = 0;
    g_append(hdr, &hl, sizeof hdr, type);
    g_append(hdr, &hl, sizeof hdr, " ");
    char dec[16]; int dn = 0;
    size_t v = len;
    do { dec[dn++] = (char)('0' + (v % 10u)); v /= 10u; } while (v);
    while (dn > 0 && hl < sizeof hdr - 1) hdr[hl++] = dec[--dn];
    hdr[hl++] = '\0';

    uint32_t h[5] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u };
    uint8_t blk[64];
    size_t fill = 0;
    uint64_t total_bits = ((uint64_t)hl + (uint64_t)len) * 8u;

    /* Пропускаем сначала hdr, потом data через блочный цикл */
    for (int pass = 0; pass < 2; pass++) {
        const uint8_t *p = (pass == 0) ? (const uint8_t *)hdr : data;
        size_t n = (pass == 0) ? hl : len;
        for (size_t i = 0; i < n; i++) {
            blk[fill++] = p[i];
            if (fill == 64) {
                uint32_t w[80];
                for (int t = 0; t < 16; t++) {
                    w[t] = ((uint32_t)blk[t*4] << 24) | ((uint32_t)blk[t*4+1] << 16) |
                           ((uint32_t)blk[t*4+2] << 8) | blk[t*4+3];
                }
                for (int t = 16; t < 80; t++) w[t] = rol32(w[t-3] ^ w[t-8] ^ w[t-14] ^ w[t-16], 1);
                uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4];
                for (int t = 0; t < 80; t++) {
                    uint32_t f, k;
                    if (t < 20)      { f = (b & c) | ((~b) & d); k = 0x5a827999u; }
                    else if (t < 40) { f = b ^ c ^ d;            k = 0x6ed9eba1u; }
                    else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
                    else             { f = b ^ c ^ d;            k = 0xca62c1d6u; }
                    uint32_t tmp = rol32(a, 5) + f + e + k + w[t];
                    e = d; d = c; c = rol32(b, 30); b = a; a = tmp;
                }
                h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e;
                fill = 0;
            }
        }
    }

    blk[fill++] = 0x80;
    if (fill > 56) {
        while (fill < 64) blk[fill++] = 0;
        uint32_t w[80];
        for (int t = 0; t < 16; t++)
            w[t] = ((uint32_t)blk[t*4] << 24) | ((uint32_t)blk[t*4+1] << 16) |
                   ((uint32_t)blk[t*4+2] << 8) | blk[t*4+3];
        for (int t = 16; t < 80; t++) w[t] = rol32(w[t-3] ^ w[t-8] ^ w[t-14] ^ w[t-16], 1);
        uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4];
        for (int t = 0; t < 80; t++) {
            uint32_t f, k;
            if (t < 20)      { f = (b & c) | ((~b) & d); k = 0x5a827999u; }
            else if (t < 40) { f = b ^ c ^ d;            k = 0x6ed9eba1u; }
            else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
            else             { f = b ^ c ^ d;            k = 0xca62c1d6u; }
            uint32_t tmp = rol32(a, 5) + f + e + k + w[t];
            e = d; d = c; c = rol32(b, 30); b = a; a = tmp;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e;
        fill = 0;
    }
    while (fill < 56) blk[fill++] = 0;
    for (int i = 0; i < 8; i++) blk[56 + i] = (uint8_t)(total_bits >> ((7 - i) * 8));
    uint32_t w[80];
    for (int t = 0; t < 16; t++)
        w[t] = ((uint32_t)blk[t*4] << 24) | ((uint32_t)blk[t*4+1] << 16) |
               ((uint32_t)blk[t*4+2] << 8) | blk[t*4+3];
    for (int t = 16; t < 80; t++) w[t] = rol32(w[t-3] ^ w[t-8] ^ w[t-14] ^ w[t-16], 1);
    uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4];
    for (int t = 0; t < 80; t++) {
        uint32_t f, k;
        if (t < 20)      { f = (b & c) | ((~b) & d); k = 0x5a827999u; }
        else if (t < 40) { f = b ^ c ^ d;            k = 0x6ed9eba1u; }
        else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
        else             { f = b ^ c ^ d;            k = 0xca62c1d6u; }
        uint32_t tmp = rol32(a, 5) + f + e + k + w[t];
        e = d; d = c; c = rol32(b, 30); b = a; a = tmp;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e;

    for (int i = 0; i < 5; i++) {
        out[i*4]   = (uint8_t)(h[i] >> 24);
        out[i*4+1] = (uint8_t)(h[i] >> 16);
        out[i*4+2] = (uint8_t)(h[i] >> 8);
        out[i*4+3] = (uint8_t)h[i];
    }
}

/* ---------------- Распаковка zlib / DEFLATE (RFC 1950 + 1951) ---------------- */

typedef struct {
    const uint8_t *in;
    size_t   in_len;
    size_t   byte_pos;
    uint32_t bit_buf;
    int      bit_cnt;
} bit_reader_t;

static void br_fill(bit_reader_t *br, int n) {
    while (br->bit_cnt < n && br->byte_pos < br->in_len) {
        br->bit_buf |= (uint32_t)br->in[br->byte_pos++] << br->bit_cnt;
        br->bit_cnt += 8;
    }
}

static uint32_t br_bits(bit_reader_t *br, int n) {
    if (n == 0) return 0;
    br_fill(br, n);
    uint32_t v = br->bit_buf & ((1u << n) - 1u);
    br->bit_buf >>= n;
    br->bit_cnt -= n;
    return v;
}

static void br_align(bit_reader_t *br) {
    int drop = br->bit_cnt & 7;
    br->bit_buf >>= drop;
    br->bit_cnt -= drop;
}

typedef struct {
    uint16_t counts[16];
    uint16_t symbols[288];
} huff_t;

static int huff_build(huff_t *h, const uint8_t *lens, int num_syms) {
    g_memset(h->counts, 0, sizeof h->counts);
    for (int i = 0; i < num_syms; i++) {
        if (lens[i] > 15) return -1;
        h->counts[lens[i]]++;
    }
    h->counts[0] = 0;
    uint16_t offs[16];
    offs[0] = 0;
    uint16_t sum = 0;
    for (int b = 1; b <= 15; b++) {
        offs[b] = sum;
        sum += h->counts[b];
    }
    for (int i = 0; i < num_syms; i++) {
        if (lens[i]) h->symbols[offs[lens[i]]++] = (uint16_t)i;
    }
    return 0;
}

static int huff_decode(bit_reader_t *br, const huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= (int)br_bits(br, 1);
        int count = h->counts[len];
        if (code - count < first) return h->symbols[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inflate_zlib(const uint8_t *in, size_t in_len, size_t *in_consumed,
                        uint8_t *out, size_t out_cap, size_t *out_len) {
    if (in_len < 6) return -1;
    uint8_t cmf = in[0], flg = in[1];
    if ((cmf & 0x0f) != 8 || (((uint16_t)cmf << 8) | flg) % 31 != 0) return -1;

    bit_reader_t br = { in, in_len, 2, 0, 0 };
    if (flg & 0x20) { br.byte_pos += 4; if (br.byte_pos > in_len) return -1; }

    static const uint16_t len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const uint8_t len_ext[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_ext[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    size_t op = 0;
    int bfinal = 0;
    do {
        bfinal = (int)br_bits(&br, 1);
        uint32_t btype = br_bits(&br, 2);
        if (btype == 0) {
            br_align(&br);
            /* Возвращаем неиспользованные полные байты из bit_buf */
            while (br.bit_cnt >= 8) { br.byte_pos--; br.bit_cnt -= 8; }
            if (br.byte_pos + 4 > in_len) return -1;
            uint16_t len = (uint16_t)(in[br.byte_pos] | (in[br.byte_pos + 1] << 8));
            uint16_t nlen = (uint16_t)(in[br.byte_pos + 2] | (in[br.byte_pos + 3] << 8));
            br.byte_pos += 4;
            if ((uint16_t)~len != nlen || br.byte_pos + len > in_len || op + len > out_cap) return -1;
            g_memcpy(&out[op], &in[br.byte_pos], len);
            op += len;
            br.byte_pos += len;
        } else if (btype == 1 || btype == 2) {
            huff_t lit_h, dist_h;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i <= 143; i++) ll[i] = 8;
                for (int i = 144; i <= 255; i++) ll[i] = 9;
                for (int i = 256; i <= 279; i++) ll[i] = 7;
                for (int i = 280; i <= 287; i++) ll[i] = 8;
                for (int i = 0; i < 32; i++) dl[i] = 5;
                huff_build(&lit_h, ll, 288);
                huff_build(&dist_h, dl, 32);
            } else {
                int hlit  = (int)br_bits(&br, 5) + 257;
                int hdist = (int)br_bits(&br, 5) + 1;
                int hclen = (int)br_bits(&br, 4) + 4;
                uint8_t cl[19];
                g_memset(cl, 0, sizeof cl);
                for (int i = 0; i < hclen; i++) cl[cl_order[i]] = (uint8_t)br_bits(&br, 3);
                huff_t cl_h;
                if (huff_build(&cl_h, cl, 19) != 0) return -1;

                uint8_t lens[320];
                g_memset(lens, 0, sizeof lens);
                int idx = 0, total = hlit + hdist;
                while (idx < total) {
                    int sym = huff_decode(&br, &cl_h);
                    if (sym < 0) return -1;
                    if (sym < 16) {
                        lens[idx++] = (uint8_t)sym;
                    } else {
                        int rep = 0; uint8_t val = 0;
                        if (sym == 16) {
                            if (idx == 0) return -1;
                            val = lens[idx - 1]; rep = 3 + (int)br_bits(&br, 2);
                        } else if (sym == 17) {
                            rep = 3 + (int)br_bits(&br, 3);
                        } else {
                            rep = 11 + (int)br_bits(&br, 7);
                        }
                        while (rep-- > 0 && idx < total) lens[idx++] = val;
                    }
                }
                huff_build(&lit_h, lens, hlit);
                huff_build(&dist_h, lens + hlit, hdist);
            }

            for (;;) {
                int sym = huff_decode(&br, &lit_h);
                if (sym < 0) return -1;
                if (sym < 256) {
                    if (op >= out_cap) return -1;
                    out[op++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx >= 29) return -1;
                    size_t length = len_base[lidx] + br_bits(&br, len_ext[lidx]);
                    int dsym = huff_decode(&br, &dist_h);
                    if (dsym < 0 || dsym >= 30) return -1;
                    size_t dist = dist_base[dsym] + br_bits(&br, dist_ext[dsym]);
                    if (dist == 0 || dist > op || op + length > out_cap) return -1;
                    for (size_t k = 0; k < length; k++) {
                        out[op] = out[op - dist];
                        op++;
                    }
                }
            }
        } else {
            return -1;
        }
    } while (!bfinal);

    br_align(&br);
    while (br.bit_cnt >= 8) { br.byte_pos--; br.bit_cnt -= 8; }
    if (br.byte_pos + 4 > in_len) return -1; /* 4-байтный Adler-32 */
    *in_consumed = br.byte_pos + 4;
    *out_len = op;
    return 0;
}

/* ---------------- Разбор packfile и разворачивание дерева ---------------- */

#define GIT_MAX_OBJS     4096
#define GIT_OBJ_BUF_CAP  (64u * 1024u * 1024u)
#define GIT_PACK_CAP     (64u * 1024u * 1024u)
#define GIT_TMP_DEC_CAP  (4u * 1024u * 1024u)
#define GIT_MAX_DELTAS   2048

typedef struct {
    uint8_t  type; /* 1=commit, 2=tree, 3=blob, 4=tag */
    uint8_t  sha1[20];
    size_t   pack_off;
    uint32_t data_off;
    uint32_t size;
} git_obj_t;

typedef struct {
    uint8_t  otype; /* 6=OFS_DELTA, 7=REF_DELTA */
    size_t   obj_off;
    size_t   z_off;
    size_t   ofs_back;
    uint8_t  ref_sha1[20];
    uint8_t  resolved;
} git_delta_t;

static uint8_t     g_git_pack[GIT_PACK_CAP];
static git_obj_t   g_git_objs[GIT_MAX_OBJS];
static uint8_t     g_git_arena[GIT_OBJ_BUF_CAP];
static uint8_t     g_git_tmp_dec[GIT_TMP_DEC_CAP];
static git_delta_t g_git_deltas[GIT_MAX_DELTAS];

static int apply_delta(const uint8_t *base, size_t base_len,
                       const uint8_t *delta, size_t delta_len,
                       uint8_t *out, size_t out_cap, size_t *out_len) {
    size_t dp = 0;
    /* Пропускаем base_size и result_size (varint) */
    for (int k = 0; k < 2; k++) {
        while (dp < delta_len && (delta[dp] & 0x80)) dp++;
        if (dp >= delta_len) return -1;
        dp++;
    }
    size_t op = 0;
    while (dp < delta_len) {
        uint8_t cmd = delta[dp++];
        if (cmd & 0x80) {
            size_t off = 0, sz = 0;
            if (cmd & 0x01) { if (dp >= delta_len) return -1; off |= delta[dp++]; }
            if (cmd & 0x02) { if (dp >= delta_len) return -1; off |= (size_t)delta[dp++] << 8; }
            if (cmd & 0x04) { if (dp >= delta_len) return -1; off |= (size_t)delta[dp++] << 16; }
            if (cmd & 0x08) { if (dp >= delta_len) return -1; off |= (size_t)delta[dp++] << 24; }
            if (cmd & 0x10) { if (dp >= delta_len) return -1; sz  |= delta[dp++]; }
            if (cmd & 0x20) { if (dp >= delta_len) return -1; sz  |= (size_t)delta[dp++] << 8; }
            if (cmd & 0x40) { if (dp >= delta_len) return -1; sz  |= (size_t)delta[dp++] << 16; }
            if (sz == 0) sz = 0x10000;
            if (off + sz > base_len || op + sz > out_cap) return -1;
            g_memcpy(&out[op], &base[off], sz);
            op += sz;
        } else if (cmd > 0) {
            if (dp + cmd > delta_len || op + cmd > out_cap) return -1;
            g_memcpy(&out[op], &delta[dp], cmd);
            dp += cmd; op += cmd;
        } else {
            return -1;
        }
    }
    *out_len = op;
    return 0;
}

static const char *git_type_str(uint8_t t) {
    if (t == 1) return "commit";
    if (t == 2) return "tree";
    if (t == 3) return "blob";
    if (t == 4) return "tag";
    return "blob";
}

static int find_obj_sha1(const git_obj_t *objs, int count, const uint8_t sha1[20]) {
    for (int i = 0; i < count; i++) {
        int eq = 1;
        for (int j = 0; j < 20; j++) if (objs[i].sha1[j] != sha1[j]) { eq = 0; break; }
        if (eq) return i;
    }
    return -1;
}

static void mkdir_p(const char *path) {
    char tmp[RAMFS_MAX_PATH_LEN];
    size_t len = g_strlen(path);
    if (len == 0 || len >= sizeof tmp) return;
    g_strcpy(tmp, path, sizeof tmp);
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (!ramfs_lookup(tmp)) ramfs_mkdir(tmp);
            tmp[i] = '/';
        }
    }
    if (!ramfs_lookup(tmp)) ramfs_mkdir(tmp);
}

static int write_ramfs_file(const char *path, const uint8_t *data, size_t len) {
    if (ramfs_touch(path) != 0 && !ramfs_lookup(path)) return -1;
    return ramfs_write(path, (const char *)data, len);
}

typedef struct {
    int written;
    int skipped_fs;
    int missing_objs;
} git_co_stats_t;

static void checkout_tree(const git_obj_t *objs, int count, const uint8_t *arena,
                          const uint8_t tree_sha1[20], const char *dir_path,
                          git_co_stats_t *st) {
    int idx = find_obj_sha1(objs, count, tree_sha1);
    if (idx < 0 || objs[idx].type != 2) {
        if (st) st->missing_objs++;
        return;
    }
    mkdir_p(dir_path);

    const uint8_t *p = &arena[objs[idx].data_off];
    size_t rem = objs[idx].size;
    size_t off = 0;
    while (off < rem) {
        int is_dir = (p[off] == '4' && p[off + 1] == '0'); /* "40000 ..." */
        while (off < rem && p[off] != ' ') off++;
        if (off >= rem) break;
        off++;
        const char *name = (const char *)&p[off];
        while (off < rem && p[off] != '\0') off++;
        if (off + 21 > rem) break;
        off++;
        const uint8_t *child_sha1 = &p[off];
        off += 20;

        char child_path[RAMFS_MAX_PATH_LEN];
        size_t cl = 0;
        child_path[0] = '\0';
        g_append(child_path, &cl, sizeof child_path, dir_path);
        if (cl > 0 && child_path[cl - 1] != '/') g_append(child_path, &cl, sizeof child_path, "/");
        g_append(child_path, &cl, sizeof child_path, name);

        if (is_dir) {
            checkout_tree(objs, count, arena, child_sha1, child_path, st);
        } else {
            int bidx = find_obj_sha1(objs, count, child_sha1);
            if (bidx >= 0 && objs[bidx].type == 3) {
                if (write_ramfs_file(child_path, &arena[objs[bidx].data_off], objs[bidx].size) == 0) {
                    if (st) st->written++;
                } else {
                    if (st) st->skipped_fs++;
                }
            } else {
                if (st) st->missing_objs++;
            }
        }
    }
}

static void cmd_git_clone(const net_out_t *o, const char *url, const char *opt_dir) {
    char dir[RAMFS_MAX_PATH_LEN];
    if (opt_dir && opt_dir[0]) {
        if (opt_dir[0] == '/') g_strcpy(dir, opt_dir, sizeof dir);
        else { dir[0] = '/'; g_strcpy(dir + 1, opt_dir, sizeof dir - 1); }
    } else {
        /* Извлекаем имя репозитория из URL */
        const char *last = url, *p = url;
        while (*p) { if (*p == '/' && p[1]) last = p + 1; p++; }
        size_t n = g_strlen(last);
        if (n > 4 && g_strcmp(last + n - 4, ".git") == 0) n -= 4;
        dir[0] = '/';
        size_t i = 0;
        while (i < n && i < sizeof dir - 2) { dir[1 + i] = last[i]; i++; }
        dir[1 + i] = '\0';
    }

    char refs_url[320];
    size_t rl = 0;
    refs_url[0] = '\0';
    g_append(refs_url, &rl, sizeof refs_url, url);
    if (rl > 0 && refs_url[rl - 1] == '/') refs_url[--rl] = '\0';
    g_append(refs_url, &rl, sizeof refs_url, "/info/refs?service=git-upload-pack");

    uint8_t *refs_buf = (uint8_t *)hal_mem_alloc(8192);
    if (!refs_buf) { g_line(o, NET_STYLE_ERROR, "git: out of memory"); return; }

    g_line(o, NET_STYLE_NORMAL, "git: fetching refs...");
    http_resp_t resp;
    int r = http_request("GET", refs_url, 0, 0, 0, &resp, 0, 0, refs_buf, 8192);
    if (r != HTTP_OK || resp.status_code != 200) {
        hal_mem_free(refs_buf);
        g_line(o, NET_STYLE_ERROR, r != HTTP_OK ? http_strerror(r) : "git: refs HTTP error");
        return;
    }

    /* Разбираем pkt-line в поисках HEAD / refs/heads/... и capabilities */
    char want_hex[41];
    want_hex[0] = '\0';
    char branch[32];
    g_strcpy(branch, "main", sizeof branch);
    int has_shallow = 0;
    int has_ofs_delta = 0;
    size_t pos = 0;
    size_t rlen = resp.total_len < 8192 ? resp.total_len : 8192;
    while (pos + 4 <= rlen) {
        int d0 = hex_val((char)refs_buf[pos]);
        int d1 = hex_val((char)refs_buf[pos + 1]);
        int d2 = hex_val((char)refs_buf[pos + 2]);
        int d3 = hex_val((char)refs_buf[pos + 3]);
        if (d0 < 0 || d1 < 0 || d2 < 0 || d3 < 0) break;
        size_t pkt_len = (size_t)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
        pos += 4;
        if (pkt_len == 0) continue;
        if (pkt_len < 4 || pos + pkt_len - 4 > rlen) break;
        size_t pay_len = pkt_len - 4;
        const char *pay = (const char *)&refs_buf[pos];
        pos += pay_len;

        if (pay[0] == '#') continue;
        if (pay_len >= 42 && pay[40] == ' ') {
            /* Проверяем capabilities после '\0' в первой строке */
            for (size_t ci = 41; ci < pay_len; ci++) {
                if (pay[ci] == '\0') {
                    const char *caps = &pay[ci + 1];
                    size_t clen = pay_len - (ci + 1);
                    for (size_t k = 0; k < clen; k++) {
                        if (k + 7 <= clen && g_strncmp(&caps[k], "shallow", 7) == 0 &&
                            (k == 0 || caps[k - 1] == ' ') &&
                            (k + 7 == clen || caps[k + 7] == ' ' || caps[k + 7] == '\n'))
                            has_shallow = 1;
                        if (k + 9 <= clen && g_strncmp(&caps[k], "ofs-delta", 9) == 0 &&
                            (k == 0 || caps[k - 1] == ' ') &&
                            (k + 9 == clen || caps[k + 9] == ' ' || caps[k + 9] == '\n'))
                            has_ofs_delta = 1;
                    }
                    break;
                }
            }

            const char *ref = &pay[41];
            if (!want_hex[0] && g_strncmp(ref, "HEAD", 4) == 0 &&
                (pay_len == 45 || ref[4] == '\0' || ref[4] == '\n')) {
                g_memcpy(want_hex, pay, 40); want_hex[40] = '\0';
            } else if (g_strncmp(ref, "refs/heads/", 11) == 0) {
                if (!want_hex[0]) {
                    if (g_strncmp(ref + 11, "main", 4) == 0 || g_strncmp(ref + 11, "master", 6) == 0) {
                        g_memcpy(want_hex, pay, 40); want_hex[40] = '\0';
                    }
                }
                if (want_hex[0] && g_strncmp(pay, want_hex, 40) == 0) {
                    size_t bi = 0;
                    const char *bn = ref + 11;
                    while (bn[bi] && bn[bi] != '\n' && bn[bi] != '\0' && bi + 1 < sizeof branch) {
                        branch[bi] = bn[bi];
                        bi++;
                    }
                    branch[bi] = '\0';
                }
            }
        }
    }
    hal_mem_free(refs_buf);

    if (!want_hex[0]) {
        g_line(o, NET_STYLE_ERROR, "git: no HEAD ref found");
        return;
    }

    char up_url[320];
    size_t ul = 0;
    up_url[0] = '\0';
    g_append(up_url, &ul, sizeof up_url, url);
    if (ul > 0 && up_url[ul - 1] == '/') up_url[--ul] = '\0';
    g_append(up_url, &ul, sizeof up_url, "/git-upload-pack");

    char req_body[128];
    size_t bl = 0;
    req_body[0] = '\0';
    if (has_ofs_delta) {
        g_append(req_body, &bl, sizeof req_body, "003cwant ");
        g_append(req_body, &bl, sizeof req_body, want_hex);
        g_append(req_body, &bl, sizeof req_body, " ofs-delta\n");
    } else {
        g_append(req_body, &bl, sizeof req_body, "0032want ");
        g_append(req_body, &bl, sizeof req_body, want_hex);
        g_append(req_body, &bl, sizeof req_body, "\n");
    }
    if (has_shallow)
        g_append(req_body, &bl, sizeof req_body, "000ddeepen 1\n");
    g_append(req_body, &bl, sizeof req_body, "00000009done\n");

    uint8_t *pack = g_git_pack;

    g_line(o, NET_STYLE_NORMAL, "git: downloading packfile...");
    r = http_request("POST", up_url, "application/x-git-upload-pack-request",
                     (const uint8_t *)req_body, bl, &resp, 0, 0, pack, GIT_PACK_CAP);
    if (r != HTTP_OK || resp.status_code != 200) {
        g_line(o, NET_STYLE_ERROR, r != HTTP_OK ? http_strerror(r) : "git: upload-pack HTTP error");
        return;
    }

    int pack_truncated = (resp.total_len > GIT_PACK_CAP);
    size_t plen = resp.total_len < GIT_PACK_CAP ? resp.total_len : GIT_PACK_CAP;
    /* Ищем сигнатуру "PACK" (пропуская возможный pkt-line shallow/NAK\n) */
    size_t po = 0;
    while (po + 12 <= plen) {
        if (pack[po]=='P' && pack[po+1]=='A' && pack[po+2]=='C' && pack[po+3]=='K') break;
        po++;
    }
    if (po + 12 > plen) {
        g_line(o, NET_STYLE_ERROR, "git: invalid packfile header");
        if (plen > 0) {
            char dbg[96];
            size_t dn = plen < sizeof(dbg) - 1 ? plen : sizeof(dbg) - 1;
            for (size_t k = 0; k < dn; k++) {
                uint8_t ch = pack[k];
                dbg[k] = (ch >= 32 && ch < 127) ? (char)ch : '.';
            }
            dbg[dn] = '\0';
            g_line(o, NET_STYLE_ERROR, dbg);
        }
        return;
    }
    uint32_t nobj = ((uint32_t)pack[po+8] << 24) | ((uint32_t)pack[po+9] << 16) |
                    ((uint32_t)pack[po+10] << 8) | pack[po+11];
    po += 12;

    git_obj_t *objs = g_git_objs;
    uint8_t *arena = g_git_arena;
    uint8_t *tmp_dec = g_git_tmp_dec;
    git_delta_t *deltas = g_git_deltas;

    size_t arena_used = 0;
    int obj_cnt = 0;
    int delta_cnt = 0;
    int inflate_err = 0;

    /* Проход 1: распаковываем базовые объекты, а дельты сохраняем в deltas[] */
    for (uint32_t i = 0; i < nobj && po < plen; i++) {
        size_t obj_off = po;
        uint8_t c = pack[po++];
        uint8_t otype = (uint8_t)((c >> 4) & 7);
        while ((c & 0x80) && po < plen) c = pack[po++];

        size_t ofs_back = 0;
        uint8_t ref_sha1[20];
        if (otype == 6) { /* OBJ_OFS_DELTA */
            uint8_t b = pack[po++];
            ofs_back = b & 0x7f;
            while ((b & 0x80) && po < plen) {
                b = pack[po++];
                ofs_back = ((ofs_back + 1) << 7) | (b & 0x7f);
            }
        } else if (otype == 7) { /* OBJ_REF_DELTA */
            if (po + 20 > plen) break;
            g_memcpy(ref_sha1, &pack[po], 20);
            po += 20;
        }

        size_t z_off = po;
        size_t consumed = 0, dec_len = 0;

        if (otype == 6 || otype == 7) {
            if (inflate_zlib(&pack[po], plen - po, &consumed, tmp_dec, GIT_TMP_DEC_CAP, &dec_len) != 0) {
                inflate_err = 1;
                break;
            }
            po += consumed;
            if (delta_cnt < GIT_MAX_DELTAS) {
                git_delta_t *dl = &deltas[delta_cnt++];
                dl->otype = otype;
                dl->obj_off = obj_off;
                dl->z_off = z_off;
                dl->ofs_back = ofs_back;
                if (otype == 7) g_memcpy(dl->ref_sha1, ref_sha1, 20);
                dl->resolved = 0;
            }
        } else if (otype >= 1 && otype <= 4) {
            size_t avail = GIT_OBJ_BUF_CAP - arena_used;
            if (inflate_zlib(&pack[po], plen - po, &consumed, &arena[arena_used], avail, &dec_len) != 0) {
                inflate_err = 1;
                break;
            }
            po += consumed;
            if (obj_cnt < GIT_MAX_OBJS) {
                git_obj_t *ob = &objs[obj_cnt++];
                ob->type = otype;
                ob->pack_off = obj_off;
                ob->data_off = (uint32_t)arena_used;
                ob->size = (uint32_t)dec_len;
                git_sha1_obj(git_type_str(ob->type), &arena[arena_used], dec_len, ob->sha1);
                arena_used += dec_len;
            }
        } else {
            if (inflate_zlib(&pack[po], plen - po, &consumed, tmp_dec, GIT_TMP_DEC_CAP, &dec_len) != 0) {
                inflate_err = 1;
                break;
            }
            po += consumed;
        }
    }

    /* Проход 2: применяем дельты (включая цепочки и обратный порядок REF_DELTA) */
    for (int round = 0; round < 8; round++) {
        int progress = 0;
        for (int i = 0; i < delta_cnt; i++) {
            git_delta_t *dl = &deltas[i];
            if (dl->resolved) continue;

            int bidx = -1;
            if (dl->otype == 6) {
                for (int j = 0; j < obj_cnt; j++) {
                    if (objs[j].pack_off == dl->obj_off - dl->ofs_back) { bidx = j; break; }
                }
            } else {
                bidx = find_obj_sha1(objs, obj_cnt, dl->ref_sha1);
            }
            if (bidx < 0) continue;

            size_t consumed = 0, dec_len = 0;
            if (inflate_zlib(&pack[dl->z_off], plen - dl->z_off, &consumed,
                             tmp_dec, GIT_TMP_DEC_CAP, &dec_len) != 0) {
                dl->resolved = 1;
                continue;
            }
            if (obj_cnt < GIT_MAX_OBJS && arena_used < GIT_OBJ_BUF_CAP) {
                size_t res_len = 0;
                if (apply_delta(&arena[objs[bidx].data_off], objs[bidx].size,
                                tmp_dec, dec_len,
                                &arena[arena_used], GIT_OBJ_BUF_CAP - arena_used, &res_len) == 0) {
                    git_obj_t *ob = &objs[obj_cnt++];
                    ob->type = objs[bidx].type;
                    ob->pack_off = dl->obj_off;
                    ob->data_off = (uint32_t)arena_used;
                    ob->size = (uint32_t)res_len;
                    git_sha1_obj(git_type_str(ob->type), &arena[arena_used], res_len, ob->sha1);
                    arena_used += res_len;
                    dl->resolved = 1;
                    progress = 1;
                }
            }
        }
        if (!progress) break;
    }

    git_co_stats_t st = { 0, 0, 0 };
    uint8_t head_sha1[20];
    if (parse_hex40(want_hex, head_sha1) == 0) {
        int cidx = find_obj_sha1(objs, obj_cnt, head_sha1);
        if (cidx >= 0 && objs[cidx].type == 1) {
            const char *cbody = (const char *)&arena[objs[cidx].data_off];
            if (objs[cidx].size >= 45 && g_strncmp(cbody, "tree ", 5) == 0) {
                uint8_t tree_sha1[20];
                if (parse_hex40(cbody + 5, tree_sha1) == 0) {
                    checkout_tree(objs, obj_cnt, arena, tree_sha1, dir, &st);
                }
            }
            /* Сохраняем метаданные .git */
            char gp[RAMFS_MAX_PATH_LEN];
            size_t gl = 0; gp[0] = '\0';
            g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/refs/heads");
            mkdir_p(gp);

            gl = 0; gp[0] = '\0';
            g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/HEAD");
            char head_txt[64]; size_t hl = 0; head_txt[0] = '\0';
            g_append(head_txt, &hl, sizeof head_txt, "ref: refs/heads/");
            g_append(head_txt, &hl, sizeof head_txt, branch);
            g_append(head_txt, &hl, sizeof head_txt, "\n");
            write_ramfs_file(gp, (const uint8_t *)head_txt, hl);

            gl = 0; gp[0] = '\0';
            g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/log.txt");
            char log_txt[128]; size_t ll = 0; log_txt[0] = '\0';
            g_append(log_txt, &ll, sizeof log_txt, "commit ");
            g_append(log_txt, &ll, sizeof log_txt, want_hex);
            g_append(log_txt, &ll, sizeof log_txt, "\n");
            write_ramfs_file(gp, (const uint8_t *)log_txt, ll);
        } else {
            g_line(o, NET_STYLE_ERROR, "git: HEAD commit object not found in pack");
        }
    }

    if (pack_truncated)
        g_line(o, NET_STYLE_ERROR, "git: warning: packfile exceeded 64 MiB limit");
    if (inflate_err)
        g_line(o, NET_STYLE_ERROR, "git: warning: packfile inflate stopped early");
    if (st.missing_objs > 0)
        g_line(o, NET_STYLE_ERROR, "git: warning: some objects missing (limit/delta)");
    if (st.skipped_fs > 0)
        g_line(o, NET_STYLE_ERROR, "git: warning: some files skipped (RamFS limit/size)");

    char msg[128]; size_t ml = 0; msg[0] = '\0';
    g_append(msg, &ml, sizeof msg, "git: cloned into ");
    g_append(msg, &ml, sizeof msg, dir);
    g_line(o, NET_STYLE_NORMAL, msg);
}

static void cmd_git_init(const net_out_t *o, const char *dir) {
    char gp[RAMFS_MAX_PATH_LEN];
    size_t gl = 0; gp[0] = '\0';
    g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/refs/heads");
    mkdir_p(gp);
    gl = 0; gp[0] = '\0';
    g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/HEAD");
    const char *head = "ref: refs/heads/master\n";
    write_ramfs_file(gp, (const uint8_t *)head, g_strlen(head));
    g_line(o, NET_STYLE_NORMAL, "Initialized empty Git repository");
}

static void cmd_git_status(const net_out_t *o, const char *dir) {
    char gp[RAMFS_MAX_PATH_LEN], buf[96];
    size_t gl = 0; gp[0] = '\0';
    g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/HEAD");
    long rd = ramfs_read(gp, 0, buf, sizeof buf - 1);
    if (rd <= 0) {
        g_line(o, NET_STYLE_ERROR, "git: not a git repository");
        return;
    }
    buf[rd] = '\0';
    for (long i = 0; i < rd; i++) if (buf[i] == '\n') buf[i] = '\0';
    g_line(o, NET_STYLE_NORMAL, buf);

    const ramfs_file_t *entries[32];
    size_t n = ramfs_list_dir(dir, entries, 32);
    for (size_t i = 0; i < n; i++) {
        if (g_strcmp(entries[i]->name, ".git") == 0) continue;
        char ln[64]; size_t ll = 0; ln[0] = '\0';
        g_append(ln, &ll, sizeof ln, "  ");
        g_append(ln, &ll, sizeof ln, entries[i]->name);
        if (entries[i]->is_dir) g_append(ln, &ll, sizeof ln, "/");
        g_line(o, NET_STYLE_NORMAL, ln);
    }
}

static void cmd_git_log(const net_out_t *o, const char *dir) {
    char gp[RAMFS_MAX_PATH_LEN], buf[256];
    size_t gl = 0; gp[0] = '\0';
    g_append(gp, &gl, sizeof gp, dir); g_append(gp, &gl, sizeof gp, "/.git/log.txt");
    long rd = ramfs_read(gp, 0, buf, sizeof buf - 1);
    if (rd <= 0) {
        g_line(o, NET_STYLE_ERROR, "git: no commits yet");
        return;
    }
    buf[rd] = '\0';
    for (long i = 0; i < rd; i++) if (buf[i] == '\n') buf[i] = '\0';
    g_line(o, NET_STYLE_NORMAL, buf);
}

void git_cmd(const net_out_t *o, int argc, char *argv[]) {
    if (argc < 2) {
        g_line(o, NET_STYLE_NORMAL, "usage: git clone <url> [dir] | git init [dir] | git status [dir] | git log [dir]");
        return;
    }
    const char *sub = argv[1];
    if (g_strcmp(sub, "clone") == 0) {
        if (argc < 3) { g_line(o, NET_STYLE_ERROR, "usage: git clone <url> [dir]"); return; }
        cmd_git_clone(o, argv[2], argc > 3 ? argv[3] : 0);
    } else if (g_strcmp(sub, "init") == 0) {
        cmd_git_init(o, argc > 2 ? argv[2] : "/");
    } else if (g_strcmp(sub, "status") == 0) {
        cmd_git_status(o, argc > 2 ? argv[2] : "/");
    } else if (g_strcmp(sub, "log") == 0) {
        cmd_git_log(o, argc > 2 ? argv[2] : "/");
    } else {
        g_line(o, NET_STYLE_ERROR, "git: unknown subcommand");
    }
}
