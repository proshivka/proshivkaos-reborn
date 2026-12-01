/* apps/poscc.c — встроенный компилятор C и байткод-ВМ для proshivkaOS.
 *
 * Архитектурно-независимый (работает одинаково на x86, x86_64, ARM64).
 * Использует только apps/app_api.h (через pos_api_get()) — не зависит от
 * заголовков ядра и не тратит bump-аллокатор при повторных запусках.
 */
#include "poscc.h"
#include "app_api.h"

/* ---------------- Ограничения компилятора и ВМ ---------------- */

#define POSCC_MAX_SRC       16384
#define POSCC_MAX_CODE      16384
#define POSCC_MAX_DATA      4096
#define POSCC_MAX_SYMS      256
#define POSCC_MAX_DEFINES   64
#define POSCC_MAX_CALL_FIX  128
#define POSCC_MAX_LOOP_BRK  64
#define POSCC_MAX_IDENT     48
#define POSCC_VM_EVAL_CAP   512
#define POSCC_VM_MEM_CAP    16384
#define POSCC_VM_DATA_CAP   8192
#define POSCC_VM_FRAME_CAP  64
#define POSCC_VM_MAX_STEPS  2000000u

#define PBIN_MAGIC   0x4E494250u  /* "PBIN" */
#define PBIN_VERSION 1u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t code_size;
    uint32_t data_size;
    uint32_t bss_size;
    uint32_t entry_off;
} pbin_hdr_t;

/* ---------------- Мелкие утилиты (freestanding) ---------------- */

