/* net/tls.c — компактный клиент TLS 1.3 (RFC 8446) для proshivkaOS.
 * Freestanding: без libc и без malloc. */
#include "tls.h"
#include "ssh/sha2.h"
#include "ssh/ed25519.h"
#include "ssh/chachapoly.h"
#include "entropy.h"

/* ---------------- Мелкие утилиты ---------------- */

static void t_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static void t_memset(void *dst, uint8_t v, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = v;
}

static size_t t_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void store_le64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
}

static uint16_t load_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t load_be24(const uint8_t *p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static void store_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}

static void store_be24(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
}

static void store_be64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[7 - i] = (uint8_t)(v >> (i * 8));
}

static int ct_eq(const uint8_t *a, const uint8_t *b, size_t n) {
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) diff |= a[i] ^ b[i];
    return diff == 0;
}

/* ---------------- HMAC-SHA256 и HKDF-SHA256 ---------------- */

static void hmac_sha256(const uint8_t *key, size_t klen,
                        const uint8_t *data, size_t dlen, uint8_t out[32]) {
    uint8_t k[64];
    t_memset(k, 0, 64);
    if (klen > 64) sha256(key, klen, k);
    else t_memcpy(k, key, klen);

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }

    sha256_t c;
    uint8_t inner[32];
    sha256_init(&c);
    sha256_update(&c, ipad, 64);
    if (dlen > 0) sha256_update(&c, data, dlen);
    sha256_final(&c, inner);

    sha256_init(&c);
    sha256_update(&c, opad, 64);
    sha256_update(&c, inner, 32);
    sha256_final(&c, out);
}

static void hkdf_extract(const uint8_t *salt, size_t slen,
                         const uint8_t *ikm, size_t ilen, uint8_t prk[32]) {
    uint8_t zeros[32];
    if (!salt || slen == 0) {
        t_memset(zeros, 0, 32);
        salt = zeros;
        slen = 32;
    }
    hmac_sha256(salt, slen, ikm, ilen, prk);
}

static void hkdf_expand_label(const uint8_t secret[32], const char *label,
                              const uint8_t *ctx, size_t clen,
                              uint8_t *out, size_t olen) {
    /* RFC 8446: HkdfLabel = uint16 length + opaque label<7..255> + opaque context<0..255> */
    uint8_t info[128];
    size_t llen = t_strlen(label);
    size_t n = 0;
    info[n++] = (uint8_t)(olen >> 8);
    info[n++] = (uint8_t)(olen & 0xff);
    info[n++] = (uint8_t)(6 + llen);
    t_memcpy(&info[n], "tls13 ", 6); n += 6;
    t_memcpy(&info[n], label, llen); n += llen;
    info[n++] = (uint8_t)clen;
    if (clen > 0) { t_memcpy(&info[n], ctx, clen); n += clen; }
    info[n++] = 0x01;

    uint8_t t[32];
    hmac_sha256(secret, 32, info, n, t);
    t_memcpy(out, t, olen);
}

static void derive_secret(const uint8_t secret[32], const char *label,
                          const uint8_t msg_hash[32], uint8_t out[32]) {
    hkdf_expand_label(secret, label, msg_hash, 32, out, 32);
}

static void derive_traffic_keys(const uint8_t secret[32], uint8_t key_len,
                                uint8_t key[32], uint8_t iv[12]) {
    hkdf_expand_label(secret, "key", 0, 0, key, key_len);
    hkdf_expand_label(secret, "iv", 0, 0, iv, 12);
}

/* ---------------- ChaCha20-Poly1305 (RFC 8439, 96-bit nonce) ---------------- */

static uint32_t rotl32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

#define QR(a,b,c,d) \
    a += b; d ^= a; d = rotl32(d, 16); \
    c += d; b ^= c; b = rotl32(b, 12); \
    a += b; d ^= a; d = rotl32(d, 8);  \
    c += d; b ^= c; b = rotl32(b, 7);