static size_t c_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int c_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static void c_strcpy(char *dst, const char *src, size_t max) {
    if (!dst || max == 0) return;
    size_t i = 0;
    while (src && src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void c_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static void c_memset(void *dst, uint8_t v, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = v;
}

static void print_int(int64_t v) {
    char buf[24];
    int i = 0;
    if (v < 0) {
        app_putc('-');
        v = -v;
    }
    if (v == 0) {
        app_putc('0');
        return;
    }
    uint64_t u = (uint64_t)v;
    while (u > 0 && i < (int)sizeof(buf)) {
        buf[i++] = (char)('0' + (u % 10u));
        u /= 10u;
    }
    while (i > 0) app_putc(buf[--i]);
}

static int is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int is_hex(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int hex_val(char c) {
    if (is_digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return 10 + (c - 'A');
}

/* ---------------- Опкоды байткода ---------------- */

enum {
    OP_HALT = 0,
    OP_IMM,        /* i64 -> push */
    OP_DUP,        /* dup top */
    OP_POP,        /* pop 1 */
    OP_ADDR_LOC,   /* i32 off -> push (uintptr_t)(fp_mem + off) */
    OP_ADDR_GLOB,  /* i32 off -> push (uintptr_t)(data_mem + off) */
    OP_LOAD8,      /* pop addr -> push *(int8_t*)addr */
    OP_LOADU8,     /* pop addr -> push *(uint8_t*)addr */
    OP_LOAD32,     /* pop addr -> push *(int32_t*)addr */
    OP_LOADU32,    /* pop addr -> push *(uint32_t*)addr */
    OP_LOAD64,     /* pop addr -> push *(int64_t*)addr */
    OP_LOADPTR,    /* pop addr -> push *(uintptr_t*)addr */
    OP_STORE8,     /* pop val, pop addr -> *(uint8_t*)addr = val; push val */
    OP_STORE32,    /* pop val, pop addr -> *(int32_t*)addr = val; push val */
    OP_STORE64,    /* pop val, pop addr -> *(int64_t*)addr = val; push val */
    OP_STOREPTR,   /* pop val, pop addr -> *(uintptr_t*)addr = val; push val */
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_SHL, OP_SHR,
    OP_AND, OP_OR, OP_XOR,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,
    OP_NEG, OP_NOT, OP_BNOT,
    OP_JMP,        /* i32 target */
    OP_JZ,         /* i32 target (pop cond) */
    OP_JNZ,        /* i32 target (pop cond) */
    OP_ENTER,      /* i32 frame_bytes */
    OP_RET,        /* pop ret_val (if any; VM always returns top or 0) */
    OP_CALL,       /* i32 target_off, u8 argc */
    OP_SYSCALL     /* u8 id, u8 argc */
};

/* Идентификаторы системных вызовов (привязаны к pos_api_t + базовые C-утилиты). */
enum {
    SYS_API_VERSION = 1,
    SYS_PRINT,
    SYS_PUTC,
    SYS_GETC,
    SYS_GETC_NB,
    SYS_CLEAR,
    SYS_GOTO,
    SYS_SET_COLOR,
    SYS_RESET_COLOR,
    SYS_ALLOC,
    SYS_FREE,
    SYS_MEM_USED,
    SYS_MEM_TOTAL,
    SYS_TIME_MS,
    SYS_TIME_US,
    SYS_SLEEP_MS,
    SYS_RTC,
    SYS_FS_EXISTS,
    SYS_FS_IS_DIR,
    SYS_FS_SIZE,
    SYS_FS_READ,
    SYS_FS_WRITE,
    SYS_FS_TOUCH,
    SYS_FS_MKDIR,
    SYS_FS_SPACE,
    SYS_FS_RM,
    SYS_FS_RENAME,
    SYS_YIELD,
    SYS_OS_VERSION,
    SYS_ARCH_NAME,
    SYS_CPU_NAME,
    SYS_BOARD_NAME,
    SYS_GFX_AVAIL,
    SYS_GFX_WIDTH,
    SYS_GFX_HEIGHT,
    SYS_GFX_CLEAR,
    SYS_GFX_PIXEL,
    SYS_GFX_FILL_RECT,
    SYS_GFX_DRAW_RECT,
    SYS_GFX_DRAW_STR,
    SYS_GFX_PRESENT,
    SYS_INPUT_POLL,
    /* Удобные мини-хелперы стандартной библиотеки */
    SYS_STRLEN,
    SYS_STRCMP,
    SYS_STRCPY,
    SYS_MEMSET,
    SYS_MEMCPY
};

/* ---------------- Типы и символы ---------------- */

enum {
    TY_VOID = 0,
    TY_CHAR,
    TY_UCHAR,
    TY_INT,
    TY_UINT,
    TY_LONG,
    TY_ULONG
};

typedef struct {
    uint8_t base;
    uint8_t ptr_depth;
    uint8_t is_array;
    uint32_t array_len;
} ctype_t;

enum {
    SYM_GLOBAL = 1,
    SYM_LOCAL,
    SYM_FUNC,
    SYM_SYSCALL,
    SYM_CONST
};

typedef struct {
    char     name[POSCC_MAX_IDENT];
    uint8_t  kind;
    ctype_t  type;
    int32_t  offset;     /* local offset, global data offset, func code offset, or syscall id */
    int64_t  const_val;  /* for SYM_CONST */
    int      defined;    /* for SYM_FUNC */
    int      param_count;
} sym_t;

typedef struct {
    char    name[POSCC_MAX_IDENT];
    int     is_str;
    int64_t num;
    char    str[64];
} def_t;

typedef struct {
    uint32_t patch_pos;
    int      sym_idx;
} call_fix_t;

/* ---------------- Токены ---------------- */

enum {
    TK_EOF = 0,
    TK_NUM = 256,
    TK_STR,
    TK_IDENT,
    /* Ключевые слова */
    TK_VOID, TK_CHAR, TK_INT, TK_LONG, TK_UNSIGNED, TK_CONST, TK_STATIC,
    TK_UINT8, TK_INT32, TK_UINT32, TK_UINT64, TK_INT64, TK_SIZE_T,
    TK_IF, TK_ELSE, TK_WHILE, TK_FOR, TK_RETURN, TK_BREAK, TK_CONTINUE, TK_SIZEOF,
    /* Многосимвольные операторы */
    TK_EQ, TK_NE, TK_LE, TK_GE, TK_SHL, TK_SHR,
    TK_LAND, TK_LOR, TK_INC, TK_DEC,
    TK_ADD_EQ, TK_SUB_EQ, TK_MUL_EQ, TK_DIV_EQ, TK_MOD_EQ
};

/* ---------------- Состояние компилятора ---------------- */

typedef struct {
    const char *filename;
    char        src[POSCC_MAX_SRC + 1];
    size_t      src_len;
    size_t      pos;
    int         line;

    int         tok;
    int64_t     tok_num;
    char        tok_str[256];
    size_t      tok_str_len;

    uint8_t     code[POSCC_MAX_CODE];
    uint32_t    code_len;
    uint8_t     data[POSCC_MAX_DATA];
    uint32_t    data_len;
    uint32_t    bss_len;

    sym_t       syms[POSCC_MAX_SYMS];
    int         sym_count;
    int         local_start;
    int32_t     local_bytes;

    def_t       defs[POSCC_MAX_DEFINES];
    int         def_count;

    call_fix_t  call_fixes[POSCC_MAX_CALL_FIX];
    int         call_fix_count;

    /* Стек циклов для break / continue */
    int         loop_depth;
    uint32_t    brk_patches[POSCC_MAX_LOOP_BRK];
    int         brk_loop[POSCC_MAX_LOOP_BRK];
    int         brk_count;
    uint32_t    cont_patches[POSCC_MAX_LOOP_BRK];
    int         cont_loop[POSCC_MAX_LOOP_BRK];
    int         cont_count;

    ctype_t     cur_ret_type;
    int         had_error;
} poscc_t;

static poscc_t g_cc;

/* ---------------- Отчёт об ошибках ---------------- */

static void cc_error(const char *msg) {
    if (g_cc.had_error) return;
    g_cc.had_error = 1;
    app_print(g_cc.filename ? g_cc.filename : "<src>");
    app_putc(':');
    print_int(g_cc.line);
    app_print(": error: ");
    app_print(msg);
    app_putc('\n');
}

/* ---------------- Вспомогательные функции типов ---------------- */

static size_t ctype_size(ctype_t t) {
    if (t.is_array) {
        ctype_t elem = t;
        elem.is_array = 0;
        elem.array_len = 0;
        return ctype_size(elem) * (size_t)t.array_len;
    }
    if (t.ptr_depth > 0) return sizeof(uintptr_t);
    switch (t.base) {
        case TY_VOID:  return 0;
        case TY_CHAR:
        case TY_UCHAR: return 1;
        case TY_INT:
        case TY_UINT:  return 4;
        case TY_LONG:
        case TY_ULONG: return 8;
        default:       return 4;
    }
}

static size_t ctype_deref_size(ctype_t t) {
    if (t.is_array) {
        t.is_array = 0;
        t.array_len = 0;
        return ctype_size(t);
    }
    if (t.ptr_depth == 0) return 1;
    t.ptr_depth--;
    size_t sz = ctype_size(t);
    return sz > 0 ? sz : 1;
}

static int ctype_is_ptr_like(ctype_t t) {
    return t.ptr_depth > 0 || t.is_array;
}

/* ---------------- Эмиссия байткода ---------------- */

static void emit_u8(uint8_t b) {
    if (g_cc.code_len + 1 > POSCC_MAX_CODE) { cc_error("bytecode overflow"); return; }
    g_cc.code[g_cc.code_len++] = b;
}

static void emit_i32(int32_t v) {
    if (g_cc.code_len + 4 > POSCC_MAX_CODE) { cc_error("bytecode overflow"); return; }
    c_memcpy(&g_cc.code[g_cc.code_len], &v, 4);
    g_cc.code_len += 4;
}

static void emit_i64(int64_t v) {
    if (g_cc.code_len + 8 > POSCC_MAX_CODE) { cc_error("bytecode overflow"); return; }
    c_memcpy(&g_cc.code[g_cc.code_len], &v, 8);
    g_cc.code_len += 8;
}

static void patch_i32(uint32_t pos, int32_t v) {
    if (pos + 4 <= g_cc.code_len) c_memcpy(&g_cc.code[pos], &v, 4);
}

static uint32_t emit_jump(uint8_t op) {
    emit_u8(op);
    uint32_t pos = g_cc.code_len;
    emit_i32(0);
    return pos;
}

static uint32_t add_string_literal(const char *s, size_t len) {
    if (g_cc.data_len + len + 1 > POSCC_MAX_DATA) {
        cc_error("data section overflow");
        return 0;
    }
    uint32_t off = g_cc.data_len;
    c_memcpy(&g_cc.data[off], s, len);
    g_cc.data[off + len] = '\0';
    g_cc.data_len += (uint32_t)(len + 1);
    return off;
}

static void emit_load(ctype_t t) {
    if (t.is_array) return; /* массив распадается в адрес, не загружаем */
    if (t.ptr_depth > 0) { emit_u8(OP_LOADPTR); return; }
    switch (t.base) {
        case TY_CHAR:  emit_u8(OP_LOAD8); break;
        case TY_UCHAR: emit_u8(OP_LOADU8); break;
        case TY_INT:   emit_u8(OP_LOAD32); break;
        case TY_UINT:  emit_u8(OP_LOADU32); break;
        case TY_LONG:
        case TY_ULONG: emit_u8(OP_LOAD64); break;
        default:       emit_u8(OP_LOAD32); break;
    }
}

static void emit_store(ctype_t t) {
    if (t.ptr_depth > 0) { emit_u8(OP_STOREPTR); return; }
    switch (t.base) {
        case TY_CHAR:
        case TY_UCHAR: emit_u8(OP_STORE8); break;
        case TY_INT:
        case TY_UINT:  emit_u8(OP_STORE32); break;
        case TY_LONG:
        case TY_ULONG: emit_u8(OP_STORE64); break;
        default:       emit_u8(OP_STORE32); break;
    }
}

/* ---------------- Лексер + мини-препроцессор ---------------- */

static char cur_ch(void) {
    return g_cc.pos < g_cc.src_len ? g_cc.src[g_cc.pos] : '\0';
}

static char peek_ch(void) {
    return (g_cc.pos + 1 < g_cc.src_len) ? g_cc.src[g_cc.pos + 1] : '\0';
}

static char next_ch(void) {
    if (g_cc.pos >= g_cc.src_len) return '\0';
    char c = g_cc.src[g_cc.pos++];
    if (c == '\n') g_cc.line++;
    return c;
}

static int parse_escape(void) {
    char c = next_ch();
    switch (c) {
        case 'n':  return '\n';
        case 'r':  return '\r';
        case 't':  return '\t';
        case 'b':  return '\b';
        case '0':  return '\0';
        case '\\': return '\\';
        case '\'': return '\'';
        case '"':  return '"';
        case 'x': {
            int v = 0;
            if (is_hex(cur_ch())) v = hex_val(next_ch());
            if (is_hex(cur_ch())) v = (v << 4) | hex_val(next_ch());
            return v;
        }
        default: return (unsigned char)c;
    }
}

static void add_define(const char *name, int is_str, int64_t num, const char *str) {
    for (int i = 0; i < g_cc.def_count; i++) {
        if (c_strcmp(g_cc.defs[i].name, name) == 0) {
            g_cc.defs[i].is_str = is_str;
            g_cc.defs[i].num = num;
            if (str) c_strcpy(g_cc.defs[i].str, str, sizeof(g_cc.defs[i].str));
            return;
        }
    }
    if (g_cc.def_count >= POSCC_MAX_DEFINES) return;
    def_t *d = &g_cc.defs[g_cc.def_count++];
    c_strcpy(d->name, name, sizeof(d->name));
    d->is_str = is_str;
    d->num = num;
    if (str) c_strcpy(d->str, str, sizeof(d->str));
    else d->str[0] = '\0';
}

static const def_t *find_define(const char *name) {
    for (int i = 0; i < g_cc.def_count; i++) {
        if (c_strcmp(g_cc.defs[i].name, name) == 0) return &g_cc.defs[i];
    }
    return 0;
}

static void handle_preprocessor_line(void) {
    while (cur_ch() == ' ' || cur_ch() == '\t') next_ch();
    char dir[16];
    size_t di = 0;
    while (is_alpha(cur_ch()) && di < sizeof(dir) - 1) dir[di++] = next_ch();
    dir[di] = '\0';

    if (c_strcmp(dir, "define") == 0) {
        while (cur_ch() == ' ' || cur_ch() == '\t') next_ch();
        char name[POSCC_MAX_IDENT];
        size_t ni = 0;
        while ((is_alpha(cur_ch()) || is_digit(cur_ch())) && ni < sizeof(name) - 1) {
            name[ni++] = next_ch();
        }
        name[ni] = '\0';
        while (cur_ch() == ' ' || cur_ch() == '\t') next_ch();
        if (name[0]) {
            if (cur_ch() == '"') {
                next_ch();
                char val[64];
                size_t vi = 0;
                while (cur_ch() && cur_ch() != '"' && cur_ch() != '\n') {
                    char ch = (cur_ch() == '\\') ? (next_ch(), (char)parse_escape()) : next_ch();
                    if (vi < sizeof(val) - 1) val[vi++] = ch;
                }
                if (cur_ch() == '"') next_ch();
                val[vi] = '\0';
                add_define(name, 1, 0, val);
            } else {
                int neg = 0;
                if (cur_ch() == '-') { neg = 1; next_ch(); }
                int64_t val = 0;
                if (cur_ch() == '0' && (peek_ch() == 'x' || peek_ch() == 'X')) {
                    next_ch(); next_ch();
                    while (is_hex(cur_ch())) val = (val << 4) + hex_val(next_ch());
                } else {
                    while (is_digit(cur_ch())) val = val * 10 + (next_ch() - '0');
                }
                if (neg) val = -val;
                add_define(name, 0, val, 0);
            }
        }
    }
    /* Остаток строки (включая #include, #ifdef и т.д.) пропускаем */
    while (cur_ch() && cur_ch() != '\n') next_ch();
    if (cur_ch() == '\n') next_ch();
}

static void skip_ws_and_comments(void) {
    for (;;) {
        char c = cur_ch();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            next_ch();
        } else if (c == '/' && peek_ch() == '/') {
            while (cur_ch() && cur_ch() != '\n') next_ch();
        } else if (c == '/' && peek_ch() == '*') {
            next_ch(); next_ch();
            while (cur_ch()) {
                if (cur_ch() == '*' && peek_ch() == '/') { next_ch(); next_ch(); break; }
                next_ch();
            }
        } else if (c == '#') {
            next_ch();
            handle_preprocessor_line();
        } else {
            break;
        }
    }
}

static void next_tok(void) {
    skip_ws_and_comments();
    char c = cur_ch();
    if (!c) { g_cc.tok = TK_EOF; return; }

    /* Числа */
    if (is_digit(c)) {
        int64_t v = 0;
        if (c == '0' && (peek_ch() == 'x' || peek_ch() == 'X')) {
            next_ch(); next_ch();
            while (is_hex(cur_ch())) v = (v << 4) + hex_val(next_ch());
        } else {
            while (is_digit(cur_ch())) v = v * 10 + (next_ch() - '0');
        }
        while (cur_ch() == 'u' || cur_ch() == 'U' || cur_ch() == 'l' || cur_ch() == 'L') next_ch();
        g_cc.tok = TK_NUM;
        g_cc.tok_num = v;
        return;
    }

    /* Символьный литерал */
    if (c == '\'') {
        next_ch();
        int v = (cur_ch() == '\\') ? (next_ch(), parse_escape()) : (unsigned char)next_ch();
        if (cur_ch() == '\'') next_ch();
        else cc_error("unterminated char literal");
        g_cc.tok = TK_NUM;
        g_cc.tok_num = v;
        return;
    }

    /* Строковый литерал */
    if (c == '"') {
        next_ch();
        size_t len = 0;
        for (;;) {
            while (cur_ch() && cur_ch() != '"') {
                char ch = (cur_ch() == '\\') ? (next_ch(), (char)parse_escape()) : next_ch();
                if (len < sizeof(g_cc.tok_str) - 1) g_cc.tok_str[len++] = ch;
            }
            if (cur_ch() == '"') next_ch();
            else { cc_error("unterminated string literal"); break; }
            /* Склейка соседних строковых литералов в C: "a" "b" */
            skip_ws_and_comments();
            if (cur_ch() == '"') { next_ch(); continue; }
            break;
        }
        g_cc.tok_str[len] = '\0';
        g_cc.tok_str_len = len;
        g_cc.tok = TK_STR;
        return;
    }

    /* Идентификаторы и ключевые слова */
    if (is_alpha(c)) {
        size_t len = 0;
        while ((is_alpha(cur_ch()) || is_digit(cur_ch())) && len < POSCC_MAX_IDENT - 1) {
            g_cc.tok_str[len++] = next_ch();
        }
        while (is_alpha(cur_ch()) || is_digit(cur_ch())) next_ch();
        g_cc.tok_str[len] = '\0';
        g_cc.tok_str_len = len;

        const def_t *d = find_define(g_cc.tok_str);
        if (d) {
            if (d->is_str) {
                c_strcpy(g_cc.tok_str, d->str, sizeof(g_cc.tok_str));
                g_cc.tok_str_len = c_strlen(g_cc.tok_str);
                g_cc.tok = TK_STR;
            } else {
                g_cc.tok = TK_NUM;
                g_cc.tok_num = d->num;
            }
            return;
        }

        if (c_strcmp(g_cc.tok_str, "void") == 0)     { g_cc.tok = TK_VOID; return; }
        if (c_strcmp(g_cc.tok_str, "char") == 0)     { g_cc.tok = TK_CHAR; return; }
        if (c_strcmp(g_cc.tok_str, "int") == 0)      { g_cc.tok = TK_INT; return; }
        if (c_strcmp(g_cc.tok_str, "long") == 0)     { g_cc.tok = TK_LONG; return; }
        if (c_strcmp(g_cc.tok_str, "unsigned") == 0) { g_cc.tok = TK_UNSIGNED; return; }
        if (c_strcmp(g_cc.tok_str, "const") == 0)    { g_cc.tok = TK_CONST; return; }
        if (c_strcmp(g_cc.tok_str, "static") == 0)   { g_cc.tok = TK_STATIC; return; }
        if (c_strcmp(g_cc.tok_str, "uint8_t") == 0)  { g_cc.tok = TK_UINT8; return; }
        if (c_strcmp(g_cc.tok_str, "int32_t") == 0)  { g_cc.tok = TK_INT32; return; }
        if (c_strcmp(g_cc.tok_str, "uint32_t") == 0) { g_cc.tok = TK_UINT32; return; }
        if (c_strcmp(g_cc.tok_str, "int64_t") == 0)  { g_cc.tok = TK_INT64; return; }
        if (c_strcmp(g_cc.tok_str, "uint64_t") == 0) { g_cc.tok = TK_UINT64; return; }
        if (c_strcmp(g_cc.tok_str, "size_t") == 0)   { g_cc.tok = TK_SIZE_T; return; }
        if (c_strcmp(g_cc.tok_str, "if") == 0)       { g_cc.tok = TK_IF; return; }
        if (c_strcmp(g_cc.tok_str, "else") == 0)     { g_cc.tok = TK_ELSE; return; }
        if (c_strcmp(g_cc.tok_str, "while") == 0)    { g_cc.tok = TK_WHILE; return; }
        if (c_strcmp(g_cc.tok_str, "for") == 0)      { g_cc.tok = TK_FOR; return; }
        if (c_strcmp(g_cc.tok_str, "return") == 0)   { g_cc.tok = TK_RETURN; return; }
        if (c_strcmp(g_cc.tok_str, "break") == 0)    { g_cc.tok = TK_BREAK; return; }
        if (c_strcmp(g_cc.tok_str, "continue") == 0) { g_cc.tok = TK_CONTINUE; return; }
        if (c_strcmp(g_cc.tok_str, "sizeof") == 0)   { g_cc.tok = TK_SIZEOF; return; }

        g_cc.tok = TK_IDENT;
        return;
    }

    /* Операторы */
    next_ch();
    char n = cur_ch();
    if (c == '=' && n == '=') { next_ch(); g_cc.tok = TK_EQ; return; }
    if (c == '!' && n == '=') { next_ch(); g_cc.tok = TK_NE; return; }
    if (c == '<' && n == '=') { next_ch(); g_cc.tok = TK_LE; return; }
    if (c == '>' && n == '=') { next_ch(); g_cc.tok = TK_GE; return; }
    if (c == '<' && n == '<') { next_ch(); g_cc.tok = TK_SHL; return; }
    if (c == '>' && n == '>') { next_ch(); g_cc.tok = TK_SHR; return; }
    if (c == '&' && n == '&') { next_ch(); g_cc.tok = TK_LAND; return; }
    if (c == '|' && n == '|') { next_ch(); g_cc.tok = TK_LOR; return; }
    if (c == '+' && n == '+') { next_ch(); g_cc.tok = TK_INC; return; }
    if (c == '-' && n == '-') { next_ch(); g_cc.tok = TK_DEC; return; }
    if (c == '+' && n == '=') { next_ch(); g_cc.tok = TK_ADD_EQ; return; }
    if (c == '-' && n == '=') { next_ch(); g_cc.tok = TK_SUB_EQ; return; }
    if (c == '*' && n == '=') { next_ch(); g_cc.tok = TK_MUL_EQ; return; }
    if (c == '/' && n == '=') { next_ch(); g_cc.tok = TK_DIV_EQ; return; }
    if (c == '%' && n == '=') { next_ch(); g_cc.tok = TK_MOD_EQ; return; }

    g_cc.tok = (unsigned char)c;
}

static int expect(int tk, const char *msg) {
    if (g_cc.tok != tk) { cc_error(msg); return 0; }
    next_tok();
    return 1;
}

/* ---------------- Таблица символов и встроенные API ---------------- */

static int find_sym(const char *name) {
    for (int i = g_cc.sym_count - 1; i >= 0; i--) {
        if (c_strcmp(g_cc.syms[i].name, name) == 0) return i;
    }
    return -1;
}

static int add_sym(const char *name, uint8_t kind, ctype_t type, int32_t offset) {
    if (g_cc.sym_count >= POSCC_MAX_SYMS) {
        cc_error("symbol table full");
        return -1;
    }
    int idx = g_cc.sym_count++;
    c_strcpy(g_cc.syms[idx].name, name, POSCC_MAX_IDENT);
    g_cc.syms[idx].kind = kind;
    g_cc.syms[idx].type = type;
    g_cc.syms[idx].offset = offset;
    g_cc.syms[idx].const_val = 0;
    g_cc.syms[idx].defined = 0;
    g_cc.syms[idx].param_count = 0;
    return idx;
}

static void add_const_sym(const char *name, int64_t val) {
    ctype_t t = { TY_INT, 0, 0, 0 };
    int idx = add_sym(name, SYM_CONST, t, 0);
    if (idx >= 0) g_cc.syms[idx].const_val = val;
}

static void add_syscall_sym(const char *name, int id, uint8_t ret_base, uint8_t ret_ptr, int argc) {
    ctype_t t = { ret_base, ret_ptr, 0, 0 };
    int idx = add_sym(name, SYM_SYSCALL, t, id);
    if (idx >= 0) g_cc.syms[idx].param_count = argc;
}

static void init_builtins(void) {
    add_const_sym("NULL", 0);

    add_const_sym("POS_COLOR_BLACK",         POS_COLOR_BLACK);
    add_const_sym("POS_COLOR_BLUE",          POS_COLOR_BLUE);
    add_const_sym("POS_COLOR_GREEN",         POS_COLOR_GREEN);
    add_const_sym("POS_COLOR_CYAN",          POS_COLOR_CYAN);
    add_const_sym("POS_COLOR_RED",           POS_COLOR_RED);
    add_const_sym("POS_COLOR_MAGENTA",       POS_COLOR_MAGENTA);
    add_const_sym("POS_COLOR_BROWN",         POS_COLOR_BROWN);
    add_const_sym("POS_COLOR_LIGHT_GREY",    POS_COLOR_LIGHT_GREY);
    add_const_sym("POS_COLOR_DARK_GREY",     POS_COLOR_DARK_GREY);
    add_const_sym("POS_COLOR_LIGHT_BLUE",    POS_COLOR_LIGHT_BLUE);
    add_const_sym("POS_COLOR_LIGHT_GREEN",   POS_COLOR_LIGHT_GREEN);
    add_const_sym("POS_COLOR_LIGHT_CYAN",    POS_COLOR_LIGHT_CYAN);
    add_const_sym("POS_COLOR_LIGHT_RED",     POS_COLOR_LIGHT_RED);
    add_const_sym("POS_COLOR_LIGHT_MAGENTA", POS_COLOR_LIGHT_MAGENTA);
    add_const_sym("POS_COLOR_YELLOW",        POS_COLOR_YELLOW);
    add_const_sym("POS_COLOR_WHITE",         POS_COLOR_WHITE);

    add_const_sym("POS_KEY_UP",        POS_KEY_UP);
    add_const_sym("POS_KEY_DOWN",      POS_KEY_DOWN);
    add_const_sym("POS_KEY_LEFT",      POS_KEY_LEFT);
    add_const_sym("POS_KEY_RIGHT",     POS_KEY_RIGHT);
    add_const_sym("POS_KEY_HOME",      POS_KEY_HOME);
    add_const_sym("POS_KEY_END",       POS_KEY_END);
    add_const_sym("POS_KEY_DEL",       POS_KEY_DEL);
    add_const_sym("POS_KEY_PAGE_UP",   POS_KEY_PAGE_UP);
    add_const_sym("POS_KEY_PAGE_DOWN", POS_KEY_PAGE_DOWN);

    add_const_sym("POS_EV_NONE",         POS_EV_NONE);
    add_const_sym("POS_EV_KEY",          POS_EV_KEY);
    add_const_sym("POS_EV_POINTER_DOWN", POS_EV_POINTER_DOWN);
    add_const_sym("POS_EV_POINTER_MOVE", POS_EV_POINTER_MOVE);
    add_const_sym("POS_EV_POINTER_UP",   POS_EV_POINTER_UP);

    add_syscall_sym("app_api_version", SYS_API_VERSION, TY_UINT, 0, 0);
    add_syscall_sym("app_print",       SYS_PRINT,       TY_VOID, 0, 1);
    add_syscall_sym("app_putc",        SYS_PUTC,        TY_VOID, 0, 1);
    add_syscall_sym("app_getc",        SYS_GETC,        TY_CHAR, 0, 0);
    add_syscall_sym("app_getc_nb",     SYS_GETC_NB,     TY_INT,  0, 0);
    add_syscall_sym("app_clear",       SYS_CLEAR,       TY_VOID, 0, 0);
    add_syscall_sym("app_goto",        SYS_GOTO,        TY_VOID, 0, 2);
    add_syscall_sym("app_set_color",   SYS_SET_COLOR,   TY_VOID, 0, 2);
    add_syscall_sym("app_reset_color", SYS_RESET_COLOR, TY_VOID, 0, 0);
    add_syscall_sym("app_alloc",       SYS_ALLOC,       TY_VOID, 1, 1);
    add_syscall_sym("app_free",        SYS_FREE,        TY_VOID, 0, 1);
    add_syscall_sym("app_mem_used",    SYS_MEM_USED,    TY_ULONG, 0, 0);
    add_syscall_sym("app_mem_total",   SYS_MEM_TOTAL,   TY_ULONG, 0, 0);
    add_syscall_sym("app_time_ms",     SYS_TIME_MS,     TY_ULONG, 0, 0);
    add_syscall_sym("app_time_us",     SYS_TIME_US,     TY_ULONG, 0, 0);
    add_syscall_sym("app_sleep_ms",    SYS_SLEEP_MS,    TY_VOID, 0, 1);
    add_syscall_sym("app_rtc",         SYS_RTC,         TY_VOID, 0, 6);
    add_syscall_sym("app_fs_exists",   SYS_FS_EXISTS,   TY_INT,  0, 1);
    add_syscall_sym("app_fs_is_dir",   SYS_FS_IS_DIR,   TY_INT,  0, 1);
    add_syscall_sym("app_fs_size",     SYS_FS_SIZE,     TY_LONG, 0, 1);
    add_syscall_sym("app_fs_read",     SYS_FS_READ,     TY_LONG, 0, 4);
    add_syscall_sym("app_fs_write",    SYS_FS_WRITE,    TY_INT,  0, 3);
    add_syscall_sym("app_fs_touch",    SYS_FS_TOUCH,    TY_INT,  0, 1);
    add_syscall_sym("app_fs_mkdir",    SYS_FS_MKDIR,    TY_INT,  0, 1);
    add_syscall_sym("app_fs_space",    SYS_FS_SPACE,    TY_VOID, 0, 2);
    add_syscall_sym("app_fs_rm",       SYS_FS_RM,       TY_INT,  0, 1);
    add_syscall_sym("app_fs_rename",   SYS_FS_RENAME,   TY_INT,  0, 2);
    add_syscall_sym("app_yield",       SYS_YIELD,       TY_VOID, 0, 0);
    add_syscall_sym("app_os_version",  SYS_OS_VERSION,  TY_CHAR, 1, 0);
    add_syscall_sym("app_arch_name",   SYS_ARCH_NAME,   TY_CHAR, 1, 0);
    add_syscall_sym("app_cpu_name",    SYS_CPU_NAME,    TY_CHAR, 1, 0);
    add_syscall_sym("app_board_name",  SYS_BOARD_NAME,  TY_CHAR, 1, 0);
    add_syscall_sym("app_gfx_available",   SYS_GFX_AVAIL,     TY_INT,  0, 0);
    add_syscall_sym("app_gfx_width",       SYS_GFX_WIDTH,     TY_INT,  0, 0);
    add_syscall_sym("app_gfx_height",      SYS_GFX_HEIGHT,    TY_INT,  0, 0);
    add_syscall_sym("app_gfx_clear",       SYS_GFX_CLEAR,     TY_VOID, 0, 1);
    add_syscall_sym("app_gfx_put_pixel",   SYS_GFX_PIXEL,     TY_VOID, 0, 3);
    add_syscall_sym("app_gfx_fill_rect",   SYS_GFX_FILL_RECT, TY_VOID, 0, 5);
    add_syscall_sym("app_gfx_draw_rect",   SYS_GFX_DRAW_RECT, TY_VOID, 0, 5);
    add_syscall_sym("app_gfx_draw_string", SYS_GFX_DRAW_STR,  TY_VOID, 0, 5);
    add_syscall_sym("app_gfx_present",     SYS_GFX_PRESENT,   TY_VOID, 0, 0);
    add_syscall_sym("app_input_poll",      SYS_INPUT_POLL,    TY_INT,  0, 1);

    add_syscall_sym("strlen", SYS_STRLEN, TY_ULONG, 0, 1);
    add_syscall_sym("strcmp", SYS_STRCMP, TY_INT,   0, 2);
    add_syscall_sym("strcpy", SYS_STRCPY, TY_CHAR,  1, 2);
    add_syscall_sym("memset", SYS_MEMSET, TY_VOID,  1, 3);
    add_syscall_sym("memcpy", SYS_MEMCPY, TY_VOID,  1, 3);
}

/* ---------------- Парсер типов ---------------- */

static int is_type_start(int tk) {
    return tk == TK_VOID || tk == TK_CHAR || tk == TK_INT || tk == TK_LONG ||
           tk == TK_UNSIGNED || tk == TK_CONST || tk == TK_STATIC ||
           tk == TK_UINT8 || tk == TK_INT32 || tk == TK_UINT32 ||
           tk == TK_INT64 || tk == TK_UINT64 || tk == TK_SIZE_T;
}

static ctype_t parse_type(void) {
    ctype_t t = { TY_INT, 0, 0, 0 };
    int uns = 0;
    int seen_base = 0;
    while (is_type_start(g_cc.tok)) {
        switch (g_cc.tok) {
            case TK_CONST:
            case TK_STATIC: break;
            case TK_UNSIGNED: uns = 1; break;
            case TK_VOID:   t.base = TY_VOID; seen_base = 1; break;
            case TK_CHAR:   t.base = uns ? TY_UCHAR : TY_CHAR; seen_base = 1; break;
            case TK_INT:    t.base = uns ? TY_UINT : TY_INT; seen_base = 1; break;
            case TK_LONG:   t.base = uns ? TY_ULONG : TY_LONG; seen_base = 1; break;
            case TK_UINT8:  t.base = TY_UCHAR; seen_base = 1; break;
            case TK_INT32:  t.base = TY_INT; seen_base = 1; break;
            case TK_UINT32: t.base = TY_UINT; seen_base = 1; break;
            case TK_INT64:  t.base = TY_LONG; seen_base = 1; break;
            case TK_UINT64:
            case TK_SIZE_T: t.base = TY_ULONG; seen_base = 1; break;
            default: break;
        }
        next_tok();
    }
    if (!seen_base && uns) t.base = TY_UINT;
    while (g_cc.tok == '*') {
        t.ptr_depth++;
        next_tok();
        while (g_cc.tok == TK_CONST) next_tok();
    }
    return t;
}

/* ---------------- Парсер выражений ---------------- */

typedef struct {
    ctype_t type;
    int     is_lval;
    int     is_const;
    int64_t const_val;
} expr_res_t;

static expr_res_t parse_expr(void);
static expr_res_t parse_assign(void);

static expr_res_t parse_primary(void) {
    expr_res_t res = { { TY_INT, 0, 0, 0 }, 0, 0, 0 };
    if (g_cc.had_error) return res;

    if (g_cc.tok == TK_NUM) {
        res.is_const = 1;
        res.const_val = g_cc.tok_num;
        emit_u8(OP_IMM);
        emit_i64(g_cc.tok_num);
        next_tok();
        return res;
    }

    if (g_cc.tok == TK_STR) {
        uint32_t off = add_string_literal(g_cc.tok_str, g_cc.tok_str_len);
        emit_u8(OP_ADDR_GLOB);
        emit_i32((int32_t)off);
        res.type.base = TY_CHAR;
        res.type.ptr_depth = 1;
        next_tok();
        return res;
    }

    if (g_cc.tok == '(') {
        next_tok();
        /* Приведение типа (type)expr */
        if (is_type_start(g_cc.tok)) {
            ctype_t cast_t = parse_type();
            expect(')', "expected ')' after cast");
            expr_res_t inner = parse_primary();
            if (inner.is_lval) emit_load(inner.type);
            res.type = cast_t;
            return res;
        }
        res = parse_expr();
        expect(')', "expected ')'");
        return res;
    }

    if (g_cc.tok == TK_IDENT) {
        char name[POSCC_MAX_IDENT];
        c_strcpy(name, g_cc.tok_str, sizeof(name));
        next_tok();

        int idx = find_sym(name);
        if (idx < 0) {
            cc_error("undeclared identifier");
            return res;
        }
        sym_t *s = &g_cc.syms[idx];

        /* Вызов функции или сисколла */
        if (g_cc.tok == '(') {
            next_tok();
            int argc = 0;
            if (g_cc.tok != ')') {
                for (;;) {
                    expr_res_t arg = parse_assign();
                    if (arg.is_lval) emit_load(arg.type);
                    argc++;
                    if (g_cc.tok == ',') { next_tok(); continue; }
                    break;
                }
            }
            expect(')', "expected ')' after arguments");

            if (s->kind == SYM_SYSCALL) {
                emit_u8(OP_SYSCALL);
                emit_u8((uint8_t)s->offset);
                emit_u8((uint8_t)argc);
                res.type = s->type;
                return res;
            }
            if (s->kind != SYM_FUNC) {
                cc_error("called object is not a function");
                return res;
            }
            emit_u8(OP_CALL);
            uint32_t fix_pos = g_cc.code_len;
            emit_i32(s->defined ? s->offset : 0);
            emit_u8((uint8_t)argc);
            if (!s->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                g_cc.call_fixes[g_cc.call_fix_count].sym_idx = idx;
                g_cc.call_fix_count++;
            }
            res.type = s->type;
            return res;
        }

        if (s->kind == SYM_CONST) {
            emit_u8(OP_IMM);
            emit_i64(s->const_val);
            res.type = s->type;
            res.is_const = 1;
            res.const_val = s->const_val;
            return res;
        }

        if (s->kind == SYM_LOCAL) {
            emit_u8(OP_ADDR_LOC);
            emit_i32(s->offset);
            res.type = s->type;
            res.is_lval = !s->type.is_array;
            return res;
        }

        if (s->kind == SYM_GLOBAL) {
            emit_u8(OP_ADDR_GLOB);
            emit_i32(s->offset);
            res.type = s->type;
            res.is_lval = !s->type.is_array;
            return res;
        }

        cc_error("invalid use of function identifier");
        return res;
    }

    cc_error("expected expression");
    return res;
}

static expr_res_t parse_postfix(void) {
    expr_res_t res = parse_primary();
    for (;;) {
        if (g_cc.tok == '[') {
            if (res.is_lval) emit_load(res.type);
            next_tok();
            expr_res_t idx = parse_expr();
            if (idx.is_lval) emit_load(idx.type);
            expect(']', "expected ']'");

            size_t esz = ctype_deref_size(res.type);
            if (esz > 1) {
                emit_u8(OP_IMM);
                emit_i64((int64_t)esz);
                emit_u8(OP_MUL);
            }
            emit_u8(OP_ADD);

            if (res.type.is_array) {
                res.type.is_array = 0;
                res.type.array_len = 0;
            } else if (res.type.ptr_depth > 0) {
                res.type.ptr_depth--;
            } else {
                cc_error("subscripted value is not an array or pointer");
            }
            res.is_lval = !res.type.is_array;
        } else if (g_cc.tok == TK_INC || g_cc.tok == TK_DEC) {
            int is_inc = (g_cc.tok == TK_INC);
            next_tok();
            if (!res.is_lval) { cc_error("lvalue required for ++/--"); return res; }
            int64_t step = ctype_is_ptr_like(res.type) ? (int64_t)ctype_deref_size(res.type) : 1;
            /* stack: [addr] -> хотим: старое значение на стеке, новое в памяти */
            emit_u8(OP_DUP);
            emit_load(res.type);     /* [addr, old] */
            emit_u8(OP_ADDR_LOC);    /* используем временный трюк без лишнего регистра? проще: */
            /* Подождите: OP_STORE оставляет новое значение. Для постфикса вернём old = new - step! */
            g_cc.code_len--; /* откатить OP_ADDR_LOC выше */
            emit_u8(OP_IMM);
            emit_i64(step);
            emit_u8(is_inc ? OP_ADD : OP_SUB); /* [addr, new] */
            emit_store(res.type);              /* [new] */
            emit_u8(OP_IMM);
            emit_i64(step);
            emit_u8(is_inc ? OP_SUB : OP_ADD); /* [old] */
            res.is_lval = 0;
        } else {
            break;
        }
    }
    return res;
}

static expr_res_t parse_unary(void) {
    if (g_cc.tok == '+') {
        next_tok();
        expr_res_t r = parse_unary();
        if (r.is_lval) { emit_load(r.type); r.is_lval = 0; }
        return r;
    }
    if (g_cc.tok == '-') {
        next_tok();
        expr_res_t r = parse_unary();
        if (r.is_lval) { emit_load(r.type); r.is_lval = 0; }
        emit_u8(OP_NEG);
        if (r.is_const) r.const_val = -r.const_val;
        return r;
    }
    if (g_cc.tok == '!') {
        next_tok();
        expr_res_t r = parse_unary();
        if (r.is_lval) { emit_load(r.type); r.is_lval = 0; }
        emit_u8(OP_NOT);
        r.type.base = TY_INT; r.type.ptr_depth = 0;
        return r;
    }
    if (g_cc.tok == '~') {
        next_tok();
        expr_res_t r = parse_unary();
        if (r.is_lval) { emit_load(r.type); r.is_lval = 0; }
        emit_u8(OP_BNOT);
        return r;
    }
    if (g_cc.tok == '&') {
        next_tok();
        expr_res_t r = parse_unary();
        if (!r.is_lval && !r.type.is_array) cc_error("lvalue required for '&'");
        r.is_lval = 0;
        r.type.ptr_depth++;
        return r;
    }
    if (g_cc.tok == '*') {
        next_tok();
        expr_res_t r = parse_unary();
        if (r.is_lval) emit_load(r.type);
        if (r.type.is_array) { r.type.is_array = 0; r.type.array_len = 0; }
        else if (r.type.ptr_depth > 0) r.type.ptr_depth--;
        else cc_error("invalid dereference");
        r.is_lval = !r.type.is_array;
        return r;
    }
    if (g_cc.tok == TK_INC || g_cc.tok == TK_DEC) {
        int is_inc = (g_cc.tok == TK_INC);
        next_tok();
        expr_res_t r = parse_unary();
        if (!r.is_lval) { cc_error("lvalue required for ++/--"); return r; }
        int64_t step = ctype_is_ptr_like(r.type) ? (int64_t)ctype_deref_size(r.type) : 1;
        emit_u8(OP_DUP);
        emit_load(r.type);
        emit_u8(OP_IMM);
        emit_i64(step);
        emit_u8(is_inc ? OP_ADD : OP_SUB);
        emit_store(r.type);
        r.is_lval = 0;
        return r;
    }
    if (g_cc.tok == TK_SIZEOF) {
        next_tok();
        size_t sz = 4;
        if (g_cc.tok == '(') {
            next_tok();
            if (is_type_start(g_cc.tok)) {
                ctype_t t = parse_type();
                sz = ctype_size(t);
            } else {
                uint32_t saved = g_cc.code_len;
                expr_res_t e = parse_expr();
                g_cc.code_len = saved; /* sizeof не вычисляет выражение в рантайме */
                sz = ctype_size(e.type);
            }
            expect(')', "expected ')' in sizeof");
        } else {
            uint32_t saved = g_cc.code_len;
            expr_res_t e = parse_unary();
            g_cc.code_len = saved;
            sz = ctype_size(e.type);
        }
        emit_u8(OP_IMM);
        emit_i64((int64_t)sz);
        expr_res_t r = { { TY_ULONG, 0, 0, 0 }, 0, 1, (int64_t)sz };
        return r;
    }
    return parse_postfix();
}

static expr_res_t load_if_lval(expr_res_t r) {
    if (r.is_lval) { emit_load(r.type); r.is_lval = 0; }
    return r;
}

static expr_res_t parse_mul(void) {
    expr_res_t l = parse_unary();
    while (g_cc.tok == '*' || g_cc.tok == '/' || g_cc.tok == '%') {
        int op = g_cc.tok;
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_unary());
        emit_u8(op == '*' ? OP_MUL : (op == '/' ? OP_DIV : OP_MOD));
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_add(void) {
    expr_res_t l = parse_mul();
    while (g_cc.tok == '+' || g_cc.tok == '-') {
        int op = g_cc.tok;
        l = load_if_lval(l);
        next_tok();
        expr_res_t r = load_if_lval(parse_mul());
        if (op == '+' && ctype_is_ptr_like(l.type) && !ctype_is_ptr_like(r.type)) {
            size_t esz = ctype_deref_size(l.type);
            if (esz > 1) { emit_u8(OP_IMM); emit_i64((int64_t)esz); emit_u8(OP_MUL); }
            emit_u8(OP_ADD);
        } else if (op == '-' && ctype_is_ptr_like(l.type) && !ctype_is_ptr_like(r.type)) {
            size_t esz = ctype_deref_size(l.type);
            if (esz > 1) { emit_u8(OP_IMM); emit_i64((int64_t)esz); emit_u8(OP_MUL); }
            emit_u8(OP_SUB);
        } else if (op == '-' && ctype_is_ptr_like(l.type) && ctype_is_ptr_like(r.type)) {
            size_t esz = ctype_deref_size(l.type);
            emit_u8(OP_SUB);
            if (esz > 1) { emit_u8(OP_IMM); emit_i64((int64_t)esz); emit_u8(OP_DIV); }
            l.type.base = TY_LONG; l.type.ptr_depth = 0; l.type.is_array = 0;
        } else {
            emit_u8(op == '+' ? OP_ADD : OP_SUB);
        }
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_shift(void) {
    expr_res_t l = parse_add();
    while (g_cc.tok == TK_SHL || g_cc.tok == TK_SHR) {
        int op = g_cc.tok;
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_add());
        emit_u8(op == TK_SHL ? OP_SHL : OP_SHR);
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_rel(void) {
    expr_res_t l = parse_shift();
    while (g_cc.tok == '<' || g_cc.tok == '>' || g_cc.tok == TK_LE || g_cc.tok == TK_GE) {
        int op = g_cc.tok;
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_shift());
        emit_u8(op == '<' ? OP_LT : (op == '>' ? OP_GT : (op == TK_LE ? OP_LE : OP_GE)));
        l.type.base = TY_INT; l.type.ptr_depth = 0; l.type.is_array = 0; l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_eq(void) {
    expr_res_t l = parse_rel();
    while (g_cc.tok == TK_EQ || g_cc.tok == TK_NE) {
        int op = g_cc.tok;
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_rel());
        emit_u8(op == TK_EQ ? OP_EQ : OP_NE);
        l.type.base = TY_INT; l.type.ptr_depth = 0; l.type.is_array = 0; l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_band(void) {
    expr_res_t l = parse_eq();
    while (g_cc.tok == '&') {
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_eq());
        emit_u8(OP_AND);
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_bxor(void) {
    expr_res_t l = parse_band();
    while (g_cc.tok == '^') {
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_band());
        emit_u8(OP_XOR);
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_bor(void) {
    expr_res_t l = parse_bxor();
    while (g_cc.tok == '|') {
        l = load_if_lval(l);
        next_tok();
        load_if_lval(parse_bxor());
        emit_u8(OP_OR);
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_land(void) {
    expr_res_t l = parse_bor();
    while (g_cc.tok == TK_LAND) {
        l = load_if_lval(l);
        next_tok();
        uint32_t jz = emit_jump(OP_JZ);
        load_if_lval(parse_bor());
        emit_u8(OP_NOT);
        emit_u8(OP_NOT);
        uint32_t jmp_end = emit_jump(OP_JMP);
        patch_i32(jz, (int32_t)g_cc.code_len);
        emit_u8(OP_IMM);
        emit_i64(0);
        patch_i32(jmp_end, (int32_t)g_cc.code_len);
        l.type.base = TY_INT; l.type.ptr_depth = 0; l.type.is_array = 0; l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_lor(void) {
    expr_res_t l = parse_land();
    while (g_cc.tok == TK_LOR) {
        l = load_if_lval(l);
        next_tok();
        uint32_t jnz = emit_jump(OP_JNZ);
        load_if_lval(parse_land());
        emit_u8(OP_NOT);
        emit_u8(OP_NOT);
        uint32_t jmp_end = emit_jump(OP_JMP);
        patch_i32(jnz, (int32_t)g_cc.code_len);
        emit_u8(OP_IMM);
        emit_i64(1);
        patch_i32(jmp_end, (int32_t)g_cc.code_len);
        l.type.base = TY_INT; l.type.ptr_depth = 0; l.type.is_array = 0; l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_ternary(void) {
    expr_res_t c = parse_lor();
    if (g_cc.tok == '?') {
        c = load_if_lval(c);
        next_tok();
        uint32_t jz = emit_jump(OP_JZ);
        expr_res_t t = load_if_lval(parse_expr());
        expect(':', "expected ':' in ternary");
        uint32_t jmp_end = emit_jump(OP_JMP);
        patch_i32(jz, (int32_t)g_cc.code_len);
        load_if_lval(parse_ternary());
        patch_i32(jmp_end, (int32_t)g_cc.code_len);
        return t;
    }
    return c;
}

static expr_res_t parse_assign(void) {
    expr_res_t l = parse_ternary();
    if (g_cc.tok == '=' || g_cc.tok == TK_ADD_EQ || g_cc.tok == TK_SUB_EQ ||
        g_cc.tok == TK_MUL_EQ || g_cc.tok == TK_DIV_EQ || g_cc.tok == TK_MOD_EQ) {
        int op = g_cc.tok;
        if (!l.is_lval) { cc_error("lvalue required as left operand of assignment"); return l; }
        next_tok();
        if (op == '=') {
            load_if_lval(parse_assign());
            emit_store(l.type);
        } else {
            emit_u8(OP_DUP);
            emit_load(l.type);
            load_if_lval(parse_assign());
            if ((op == TK_ADD_EQ || op == TK_SUB_EQ) && ctype_is_ptr_like(l.type)) {
                size_t esz = ctype_deref_size(l.type);
                if (esz > 1) { emit_u8(OP_IMM); emit_i64((int64_t)esz); emit_u8(OP_MUL); }
            }
            emit_u8(op == TK_ADD_EQ ? OP_ADD :
                    op == TK_SUB_EQ ? OP_SUB :
                    op == TK_MUL_EQ ? OP_MUL :
                    op == TK_DIV_EQ ? OP_DIV : OP_MOD);
            emit_store(l.type);
        }
        l.is_lval = 0;
        l.is_const = 0;
    }
    return l;
}

static expr_res_t parse_expr(void) {
    expr_res_t r = parse_assign();
    while (g_cc.tok == ',') {
        r = load_if_lval(r);
        emit_u8(OP_POP);
        next_tok();
        r = parse_assign();
    }
    return r;
}

/* ---------------- Операторы и объявления ---------------- */

static void parse_stmt(void);

static int32_t alloc_local_slot(size_t bytes) {
    if (bytes < 8) bytes = 8;
    bytes = (bytes + 7u) & ~((size_t)7u);
    int32_t off = g_cc.local_bytes;
    g_cc.local_bytes += (int32_t)bytes;
    return off;
}

static void parse_local_decl(void) {
    ctype_t base_t = parse_type();
    for (;;) {
        ctype_t t = base_t;
        while (g_cc.tok == '*') { t.ptr_depth++; next_tok(); }
        if (g_cc.tok != TK_IDENT) { cc_error("expected variable name"); return; }
        char name[POSCC_MAX_IDENT];
        c_strcpy(name, g_cc.tok_str, sizeof(name));
        next_tok();

        if (g_cc.tok == '[') {
            next_tok();
            if (g_cc.tok != TK_NUM || g_cc.tok_num <= 0) {
                cc_error("expected positive array size");
                return;
            }
            t.is_array = 1;
            t.array_len = (uint32_t)g_cc.tok_num;
            next_tok();
            expect(']', "expected ']'");
        }

        int32_t off = alloc_local_slot(ctype_size(t));
        add_sym(name, SYM_LOCAL, t, off);

        if (g_cc.tok == '=') {
            next_tok();
            if (t.is_array) {
                cc_error("array initializer not supported (assign elements or use app_fs_read/memset)");
                return;
            }
            emit_u8(OP_ADDR_LOC);
            emit_i32(off);
            load_if_lval(parse_assign());
            emit_store(t);
            emit_u8(OP_POP);
        }

        if (g_cc.tok == ',') { next_tok(); continue; }
        break;
    }
    expect(';', "expected ';' after declaration");
}

static void parse_block(void) {
    expect('{', "expected '{'");
    int saved_syms = g_cc.sym_count;
    while (g_cc.tok != '}' && g_cc.tok != TK_EOF && !g_cc.had_error) {
        if (is_type_start(g_cc.tok)) parse_local_decl();
        else parse_stmt();
    }
    g_cc.sym_count = saved_syms;
    expect('}', "expected '}'");
}

static void patch_loop_breaks(int loop_id, uint32_t break_target, uint32_t cont_target) {
    for (int i = 0; i < g_cc.brk_count; i++) {
        if (g_cc.brk_loop[i] == loop_id) patch_i32(g_cc.brk_patches[i], (int32_t)break_target);
    }
    for (int i = 0; i < g_cc.cont_count; i++) {
        if (g_cc.cont_loop[i] == loop_id) patch_i32(g_cc.cont_patches[i], (int32_t)cont_target);
    }
    while (g_cc.brk_count > 0 && g_cc.brk_loop[g_cc.brk_count - 1] == loop_id) g_cc.brk_count--;
    while (g_cc.cont_count > 0 && g_cc.cont_loop[g_cc.cont_count - 1] == loop_id) g_cc.cont_count--;
}

static void parse_stmt(void) {
    if (g_cc.had_error) return;

    if (g_cc.tok == '{') { parse_block(); return; }
    if (g_cc.tok == ';') { next_tok(); return; }

    if (g_cc.tok == TK_IF) {
        next_tok();
        expect('(', "expected '(' after if");
        load_if_lval(parse_expr());
        expect(')', "expected ')'");
        uint32_t jz = emit_jump(OP_JZ);
        parse_stmt();
        if (g_cc.tok == TK_ELSE) {
            next_tok();
            uint32_t jmp_end = emit_jump(OP_JMP);
            patch_i32(jz, (int32_t)g_cc.code_len);
            parse_stmt();
            patch_i32(jmp_end, (int32_t)g_cc.code_len);
        } else {
            patch_i32(jz, (int32_t)g_cc.code_len);
        }
        return;
    }

    if (g_cc.tok == TK_WHILE) {
        next_tok();
        int loop_id = ++g_cc.loop_depth;
        uint32_t cond_pos = g_cc.code_len;
        expect('(', "expected '(' after while");
        load_if_lval(parse_expr());
        expect(')', "expected ')'");
        uint32_t jz = emit_jump(OP_JZ);
        parse_stmt();
        uint32_t back = emit_jump(OP_JMP);
        patch_i32(back, (int32_t)cond_pos);
        uint32_t end_pos = g_cc.code_len;
        patch_i32(jz, (int32_t)end_pos);
        patch_loop_breaks(loop_id, end_pos, cond_pos);
        g_cc.loop_depth--;
        return;
    }

    if (g_cc.tok == TK_FOR) {
        next_tok();
        int loop_id = ++g_cc.loop_depth;
        int saved_syms = g_cc.sym_count;
        expect('(', "expected '(' after for");
        if (g_cc.tok != ';') {
            if (is_type_start(g_cc.tok)) parse_local_decl();
            else {
                load_if_lval(parse_expr());
                emit_u8(OP_POP);
                expect(';', "expected ';' in for");
            }
        } else {
            next_tok();
        }

        uint32_t cond_pos = g_cc.code_len;
        uint32_t jz = 0;
        int has_cond = (g_cc.tok != ';');
        if (has_cond) {
            load_if_lval(parse_expr());
            jz = emit_jump(OP_JZ);
        }
        expect(';', "expected ';' in for");

        uint32_t body_jmp = emit_jump(OP_JMP);
        uint32_t step_pos = g_cc.code_len;
        if (g_cc.tok != ')') {
            load_if_lval(parse_expr());
            emit_u8(OP_POP);
        }
        expect(')', "expected ')' in for");
        uint32_t to_cond = emit_jump(OP_JMP);
        patch_i32(to_cond, (int32_t)cond_pos);

        patch_i32(body_jmp, (int32_t)g_cc.code_len);
        parse_stmt();
        uint32_t to_step = emit_jump(OP_JMP);
        patch_i32(to_step, (int32_t)step_pos);

        uint32_t end_pos = g_cc.code_len;
        if (has_cond) patch_i32(jz, (int32_t)end_pos);
        patch_loop_breaks(loop_id, end_pos, step_pos);
        g_cc.sym_count = saved_syms;
        g_cc.loop_depth--;
        return;
    }

    if (g_cc.tok == TK_BREAK) {
        next_tok();
        if (g_cc.loop_depth == 0) { cc_error("break outside loop"); return; }
        if (g_cc.brk_count < POSCC_MAX_LOOP_BRK) {
            g_cc.brk_loop[g_cc.brk_count] = g_cc.loop_depth;
            g_cc.brk_patches[g_cc.brk_count++] = emit_jump(OP_JMP);
        }
        expect(';', "expected ';'");
        return;
    }

    if (g_cc.tok == TK_CONTINUE) {
        next_tok();
        if (g_cc.loop_depth == 0) { cc_error("continue outside loop"); return; }
        if (g_cc.cont_count < POSCC_MAX_LOOP_BRK) {
            g_cc.cont_loop[g_cc.cont_count] = g_cc.loop_depth;
            g_cc.cont_patches[g_cc.cont_count++] = emit_jump(OP_JMP);
        }
        expect(';', "expected ';'");
        return;
    }

    if (g_cc.tok == TK_RETURN) {
        next_tok();
        if (g_cc.tok != ';') {
            load_if_lval(parse_expr());
        } else {
            emit_u8(OP_IMM);
            emit_i64(0);
        }
        emit_u8(OP_RET);
        expect(';', "expected ';'");
        return;
    }

    load_if_lval(parse_expr());
    emit_u8(OP_POP);
    expect(';', "expected ';'");
}

/* ---------------- Верхний уровень: глобалы и функции ---------------- */

static void parse_top_level(void) {
    ctype_t base_t = parse_type();
    if (g_cc.tok != TK_IDENT) { cc_error("expected identifier at top level"); return; }

    char name[POSCC_MAX_IDENT];
    c_strcpy(name, g_cc.tok_str, sizeof(name));
    next_tok();

    /* Функция */
    if (g_cc.tok == '(') {
        next_tok();
        int fn_idx = find_sym(name);
        if (fn_idx < 0) fn_idx = add_sym(name, SYM_FUNC, base_t, 0);
        if (fn_idx < 0) return;

        int saved_syms = g_cc.sym_count;
        g_cc.local_bytes = 0;

        int param_count = 0;
        if (g_cc.tok == TK_VOID && (peek_ch() == ')' || g_cc.src[g_cc.pos] == ')')) {
            /* обработается ниже, но надёжнее проверить следующий токен */
        }
        if (g_cc.tok != ')') {
            if (g_cc.tok == TK_VOID) {
                next_tok();
                if (g_cc.tok != ')') cc_error("unexpected parameter after void");
            } else {
                for (;;) {
                    ctype_t pt = parse_type();
                    char pname[POSCC_MAX_IDENT];
                    pname[0] = '\0';
                    if (g_cc.tok == TK_IDENT) {
                        c_strcpy(pname, g_cc.tok_str, sizeof(pname));
                        next_tok();
                    }
                    int32_t off = alloc_local_slot(ctype_size(pt));
                    if (pname[0]) add_sym(pname, SYM_LOCAL, pt, off);
                    param_count++;
                    if (g_cc.tok == ',') { next_tok(); continue; }
                    break;
                }
            }
        }
        expect(')', "expected ')' after parameters");

        if (g_cc.tok == ';') {
            next_tok();
            g_cc.sym_count = saved_syms;
            g_cc.syms[fn_idx].param_count = param_count;
            return;
        }

        g_cc.syms[fn_idx].offset = (int32_t)g_cc.code_len;
        g_cc.syms[fn_idx].defined = 1;
        g_cc.syms[fn_idx].param_count = param_count;
        g_cc.cur_ret_type = base_t;

        emit_u8(OP_ENTER);
        uint32_t frame_patch = g_cc.code_len;
        emit_i32(0);

        parse_block();
        patch_i32(frame_patch, g_cc.local_bytes);

        /* Гарантированный возврат в конце функции */
        emit_u8(OP_IMM);
        emit_i64(0);
        emit_u8(OP_RET);

        g_cc.sym_count = saved_syms;
        return;
    }

    /* Глобальная переменная */
    for (;;) {
        ctype_t t = base_t;
        if (g_cc.tok == '[') {
            next_tok();
            if (g_cc.tok != TK_NUM || g_cc.tok_num <= 0) {
                cc_error("expected positive global array size");
                return;
            }
            t.is_array = 1;
            t.array_len = (uint32_t)g_cc.tok_num;
            next_tok();
            expect(']', "expected ']'");
        }
        size_t sz = ctype_size(t);
        if (sz < 8) sz = 8;
        sz = (sz + 7u) & ~((size_t)7u);
        if (g_cc.data_len + sz > POSCC_MAX_DATA) {
            cc_error("global data overflow");
            return;
        }
        uint32_t off = g_cc.data_len;
        c_memset(&g_cc.data[off], 0, sz);
        g_cc.data_len += (uint32_t)sz;
        add_sym(name, SYM_GLOBAL, t, (int32_t)off);

        if (g_cc.tok == '=') {
            next_tok();
            int neg = 0;
            if (g_cc.tok == '-') { neg = 1; next_tok(); }
            if (g_cc.tok != TK_NUM) { cc_error("global initializer must be constant integer"); return; }
            int64_t val = neg ? -g_cc.tok_num : g_cc.tok_num;
            next_tok();
            size_t vsz = ctype_size(t);
            if (vsz <= 8) c_memcpy(&g_cc.data[off], &val, vsz);
        }

        if (g_cc.tok == ',') {
            next_tok();
            while (g_cc.tok == '*') { base_t.ptr_depth++; next_tok(); }
            if (g_cc.tok != TK_IDENT) { cc_error("expected identifier"); return; }
            c_strcpy(name, g_cc.tok_str, sizeof(name));
            next_tok();
            continue;
        }
        break;
    }
    expect(';', "expected ';'");
}

static int compile_source(const char *filename, const char *src, size_t src_len, uint32_t *out_entry) {
    c_memset(&g_cc, 0, sizeof(g_cc));
    g_cc.filename = filename;
    if (src_len > POSCC_MAX_SRC) {
        cc_error("source file too large");
        return -1;
    }
    c_memcpy(g_cc.src, src, src_len);
    g_cc.src[src_len] = '\0';
    g_cc.src_len = src_len;
    g_cc.line = 1;

    init_builtins();
    next_tok();

    while (g_cc.tok != TK_EOF && !g_cc.had_error) {
        parse_top_level();
    }
    if (g_cc.had_error) return -1;

    /* Пропатчим вызовы функций, объявленных ниже места вызова */
    for (int i = 0; i < g_cc.call_fix_count; i++) {
        int sidx = g_cc.call_fixes[i].sym_idx;
        if (!g_cc.syms[sidx].defined) {
            app_print("link error: undefined function '");
            app_print(g_cc.syms[sidx].name);
            app_print("'\n");
            return -1;
        }
        patch_i32(g_cc.call_fixes[i].patch_pos, g_cc.syms[sidx].offset);
    }

    int entry_idx = find_sym("main");
    if (entry_idx < 0 || g_cc.syms[entry_idx].kind != SYM_FUNC)
        entry_idx = find_sym("app_main_args");
    if (entry_idx < 0 || g_cc.syms[entry_idx].kind != SYM_FUNC)
        entry_idx = find_sym("app_main");

    if (entry_idx < 0 || g_cc.syms[entry_idx].kind != SYM_FUNC || !g_cc.syms[entry_idx].defined) {
        app_print("link error: no main() or app_main() entry point\n");
        return -1;
    }

    *out_entry = (uint32_t)g_cc.syms[entry_idx].offset;
    return 0;
}

/* ---------------- Виртуальная машина ---------------- */

typedef struct {
    uint32_t ret_ip;
    uint32_t prev_mem_sp;
    uint32_t prev_fp;
} vm_frame_t;

typedef struct {
    const uint8_t *code;
    uint32_t       code_len;
    uint8_t        data_mem[POSCC_VM_DATA_CAP];
    uint8_t        stack_mem[POSCC_VM_MEM_CAP];
    int64_t        eval[POSCC_VM_EVAL_CAP];
    int            esp;
    vm_frame_t     frames[POSCC_VM_FRAME_CAP];
    int            fsp;
    uint32_t       mem_sp;
    uint32_t       fp;
    uint32_t       ip;
} vm_t;

static vm_t g_vm;

static uint8_t vm_u8(void) {
    return (g_vm.ip < g_vm.code_len) ? g_vm.code[g_vm.ip++] : 0;
}

static int32_t vm_i32(void) {
    int32_t v = 0;
    if (g_vm.ip + 4 <= g_vm.code_len) {
        c_memcpy(&v, &g_vm.code[g_vm.ip], 4);
        g_vm.ip += 4;
    }
    return v;
}

static int64_t vm_i64(void) {
    int64_t v = 0;
    if (g_vm.ip + 8 <= g_vm.code_len) {
        c_memcpy(&v, &g_vm.code[g_vm.ip], 8);
        g_vm.ip += 8;
    }
    return v;
}

static void vm_push(int64_t v) {
    if (g_vm.esp < POSCC_VM_EVAL_CAP) g_vm.eval[g_vm.esp++] = v;
}

static int64_t vm_pop(void) {
    return (g_vm.esp > 0) ? g_vm.eval[--g_vm.esp] : 0;
}

static int64_t vm_syscall(uint8_t id, uint8_t argc) {
    int64_t a[8] = {0};
    for (int i = (int)argc - 1; i >= 0; i--) {
        int64_t v = vm_pop();
        if (i < 8) a[i] = v;
    }
    switch (id) {
        case SYS_API_VERSION: return (int64_t)app_api_version();
        case SYS_PRINT:       app_print((const char *)(uintptr_t)a[0]); return 0;
        case SYS_PUTC:        app_putc((char)a[0]); return 0;
        case SYS_GETC:        return (int64_t)(unsigned char)app_getc();
        case SYS_GETC_NB:     return (int64_t)app_getc_nb();
        case SYS_CLEAR:       app_clear(); return 0;
        case SYS_GOTO:        app_goto((int)a[0], (int)a[1]); return 0;
        case SYS_SET_COLOR:   app_set_color((uint8_t)a[0], (uint8_t)a[1]); return 0;
        case SYS_RESET_COLOR: app_reset_color(); return 0;
        case SYS_ALLOC:       return (int64_t)(uintptr_t)app_alloc((size_t)a[0]);
        case SYS_FREE:        app_free((void *)(uintptr_t)a[0]); return 0;
        case SYS_MEM_USED:    return (int64_t)app_mem_used();
        case SYS_MEM_TOTAL:   return (int64_t)app_mem_total();
        case SYS_TIME_MS:     return (int64_t)app_time_ms();
        case SYS_TIME_US:     return (int64_t)app_time_us();
        case SYS_SLEEP_MS:    app_sleep_ms((uint32_t)a[0]); return 0;
        case SYS_RTC:
            app_rtc((int *)(uintptr_t)a[0], (int *)(uintptr_t)a[1],
                    (int *)(uintptr_t)a[2], (int *)(uintptr_t)a[3],
                    (int *)(uintptr_t)a[4], (int *)(uintptr_t)a[5]);
            return 0;
        case SYS_FS_EXISTS:   return (int64_t)app_fs_exists((const char *)(uintptr_t)a[0]);
        case SYS_FS_IS_DIR:   return (int64_t)app_fs_is_dir((const char *)(uintptr_t)a[0]);
        case SYS_FS_SIZE:     return (int64_t)app_fs_size((const char *)(uintptr_t)a[0]);
        case SYS_FS_READ:
            return (int64_t)app_fs_read((const char *)(uintptr_t)a[0], (size_t)a[1],
                                        (void *)(uintptr_t)a[2], (size_t)a[3]);
        case SYS_FS_WRITE:
            return (int64_t)app_fs_write((const char *)(uintptr_t)a[0],
                                         (const void *)(uintptr_t)a[1], (size_t)a[2]);
        case SYS_FS_TOUCH:    return (int64_t)app_fs_touch((const char *)(uintptr_t)a[0]);
        case SYS_FS_MKDIR:    return (int64_t)app_fs_mkdir((const char *)(uintptr_t)a[0]);
        case SYS_FS_SPACE:
            app_fs_space((uint32_t *)(uintptr_t)a[0], (uint32_t *)(uintptr_t)a[1]);
            return 0;
        case SYS_FS_RM:
            return (int64_t)app_fs_rm((const char *)(uintptr_t)a[0]);
        case SYS_FS_RENAME:
            return (int64_t)app_fs_rename((const char *)(uintptr_t)a[0], (const char *)(uintptr_t)a[1]);
        case SYS_YIELD:       app_yield(); return 0;
        case SYS_OS_VERSION:  return (int64_t)(uintptr_t)app_os_version();
        case SYS_ARCH_NAME:   return (int64_t)(uintptr_t)app_arch_name();
        case SYS_CPU_NAME:    return (int64_t)(uintptr_t)app_cpu_name();
        case SYS_BOARD_NAME:  return (int64_t)(uintptr_t)app_board_name();
        case SYS_GFX_AVAIL:   return (int64_t)app_gfx_available();
        case SYS_GFX_WIDTH:   return (int64_t)app_gfx_width();
        case SYS_GFX_HEIGHT:  return (int64_t)app_gfx_height();
        case SYS_GFX_CLEAR:   app_gfx_clear((uint8_t)a[0]); return 0;
        case SYS_GFX_PIXEL:   app_gfx_put_pixel((int)a[0], (int)a[1], (uint8_t)a[2]); return 0;
        case SYS_GFX_FILL_RECT:
            app_gfx_fill_rect((int)a[0], (int)a[1], (int)a[2], (int)a[3], (uint8_t)a[4]);
            return 0;
        case SYS_GFX_DRAW_RECT:
            app_gfx_draw_rect((int)a[0], (int)a[1], (int)a[2], (int)a[3], (uint8_t)a[4]);
            return 0;
        case SYS_GFX_DRAW_STR:
            app_gfx_draw_string((int)a[0], (int)a[1], (const char *)(uintptr_t)a[2],
                                (uint8_t)a[3], (uint8_t)a[4]);
            return 0;
        case SYS_GFX_PRESENT: app_gfx_present(); return 0;
        case SYS_INPUT_POLL:  return (int64_t)app_input_poll((pos_input_event_t *)(uintptr_t)a[0]);
        case SYS_STRLEN:      return (int64_t)c_strlen((const char *)(uintptr_t)a[0]);
        case SYS_STRCMP:      return (int64_t)c_strcmp((const char *)(uintptr_t)a[0], (const char *)(uintptr_t)a[1]);
        case SYS_STRCPY: {
            char *d = (char *)(uintptr_t)a[0];
            const char *s = (const char *)(uintptr_t)a[1];
            size_t i = 0;
            while (s && s[i]) { d[i] = s[i]; i++; }
            d[i] = '\0';
            return a[0];
        }
        case SYS_MEMSET:
            c_memset((void *)(uintptr_t)a[0], (uint8_t)a[1], (size_t)a[2]);
            return a[0];
        case SYS_MEMCPY:
            c_memcpy((void *)(uintptr_t)a[0], (const void *)(uintptr_t)a[1], (size_t)a[2]);
            return a[0];
        default: return 0;
    }
}

static int vm_run(const uint8_t *code, uint32_t code_len,
                  const uint8_t *data, uint32_t data_len,
                  uint32_t entry_off, int argc, char **argv) {
    if (data_len > POSCC_VM_DATA_CAP) return -1;
    c_memset(&g_vm, 0, sizeof(g_vm));
    g_vm.code = code;
    g_vm.code_len = code_len;
    c_memcpy(g_vm.data_mem, data, data_len);
    g_vm.ip = entry_off;

    /* Передаём argc, argv в точку входа (если функция принимает параметры) */
    vm_push((int64_t)argc);
    vm_push((int64_t)(uintptr_t)argv);

    /* Начальный кадр: return из entry завершает ВМ */
    g_vm.frames[0].ret_ip = code_len;
    g_vm.frames[0].prev_mem_sp = 0;
    g_vm.frames[0].prev_fp = 0;
    g_vm.fsp = 1;

    uint32_t steps = 0;
    while (g_vm.ip < g_vm.code_len) {
        if (++steps > POSCC_VM_MAX_STEPS) {
            app_print("vm error: execution step limit reached\n");
            return -1;
        }
        uint8_t op = vm_u8();
        switch (op) {
            case OP_HALT: return (int)vm_pop();
            case OP_IMM:  vm_push(vm_i64()); break;
            case OP_DUP:  vm_push(g_vm.esp > 0 ? g_vm.eval[g_vm.esp - 1] : 0); break;
            case OP_POP:  vm_pop(); break;

            case OP_ADDR_LOC: {
                int32_t off = vm_i32();
                vm_push((int64_t)(uintptr_t)&g_vm.stack_mem[g_vm.fp + (uint32_t)off]);
                break;
            }
            case OP_ADDR_GLOB: {
                int32_t off = vm_i32();
                vm_push((int64_t)(uintptr_t)&g_vm.data_mem[(uint32_t)off]);
                break;
            }
            case OP_LOAD8: {
                uintptr_t a = (uintptr_t)vm_pop();
                vm_push(a ? (int64_t)(*(const int8_t *)a) : 0);
                break;
            }
            case OP_LOADU8: {
                uintptr_t a = (uintptr_t)vm_pop();
                vm_push(a ? (int64_t)(*(const uint8_t *)a) : 0);
                break;
            }
            case OP_LOAD32: {
                uintptr_t a = (uintptr_t)vm_pop();
                int32_t v = 0;
                if (a) c_memcpy(&v, (const void *)a, 4);
                vm_push((int64_t)v);
                break;
            }
            case OP_LOADU32: {
                uintptr_t a = (uintptr_t)vm_pop();
                uint32_t v = 0;
                if (a) c_memcpy(&v, (const void *)a, 4);
                vm_push((int64_t)v);
                break;
            }
            case OP_LOAD64: {
                uintptr_t a = (uintptr_t)vm_pop();
                int64_t v = 0;
                if (a) c_memcpy(&v, (const void *)a, 8);
                vm_push(v);
                break;
            }
            case OP_LOADPTR: {
                uintptr_t a = (uintptr_t)vm_pop();
                uintptr_t v = 0;
                if (a) c_memcpy(&v, (const void *)a, sizeof(uintptr_t));
                vm_push((int64_t)v);
                break;
            }
            case OP_STORE8: {
                int64_t v = vm_pop();
                uintptr_t a = (uintptr_t)vm_pop();
                if (a) *(uint8_t *)a = (uint8_t)v;
                vm_push(v);
                break;
            }
            case OP_STORE32: {
                int64_t v = vm_pop();
                uintptr_t a = (uintptr_t)vm_pop();
                int32_t v32 = (int32_t)v;
                if (a) c_memcpy((void *)a, &v32, 4);
                vm_push(v);
                break;
            }
            case OP_STORE64: {
                int64_t v = vm_pop();
                uintptr_t a = (uintptr_t)vm_pop();
                if (a) c_memcpy((void *)a, &v, 8);
                vm_push(v);
                break;
            }
            case OP_STOREPTR: {
                int64_t v = vm_pop();
                uintptr_t a = (uintptr_t)vm_pop();
                uintptr_t vp = (uintptr_t)v;
                if (a) c_memcpy((void *)a, &vp, sizeof(uintptr_t));
                vm_push(v);
                break;
            }

            case OP_ADD: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a + b); break; }
            case OP_SUB: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a - b); break; }
            case OP_MUL: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a * b); break; }
            case OP_DIV: {
                int64_t b = vm_pop(), a = vm_pop();
                if (b == 0) { app_print("vm error: division by zero\n"); return -1; }
                vm_push(a / b);
                break;
            }
            case OP_MOD: {
                int64_t b = vm_pop(), a = vm_pop();
                if (b == 0) { app_print("vm error: modulo by zero\n"); return -1; }
                vm_push(a % b);
                break;
            }
            case OP_SHL: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a << (b & 63)); break; }
            case OP_SHR: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a >> (b & 63)); break; }
            case OP_AND: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a & b); break; }
            case OP_OR:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a | b); break; }
            case OP_XOR: { int64_t b = vm_pop(), a = vm_pop(); vm_push(a ^ b); break; }
            case OP_EQ:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a == b); break; }
            case OP_NE:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a != b); break; }
            case OP_LT:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a < b); break; }
            case OP_LE:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a <= b); break; }
            case OP_GT:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a > b); break; }
            case OP_GE:  { int64_t b = vm_pop(), a = vm_pop(); vm_push(a >= b); break; }
            case OP_NEG: { vm_push(-vm_pop()); break; }
            case OP_NOT: { vm_push(!vm_pop()); break; }
            case OP_BNOT:{ vm_push(~vm_pop()); break; }

            case OP_JMP: { g_vm.ip = (uint32_t)vm_i32(); break; }
            case OP_JZ:  { uint32_t t = (uint32_t)vm_i32(); if (!vm_pop()) g_vm.ip = t; break; }
            case OP_JNZ: { uint32_t t = (uint32_t)vm_i32(); if (vm_pop()) g_vm.ip = t; break; }

            case OP_ENTER: {
                int32_t fbytes = vm_i32();
                if (g_vm.mem_sp + (uint32_t)fbytes > POSCC_VM_MEM_CAP) {
                    app_print("vm error: stack overflow\n");
                    return -1;
                }
                g_vm.fp = g_vm.mem_sp;
                g_vm.mem_sp += (uint32_t)fbytes;
                c_memset(&g_vm.stack_mem[g_vm.fp], 0, (size_t)fbytes);

                /* Аргументы на стеке выражений укладываются в первые слоты кадра (по 8 байт) */
                /* Внутри OP_CALL/entry мы знаем сколько аргументов передано через argc на eval */
                /* См. OP_CALL ниже: аргументы передаются через временный буфер при входе! */
                break;
            }

            case OP_CALL: {
                uint32_t target = (uint32_t)vm_i32();
                uint8_t argc = vm_u8();
                if (g_vm.fsp >= POSCC_VM_FRAME_CAP) {
                    app_print("vm error: call depth exceeded\n");
                    return -1;
                }
                /* Снимаем аргументы, чтобы уложить их в новый кадр после OP_ENTER */
                int64_t args_tmp[16] = {0};
                for (int i = (int)argc - 1; i >= 0; i--) {
                    int64_t v = vm_pop();
                    if (i < 16) args_tmp[i] = v;
                }
                g_vm.frames[g_vm.fsp].ret_ip = g_vm.ip;
                g_vm.frames[g_vm.fsp].prev_mem_sp = g_vm.mem_sp;
                g_vm.frames[g_vm.fsp].prev_fp = g_vm.fp;
                g_vm.fsp++;
                g_vm.ip = target;

                /* Если следующая инструкция OP_ENTER — сразу копируем аргументы в слоты */
                if (g_vm.ip < g_vm.code_len && g_vm.code[g_vm.ip] == OP_ENTER) {
                    g_vm.ip++;
                    int32_t fbytes = vm_i32();
                    if (g_vm.mem_sp + (uint32_t)fbytes > POSCC_VM_MEM_CAP) {
                        app_print("vm error: stack overflow\n");
                        return -1;
                    }
                    g_vm.fp = g_vm.mem_sp;
                    g_vm.mem_sp += (uint32_t)fbytes;
                    c_memset(&g_vm.stack_mem[g_vm.fp], 0, (size_t)fbytes);
                    for (uint8_t i = 0; i < argc && i < 16; i++) {
                        uint32_t slot = (uint32_t)i * 8u;
                        if (slot + 8 <= (uint32_t)fbytes) {
                            c_memcpy(&g_vm.stack_mem[g_vm.fp + slot], &args_tmp[i], 8);
                        }
                    }
                }
                break;
            }

            case OP_RET: {
                int64_t rv = vm_pop();
                if (g_vm.fsp <= 1) return (int)rv;
                g_vm.fsp--;
                g_vm.ip = g_vm.frames[g_vm.fsp].ret_ip;
                g_vm.mem_sp = g_vm.frames[g_vm.fsp].prev_mem_sp;
                g_vm.fp = g_vm.frames[g_vm.fsp].prev_fp;
                vm_push(rv);
                break;
            }

            case OP_SYSCALL: {
                uint8_t id = vm_u8();
                uint8_t argc = vm_u8();
                vm_push(vm_syscall(id, argc));
                break;
            }

            default:
                app_print("vm error: invalid opcode\n");
                return -1;
        }

        /* Особая обработка входа в entry (первый OP_ENTER с argc/argv на eval) */
        if (op == OP_ENTER && g_vm.fsp == 1 && g_vm.esp >= 2 && g_vm.mem_sp >= 16) {
            int64_t argv_v = vm_pop();
            int64_t argc_v = vm_pop();
            c_memcpy(&g_vm.stack_mem[g_vm.fp + 0], &argc_v, 8);
            c_memcpy(&g_vm.stack_mem[g_vm.fp + 8], &argv_v, 8);
        }
    }
    return 0;
}