static void chacha20_ietf_block(const uint8_t key[32], uint32_t counter,
                                const uint8_t nonce[12], uint8_t out[64]) {
    static const uint32_t sigma[4] = { 0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u };
    uint32_t st[16], x[16];
    for (int i = 0; i < 4; i++) st[i] = sigma[i];
    for (int i = 0; i < 8; i++) st[4 + i] = load_le32(&key[i * 4]);
    st[12] = counter;
    for (int i = 0; i < 3; i++) st[13 + i] = load_le32(&nonce[i * 4]);
    for (int i = 0; i < 16; i++) x[i] = st[i];
    for (int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8],  x[12]);
        QR(x[1], x[5], x[9],  x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8],  x[13]);
        QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) store_le32(&out[i * 4], x[i] + st[i]);
}

static void chacha20_ietf_xor(const uint8_t key[32], uint32_t counter,
                              const uint8_t nonce[12], const uint8_t *in,
                              uint8_t *out, size_t len) {
    uint8_t blk[64];
    size_t off = 0;
    while (off < len) {
        chacha20_ietf_block(key, counter++, nonce, blk);
        size_t chunk = len - off;
        if (chunk > 64) chunk = 64;
        for (size_t i = 0; i < chunk; i++) out[off + i] = in[off + i] ^ blk[i];
        off += chunk;
    }
}

static void chachapoly_mac(const uint8_t otk[32], const uint8_t *aad, size_t alen,
                           const uint8_t *ct, size_t clen, uint8_t tag[16]) {
    /* Собираем AAD || pad16 || CT || pad16 || le64(alen) || le64(clen) */
    static uint8_t mac_buf[16680];
    size_t n = 0;
    t_memcpy(&mac_buf[n], aad, alen); n += alen;
    while (n & 15u) mac_buf[n++] = 0;
    t_memcpy(&mac_buf[n], ct, clen); n += clen;
    while (n & 15u) mac_buf[n++] = 0;
    store_le64(&mac_buf[n], (uint64_t)alen); n += 8;
    store_le64(&mac_buf[n], (uint64_t)clen); n += 8;
    poly1305(otk, mac_buf, n, tag);
}

/* ---------------- AES-128-GCM (NIST SP 800-38D) ---------------- */

static const uint8_t aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static uint8_t gf_mul2(uint8_t x) {
    return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0));
}

static void aes128_expand(const uint8_t key[16], uint8_t rk[176]) {
    static const uint8_t rcon[11] = {0,1,2,4,8,16,32,64,128,27,54};
    t_memcpy(rk, key, 16);
    for (int i = 4; i < 44; i++) {
        uint8_t t[4];
        t_memcpy(t, &rk[(i - 1) * 4], 4);
        if ((i & 3) == 0) {
            uint8_t x = t[0];
            t[0] = aes_sbox[t[1]] ^ rcon[i >> 2];
            t[1] = aes_sbox[t[2]];
            t[2] = aes_sbox[t[3]];
            t[3] = aes_sbox[x];
        }
        for (int j = 0; j < 4; j++) rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
    }
}

static void aes128_enc_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 10; r++) {
        for (int i = 0; i < 16; i++) s[i] = aes_sbox[s[i]];
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (r < 10) {
            for (int c = 0; c < 4; c++) {
                uint8_t *p = &s[c * 4];
                uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
                uint8_t xr = a0 ^ a1 ^ a2 ^ a3;
                p[0] ^= xr ^ gf_mul2(a0 ^ a1);
                p[1] ^= xr ^ gf_mul2(a1 ^ a2);
                p[2] ^= xr ^ gf_mul2(a2 ^ a3);
                p[3] ^= xr ^ gf_mul2(a3 ^ a0);
            }
        }
        for (int i = 0; i < 16; i++) s[i] ^= rk[r * 16 + i];
    }
    t_memcpy(out, s, 16);
}

static void gf128_mul(uint8_t x[16], const uint8_t y[16]) {
    uint8_t z[16], v[16];
    t_memset(z, 0, 16);
    t_memcpy(v, y, 16);
    for (int i = 0; i < 128; i++) {
        if ((x[i >> 3] >> (7 - (i & 7))) & 1) {
            for (int j = 0; j < 16; j++) z[j] ^= v[j];
        }
        uint8_t lsb = v[15] & 1;
        for (int j = 15; j > 0; j--) v[j] = (uint8_t)((v[j] >> 1) | ((v[j - 1] & 1) << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1;
    }
    t_memcpy(x, z, 16);
}

static void ghash_update(const uint8_t h[16], uint8_t acc[16], const uint8_t *d, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > 16) chunk = 16;
        for (size_t i = 0; i < chunk; i++) acc[i] ^= d[off + i];
        gf128_mul(acc, h);
        off += chunk;
    }
}

static void gcm_crypt_and_tag(const uint8_t key[16], const uint8_t nonce[12],
                              const uint8_t *aad, size_t alen,
                              const uint8_t *in, uint8_t *out, size_t len,
                              uint8_t tag[16], int encrypt) {
    uint8_t rk[176], h[16], j0[16], ctr[16], ks[16], acc[16], e0[16];
    aes128_expand(key, rk);
    t_memset(h, 0, 16);
    aes128_enc_block(rk, h, h);

    t_memcpy(j0, nonce, 12);
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    t_memcpy(ctr, j0, 16);

    t_memset(acc, 0, 16);
    ghash_update(h, acc, aad, alen);

    size_t off = 0;
    while (off < len) {
        /* inc32(ctr) */
        for (int i = 15; i >= 12; i--) { if (++ctr[i]) break; }
        aes128_enc_block(rk, ctr, ks);
        size_t chunk = len - off;
        if (chunk > 16) chunk = 16;
        if (encrypt) {
            for (size_t i = 0; i < chunk; i++) out[off + i] = in[off + i] ^ ks[i];
            ghash_update(h, acc, &out[off], chunk);
        } else {
            ghash_update(h, acc, &in[off], chunk);
            for (size_t i = 0; i < chunk; i++) out[off + i] = in[off + i] ^ ks[i];
        }
        off += chunk;
    }

    uint8_t lens[16];
    store_be64(&lens[0], (uint64_t)alen * 8u);
    store_be64(&lens[8], (uint64_t)len * 8u);
    ghash_update(h, acc, lens, 16);

    aes128_enc_block(rk, j0, e0);
    for (int i = 0; i < 16; i++) tag[i] = acc[i] ^ e0[i];
}

/* ---------------- AEAD-обёртка для записей TLS 1.3 ---------------- */

static void build_record_nonce(const uint8_t iv[12], uint64_t seq, uint8_t nonce[12]) {
    t_memcpy(nonce, iv, 12);
    for (int i = 0; i < 8; i++) {
        nonce[11 - i] ^= (uint8_t)(seq >> (i * 8));
    }
}

static void tls_aead_seal(uint16_t suite, const uint8_t *key, const uint8_t iv[12],
                          uint64_t seq, const uint8_t aad[5],
                          const uint8_t *pt, size_t plen, uint8_t *ct, uint8_t tag[16]) {
    uint8_t nonce[12];
    build_record_nonce(iv, seq, nonce);
    if (suite == 0x1303) {
        uint8_t otk[64];
        chacha20_ietf_block(key, 0, nonce, otk);
        chacha20_ietf_xor(key, 1, nonce, pt, ct, plen);
        chachapoly_mac(otk, aad, 5, ct, plen, tag);
    } else {
        gcm_crypt_and_tag(key, nonce, aad, 5, pt, ct, plen, tag, 1);
    }
}