/* ---------------- Публичные функции poscc.h ---------------- */

static uint8_t g_pbin_buf[sizeof(pbin_hdr_t) + POSCC_MAX_CODE + POSCC_MAX_DATA];

int poscc_compile_file(const char *src_path, const char *out_path) {
    if (!src_path || !out_path) return -1;
    if (!app_fs_exists(src_path) || app_fs_is_dir(src_path)) {
        app_print("cc: file not found: ");
        app_print(src_path ? src_path : "");
        app_putc('\n');
        return -1;
    }
    long sz = app_fs_size(src_path);
    if (sz < 0 || sz > POSCC_MAX_SRC) {
        app_print("cc: invalid or too large source file\n");
        return -1;
    }

    static char src_buf[POSCC_MAX_SRC + 1];
    long rd = app_fs_read(src_path, 0, src_buf, (size_t)sz);
    if (rd < 0) {
        app_print("cc: read failed\n");
        return -1;
    }
    src_buf[rd] = '\0';

    uint32_t entry_off = 0;
    if (compile_source(src_path, src_buf, (size_t)rd, &entry_off) != 0) return -1;

    pbin_hdr_t hdr;
    hdr.magic     = PBIN_MAGIC;
    hdr.version   = PBIN_VERSION;
    hdr.code_size = g_cc.code_len;
    hdr.data_size = g_cc.data_len;
    hdr.bss_size  = g_cc.bss_len;
    hdr.entry_off = entry_off;

    size_t total = sizeof(hdr) + hdr.code_size + hdr.data_size;
    c_memcpy(g_pbin_buf, &hdr, sizeof(hdr));
    c_memcpy(g_pbin_buf + sizeof(hdr), g_cc.code, hdr.code_size);
    c_memcpy(g_pbin_buf + sizeof(hdr) + hdr.code_size, g_cc.data, hdr.data_size);

    app_fs_touch(out_path);
    if (app_fs_write(out_path, g_pbin_buf, total) != 0) {
        app_print("cc: write failed: ");
        app_print(out_path);
        app_putc('\n');
        return -1;
    }
    return 0;
}