static int tls_aead_open(uint16_t suite, const uint8_t *key, const uint8_t iv[12],
                         uint64_t seq, const uint8_t aad[5],
                         const uint8_t *ct, size_t clen, const uint8_t tag[16], uint8_t *pt) {
    uint8_t nonce[12], calc[16];
    build_record_nonce(iv, seq, nonce);
    if (suite == 0x1303) {
        uint8_t otk[64];
        chacha20_ietf_block(key, 0, nonce, otk);
        chachapoly_mac(otk, aad, 5, ct, clen, calc);
        if (!ct_eq(calc, tag, 16)) return TLS_ERR_CRYPTO;
        chacha20_ietf_xor(key, 1, nonce, ct, pt, clen);
        return TLS_OK;
    } else {
        gcm_crypt_and_tag(key, nonce, aad, 5, ct, pt, clen, calc, 0);
        return ct_eq(calc, tag, 16) ? TLS_OK : TLS_ERR_CRYPTO;
    }
}

/* ---------------- Чтение и запись TLS-записей ---------------- */

static int io_send_all(const tls_io_t *io, const uint8_t *buf, size_t len) {
    return io->send(io->ctx, buf, len) == 0 ? TLS_OK : TLS_ERR_IO;
}

static int io_recv_exact(const tls_io_t *io, uint8_t *buf, size_t len, long wait) {
    size_t got = 0;
    while (got < len) {
        int r = io->recv(io->ctx, buf + got, len - got, wait);
        if (r == TLS_RECV_TIMEOUT) return TLS_ERR_TIMEOUT;
        if (r <= 0) return TLS_ERR_IO;
        got += (size_t)r;
    }
    return TLS_OK;
}

static int send_encrypted_record(tls_conn_t *t, uint8_t inner_type,
                                 const uint8_t *data, size_t len) {
    if (len > 16384) return TLS_ERR_PROTO;
    uint8_t *buf = t->rec_buf;
    size_t inner_len = len + 1;
    size_t rec_len = inner_len + 16;

    buf[0] = 0x17; buf[1] = 0x03; buf[2] = 0x03;
    store_be16(&buf[3], (uint16_t)rec_len);

    t_memcpy(&t->pt_buf[0], data, len);
    t->pt_buf[len] = inner_type;

    tls_aead_seal(t->cipher_suite, t->c_key, t->c_iv, t->c_seq++,
                  buf, t->pt_buf, inner_len, &buf[5], &buf[5 + inner_len]);
    return io_send_all(&t->io, buf, 5 + rec_len);
}

static int recv_record_raw(tls_conn_t *t, uint8_t hdr[5], uint8_t *body,
                           size_t max_body, size_t *out_len, long wait) {
    int r = io_recv_exact(&t->io, hdr, 5, wait);
    if (r != TLS_OK) return r;
    uint16_t len = load_be16(&hdr[3]);
    if (len > max_body) return TLS_ERR_PROTO;
    r = io_recv_exact(&t->io, body, len, wait);
    if (r != TLS_OK) return r;
    *out_len = len;
    return TLS_OK;
}

static int recv_decrypted_record(tls_conn_t *t, uint8_t *out_type,
                                 uint8_t *out_pt, size_t *out_len, long wait) {
    for (;;) {
        uint8_t hdr[5];
        size_t rlen = 0;
        int r = recv_record_raw(t, hdr, t->rec_buf, sizeof t->rec_buf, &rlen, wait);
        if (r != TLS_OK) return r;

        if (hdr[0] == 0x14) continue; /* ChangeCipherSpec (middlebox compat) */
        if (hdr[0] == 0x15) {
            if (rlen >= 2) t->last_alert_desc = t->rec_buf[1];
            return TLS_ERR_ALERT;
        }
        if (hdr[0] != 0x17 || rlen < 17) return TLS_ERR_PROTO;

        size_t clen = rlen - 16;
        r = tls_aead_open(t->cipher_suite, t->s_key, t->s_iv, t->s_seq++,
                          hdr, t->rec_buf, clen, &t->rec_buf[clen], out_pt);
        if (r != TLS_OK) return r;

        while (clen > 0 && out_pt[clen - 1] == 0) clen--;
        if (clen == 0) return TLS_ERR_PROTO;
        *out_type = out_pt[clen - 1];
        *out_len = clen - 1;
        return TLS_OK;
    }
}

/* ---------------- Рукопожатие TLS 1.3 ---------------- */

static int send_client_hello(tls_conn_t *t, const char *host, uint8_t priv[32]) {
    uint8_t pub[32], rnd[32], sess_id[32];
    if (hal_entropy(priv, 32) != 0 || hal_entropy(rnd, 32) != 0 || hal_entropy(sess_id, 32) != 0) {
        return TLS_ERR_CRYPTO;
    }
    priv[0] &= 248; priv[31] &= 127; priv[31] |= 64;
    x25519_base(pub, priv);

    uint8_t ch[512];
    size_t n = 0;
    /* Заголовок TLSPlaintext (5) + Handshake (4) */
    ch[n++] = 0x16; ch[n++] = 0x03; ch[n++] = 0x01; n += 2;
    size_t hs_start = n;
    ch[n++] = 0x01; n += 3; /* ClientHello */

    /* legacy_version = 0x0303 */
    ch[n++] = 0x03; ch[n++] = 0x03;
    t_memcpy(&ch[n], rnd, 32); n += 32;
    ch[n++] = 32;
    t_memcpy(&ch[n], sess_id, 32); n += 32;

    /* cipher_suites: 0x1303 (ChaCha20-Poly1305), 0x1301 (AES-128-GCM) */
    ch[n++] = 0x00; ch[n++] = 0x04;
    ch[n++] = 0x13; ch[n++] = 0x03;
    ch[n++] = 0x13; ch[n++] = 0x01;

    /* legacy_compression_methods */
    ch[n++] = 0x01; ch[n++] = 0x00;

    /* Extensions */
    size_t ext_len_pos = n; n += 2;

    /* 1. SNI (0x0000) */
    size_t hlen = t_strlen(host);
    if (hlen > 0 && hlen < 200) {
        store_be16(&ch[n], 0x0000); n += 2;
        store_be16(&ch[n], (uint16_t)(hlen + 5)); n += 2;
        store_be16(&ch[n], (uint16_t)(hlen + 3)); n += 2;
        ch[n++] = 0x00; /* host_name */
        store_be16(&ch[n], (uint16_t)hlen); n += 2;
        t_memcpy(&ch[n], host, hlen); n += hlen;
    }

    /* 2. supported_groups (0x000a): x25519 (0x001d) */
    store_be16(&ch[n], 0x000a); n += 2;
    store_be16(&ch[n], 4); n += 2;
    store_be16(&ch[n], 2); n += 2;
    store_be16(&ch[n], 0x001d); n += 2;

    /* 3. signature_algorithms (0x000d) */
    store_be16(&ch[n], 0x000d); n += 2;
    store_be16(&ch[n], 10); n += 2;
    store_be16(&ch[n], 8); n += 2;
    store_be16(&ch[n], 0x0403); n += 2; /* ecdsa_secp256r1_sha256 */
    store_be16(&ch[n], 0x0804); n += 2; /* rsa_pss_rsae_sha256 */
    store_be16(&ch[n], 0x0401); n += 2; /* rsa_pkcs1_sha256 */
    store_be16(&ch[n], 0x0807); n += 2; /* ed25519 */

    /* 4. supported_versions (0x002b): TLS 1.3 (0x0304) */
    store_be16(&ch[n], 0x002b); n += 2;
    store_be16(&ch[n], 3); n += 2;
    ch[n++] = 2;
    store_be16(&ch[n], 0x0304); n += 2;

    /* 5. psk_key_exchange_modes (0x002d): psk_dhe_ke (1) */
    store_be16(&ch[n], 0x002d); n += 2;
    store_be16(&ch[n], 2); n += 2;
    ch[n++] = 1; ch[n++] = 1;

    /* 6. key_share (0x0033): x25519 */
    store_be16(&ch[n], 0x0033); n += 2;
    store_be16(&ch[n], 38); n += 2;
    store_be16(&ch[n], 36); n += 2;
    store_be16(&ch[n], 0x001d); n += 2;
    store_be16(&ch[n], 32); n += 2;
    t_memcpy(&ch[n], pub, 32); n += 32;

    store_be16(&ch[ext_len_pos], (uint16_t)(n - ext_len_pos - 2));
    store_be24(&ch[hs_start + 1], (uint32_t)(n - hs_start - 4));
    store_be16(&ch[3], (uint16_t)(n - 5));

    sha256_update(&t->transcript, &ch[hs_start], n - hs_start);
    return io_send_all(&t->io, ch, n);
}