int poscc_is_pbin(const char *path) {
    if (!path || !app_fs_exists(path) || app_fs_is_dir(path)) return 0;
    pbin_hdr_t hdr;
    if (app_fs_read(path, 0, &hdr, sizeof(hdr)) != (long)sizeof(hdr)) return 0;
    return hdr.magic == PBIN_MAGIC && hdr.version == PBIN_VERSION;
}

int poscc_exec_file(const char *pbin_path, int argc, char **argv) {
    if (!pbin_path || !app_fs_exists(pbin_path) || app_fs_is_dir(pbin_path)) {
        app_print("exec: file not found\n");
        return -1;
    }
    long sz = app_fs_size(pbin_path);
    if (sz < (long)sizeof(pbin_hdr_t) || (size_t)sz > sizeof(g_pbin_buf)) {
        app_print("exec: invalid pbin size\n");
        return -1;
    }
    if (app_fs_read(pbin_path, 0, g_pbin_buf, (size_t)sz) != sz) {
        app_print("exec: read failed\n");
        return -1;
    }
    pbin_hdr_t hdr;
    c_memcpy(&hdr, g_pbin_buf, sizeof(hdr));
    if (hdr.magic != PBIN_MAGIC || hdr.version != PBIN_VERSION ||
        sizeof(hdr) + hdr.code_size + hdr.data_size > (size_t)sz) {
        app_print("exec: invalid pbin header\n");
        return -1;
    }
    const uint8_t *code = g_pbin_buf + sizeof(hdr);
    const uint8_t *data = code + hdr.code_size;
    return vm_run(code, hdr.code_size, data, hdr.data_size, hdr.entry_off, argc, argv);
}

int poscc_compile_and_run(const char *src_path, int argc, char **argv) {
    if (!src_path || !app_fs_exists(src_path) || app_fs_is_dir(src_path)) {
        app_print("cc: file not found\n");
        return -1;
    }
    long sz = app_fs_size(src_path);
    if (sz < 0 || sz > POSCC_MAX_SRC) {
        app_print("cc: invalid or too large source file\n");
        return -1;
    }
    static char src_buf[POSCC_MAX_SRC + 1];
    long rd = app_fs_read(src_path, 0, src_buf, (size_t)sz);
    if (rd < 0) return -1;
    src_buf[rd] = '\0';

    uint32_t entry_off = 0;
    if (compile_source(src_path, src_buf, (size_t)rd, &entry_off) != 0) return -1;
    return vm_run(g_cc.code, g_cc.code_len, g_cc.data, g_cc.data_len, entry_off, argc, argv);
}