static int parse_server_hello(tls_conn_t *t, const uint8_t *sh, size_t len,
                              uint8_t server_pub[32]) {
    if (len < 38 || sh[0] != 0x02) return TLS_ERR_PROTO;
    uint32_t body_len = load_be24(&sh[1]);
    if (4 + body_len > len) return TLS_ERR_PROTO;
    const uint8_t *p = &sh[4];
    size_t rem = body_len;

    if (rem < 35) return TLS_ERR_PROTO;
    /* Проверка на HelloRetryRequest (специальный random) */
    static const uint8_t hrr_rnd[32] = {
        0xcf,0x21,0xad,0x74,0xe5,0x9a,0x61,0x11,0xbe,0x1d,0x8c,0x02,0x1e,0x65,0xb8,0x91,
        0xc2,0xa2,0x11,0x16,0x7a,0xbb,0x8c,0x5e,0x07,0x9e,0x09,0xe2,0xc8,0xa8,0x33,0x9c
    };
    if (ct_eq(p + 2, hrr_rnd, 32)) return TLS_ERR_PROTO;

    p += 34; rem -= 34;
    uint8_t sid_len = *p++; rem--;
    if (rem < (size_t)sid_len + 3) return TLS_ERR_PROTO;
    p += sid_len; rem -= sid_len;

    t->cipher_suite = load_be16(p); p += 2; rem -= 2;
    if (t->cipher_suite == 0x1303) t->key_len = 32;
    else if (t->cipher_suite == 0x1301) t->key_len = 16;
    else return TLS_ERR_PROTO;

    p++; rem--; /* compression_method */
    if (rem < 2) return TLS_ERR_PROTO;
    uint16_t ext_len = load_be16(p); p += 2; rem -= 2;
    if (ext_len > rem) return TLS_ERR_PROTO;

    int got_ver = 0, got_ks = 0;
    size_t eoff = 0;
    while (eoff + 4 <= ext_len) {
        uint16_t etype = load_be16(&p[eoff]);
        uint16_t elen = load_be16(&p[eoff + 2]);
        eoff += 4;
        if (eoff + elen > ext_len) return TLS_ERR_PROTO;
        if (etype == 0x002b && elen == 2) {
            if (load_be16(&p[eoff]) != 0x0304) return TLS_ERR_PROTO;
            got_ver = 1;
        } else if (etype == 0x0033 && elen == 36) {
            uint16_t grp = load_be16(&p[eoff]);
            uint16_t klen = load_be16(&p[eoff + 2]);
            if (grp != 0x001d || klen != 32) return TLS_ERR_PROTO;
            t_memcpy(server_pub, &p[eoff + 4], 32);
            got_ks = 1;
        }
        eoff += elen;
    }
    return (got_ver && got_ks) ? TLS_OK : TLS_ERR_PROTO;
}

int tls_connect(tls_conn_t *t, const tls_io_t *io, const char *host) {
    t_memset(t, 0, sizeof *t);
    t->io = *io;
    sha256_init(&t->transcript);

    uint8_t priv[32];
    int r = send_client_hello(t, host, priv);
    if (r != TLS_OK) return r;

    /* Читаем ServerHello */
    uint8_t hdr[5];
    size_t rlen = 0;
    for (;;) {
        r = recv_record_raw(t, hdr, t->rec_buf, sizeof t->rec_buf, &rlen, 300000);
        if (r != TLS_OK) return r;
        if (hdr[0] == 0x14) continue;
        if (hdr[0] == 0x15) {
            if (rlen >= 2) t->last_alert_desc = t->rec_buf[1];
            return TLS_ERR_ALERT;
        }
        if (hdr[0] != 0x16) return TLS_ERR_PROTO;
        break;
    }

    uint8_t server_pub[32];
    r = parse_server_hello(t, t->rec_buf, rlen, server_pub);
    if (r != TLS_OK) return r;
    sha256_update(&t->transcript, t->rec_buf, rlen);

    /* Вычисляем ключи рукопожатия */
    uint8_t shared[32], empty_hash[32], zeros[32];
    t_memset(zeros, 0, 32);
    x25519(shared, priv, server_pub);
    sha256(0, 0, empty_hash);

    uint8_t early[32], derived[32];
    hkdf_extract(0, 0, zeros, 32, early);
    derive_secret(early, "derived", empty_hash, derived);
    hkdf_extract(derived, 32, shared, 32, t->hs_secret);

    sha256_t snap = t->transcript;
    uint8_t th_sh[32];
    sha256_final(&snap, th_sh);

    derive_secret(t->hs_secret, "c hs traffic", th_sh, t->c_hs_secret);
    derive_secret(t->hs_secret, "s hs traffic", th_sh, t->s_hs_secret);
    derive_traffic_keys(t->c_hs_secret, t->key_len, t->c_key, t->c_iv);
    derive_traffic_keys(t->s_hs_secret, t->key_len, t->s_key, t->s_iv);
    t->c_seq = 0;
    t->s_seq = 0;

    /* Читаем зашифрованные сообщения рукопожатия до Finished */
    int got_finished = 0;
    uint8_t hs_buf[16384];
    size_t hs_len = 0;

    while (!got_finished) {
        uint8_t itype = 0;
        size_t plen = 0;
        r = recv_decrypted_record(t, &itype, t->pt_buf, &plen, 300000);
        if (r != TLS_OK) return r;
        if (itype == 0x15) {
            if (plen >= 2) t->last_alert_desc = t->pt_buf[1];
            return TLS_ERR_ALERT;
        }
        if (itype != 0x16) return TLS_ERR_PROTO;
        if (hs_len + plen > sizeof hs_buf) return TLS_ERR_PROTO;
        t_memcpy(&hs_buf[hs_len], t->pt_buf, plen);
        hs_len += plen;

        size_t off = 0;
        while (off + 4 <= hs_len) {
            uint8_t mtype = hs_buf[off];
            uint32_t mlen = load_be24(&hs_buf[off + 1]);
            if (off + 4 + mlen > hs_len) break;

            if (mtype == 11 && mlen >= 7) { /* Certificate: сохраняем SHA-256 первого сертификата */
                const uint8_t *cp = &hs_buf[off + 4];
                uint32_t ctx_len = cp[0];
                if (1u + ctx_len + 3u <= mlen) {
                    uint32_t list_len = load_be24(&cp[1u + ctx_len]);
                    if (list_len >= 3u && 1u + ctx_len + 6u <= mlen) {
                        uint32_t clen = load_be24(&cp[1u + ctx_len + 3u]);
                        if (1u + ctx_len + 6u + clen <= mlen) {
                            sha256(&cp[1u + ctx_len + 6u], clen, t->cert_sha256);
                            t->has_cert = 1;
                        }
                    }
                }
            } else if (mtype == 20) { /* Finished */
                if (mlen != 32) return TLS_ERR_PROTO;
                sha256_t th_c = t->transcript;
                uint8_t th[32], fkey[32], expected[32];
                sha256_final(&th_c, th);
                hkdf_expand_label(t->s_hs_secret, "finished", 0, 0, fkey, 32);
                hmac_sha256(fkey, 32, th, 32, expected);
                if (!ct_eq(&hs_buf[off + 4], expected, 32)) return TLS_ERR_CRYPTO;
                got_finished = 1;
            }

            sha256_update(&t->transcript, &hs_buf[off], 4 + mlen);
            off += 4 + mlen;
            if (got_finished) break;
        }
        if (off > 0) {
            size_t rem = hs_len - off;
            if (rem > 0) t_memcpy(hs_buf, &hs_buf[off], rem);
            hs_len = rem;
        }
    }

    /* Ключи прикладного трафика */
    uint8_t th_sf[32], derived2[32], master[32], c_ap[32], s_ap[32];
    snap = t->transcript;
    sha256_final(&snap, th_sf);

    derive_secret(t->hs_secret, "derived", empty_hash, derived2);
    hkdf_extract(derived2, 32, zeros, 32, master);
    derive_secret(master, "c ap traffic", th_sf, c_ap);
    derive_secret(master, "s ap traffic", th_sf, s_ap);

    /* Отправляем клиентский Finished на ключах рукопожатия */
    uint8_t c_fkey[32], c_fin[36];
    hkdf_expand_label(t->c_hs_secret, "finished", 0, 0, c_fkey, 32);
    c_fin[0] = 20; c_fin[1] = 0; c_fin[2] = 0; c_fin[3] = 32;
    hmac_sha256(c_fkey, 32, th_sf, 32, &c_fin[4]);
    r = send_encrypted_record(t, 0x16, c_fin, 36);
    if (r != TLS_OK) return r;

    /* Переключаемся на прикладные ключи */
    derive_traffic_keys(c_ap, t->key_len, t->c_key, t->c_iv);
    derive_traffic_keys(s_ap, t->key_len, t->s_key, t->s_iv);
    t->c_seq = 0;
    t->s_seq = 0;
    t->pt_off = 0;
    t->pt_len = 0;
    return TLS_OK;
}

int tls_send(tls_conn_t *t, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 16384) chunk = 16384;
        int r = send_encrypted_record(t, 0x17, p + sent, chunk);
        if (r != TLS_OK) return r;
        sent += chunk;
    }
    return (int)sent;
}

int tls_recv(tls_conn_t *t, void *buf, size_t max, long wait) {
    if (t->pt_off < t->pt_len) {
        size_t avail = t->pt_len - t->pt_off;
        size_t take = avail < max ? avail : max;
        t_memcpy(buf, &t->pt_buf[t->pt_off], take);
        t->pt_off += take;
        if (t->pt_off == t->pt_len) { t->pt_off = 0; t->pt_len = 0; }
        return (int)take;
    }
    if (t->eof) return 0;

    for (;;) {
        uint8_t itype = 0;
        size_t plen = 0;
        int r = recv_decrypted_record(t, &itype, t->pt_buf, &plen, wait);
        if (r != TLS_OK) return r;
        if (itype == 0x16) continue; /* NewSessionTicket и т.п. */
        if (itype == 0x15) {
            if (plen >= 2 && t->pt_buf[1] == 0) { t->eof = 1; return 0; } /* close_notify */
            if (plen >= 2) t->last_alert_desc = t->pt_buf[1];
            return TLS_ERR_ALERT;
        }
        if (itype != 0x17) return TLS_ERR_PROTO;
        if (plen == 0) continue;
        size_t take = plen < max ? plen : max;
        t_memcpy(buf, t->pt_buf, take);
        t->pt_off = take;
        t->pt_len = plen;
        if (t->pt_off == t->pt_len) { t->pt_off = 0; t->pt_len = 0; }
        return (int)take;
    }
}

void tls_close(tls_conn_t *t) {
    uint8_t alert[2] = { 1, 0 }; /* warning, close_notify */
    send_encrypted_record(t, 0x15, alert, 2);
}

const char *tls_strerror(int err) {
    switch (err) {
        case TLS_OK:          return "ok";
        case TLS_ERR_IO:      return "transport I/O error";
        case TLS_ERR_TIMEOUT: return "timeout";
        case TLS_ERR_PROTO:   return "TLS 1.3 protocol error";
        case TLS_ERR_CRYPTO:  return "AEAD/MAC verification failed";
        case TLS_ERR_ALERT:   return "remote TLS alert";
        default:              return "unknown TLS error";
    }
}
