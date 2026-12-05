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
#define POSCC_MAX_CODE      24576
#define POSCC_MAX_DATA      4096
#define POSCC_MAX_SYMS      384
#define POSCC_MAX_DEFINES   64
#define POSCC_MAX_CALL_FIX  192
#define POSCC_MAX_LOOP_BRK  64
#define POSCC_MAX_IDENT     48
#define POSCC_MAX_STRUCTS   16
#define POSCC_MAX_FIELDS    16
#define POSCC_MAX_METHODS   16
#define POSCC_MAX_PARAMS    8
#define POSCC_MAX_INLINES   48
#define POSCC_MAX_DTOR_VARS 64
#define POSCC_MAX_USING_NS  8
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
    SYS_MEMCPY,
    SYS_PRINT_INT,
    SYS_PRINT_BOOL,
    /* Новые вызовы API добавляются только В КОНЕЦ: номера записаны в готовые
     * .pbin, и вставка в середину сломала бы уже скомпилированные программы. */
    SYS_UPTIME_S
};

/* ---------------- Типы и символы ---------------- */

enum {
    TY_VOID = 0,
    TY_BOOL,
    TY_CHAR,
    TY_UCHAR,
    TY_INT,
    TY_UINT,
    TY_LONG,
    TY_ULONG,
    TY_STRUCT
};

typedef struct {
    uint8_t  base;
    uint8_t  ptr_depth;
    uint8_t  is_array;
    uint8_t  is_ref;
    int16_t  struct_id;
    uint32_t array_len;
} ctype_t;

typedef struct {
    char    name[POSCC_MAX_IDENT];
    ctype_t type;
    int32_t offset;
    uint8_t is_private;
} struct_field_t;

typedef struct {
    char    name[POSCC_MAX_IDENT];
    char    mangled[POSCC_MAX_IDENT];
    int     sym_idx;
    ctype_t ret_type;
    uint8_t is_private;
    uint8_t is_ctor;
    uint8_t is_dtor;
    int     param_count;
} struct_method_t;

typedef struct {
    char            name[POSCC_MAX_IDENT];
    uint32_t        size;
    int             is_class;
    int             base_id;
    struct_field_t  fields[POSCC_MAX_FIELDS];
    int             field_count;
    struct_method_t methods[POSCC_MAX_METHODS];
    int             method_count;
    int             has_dtor;
    int             dtor_sym_idx;
} struct_def_t;

typedef struct {
    int     struct_id;
    int     sym_idx;
    int     is_ctor;
    int     is_dtor;
    size_t  body_pos;
    int     body_line;
    size_t  end_pos;
    int     end_line;
} inline_method_t;

typedef struct {
    int32_t offset;
    int     dtor_sym_idx;
    int     scope_depth;
} dtor_var_t;

enum {
    SYM_GLOBAL = 1,
    SYM_LOCAL,
    SYM_FUNC,
    SYM_SYSCALL,
    SYM_CONST,
    SYM_OSTREAM,
    SYM_ENDL
};

typedef struct {
    char     name[POSCC_MAX_IDENT];
    uint8_t  kind;
    ctype_t  type;
    int32_t  offset;     /* local offset, global data offset, func code offset, or syscall id */
    int64_t  const_val;  /* for SYM_CONST */
    int      defined;    /* for SYM_FUNC */
    int      param_count;
    ctype_t  param_types[POSCC_MAX_PARAMS];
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
    TK_VOID, TK_BOOL, TK_CHAR, TK_INT, TK_LONG, TK_UNSIGNED, TK_CONST, TK_STATIC,
    TK_UINT8, TK_INT32, TK_UINT32, TK_UINT64, TK_INT64, TK_SIZE_T,
    TK_IF, TK_ELSE, TK_WHILE, TK_FOR, TK_RETURN, TK_BREAK, TK_CONTINUE, TK_SIZEOF,
    TK_STRUCT,
    /* Ключевые слова C++ */
    TK_CLASS, TK_PUBLIC, TK_PRIVATE, TK_PROTECTED,
    TK_NEW, TK_DELETE, TK_THIS, TK_TRUE, TK_FALSE, TK_NULLPTR,
    TK_NAMESPACE, TK_USING, TK_AUTO, TK_INLINE, TK_VIRTUAL, TK_OVERRIDE,
    TK_STATIC_CAST, TK_REINTERPRET_CAST, TK_CONST_CAST,
    /* Многосимвольные операторы */
    TK_EQ, TK_NE, TK_LE, TK_GE, TK_SHL, TK_SHR,
    TK_LAND, TK_LOR, TK_INC, TK_DEC,
    TK_ADD_EQ, TK_SUB_EQ, TK_MUL_EQ, TK_DIV_EQ, TK_MOD_EQ,
    TK_ARROW, TK_SCOPE
};

/* ---------------- Состояние компилятора ---------------- */

typedef struct {
    const char *filename;
    int         cpp_mode;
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

    struct_def_t structs[POSCC_MAX_STRUCTS];
    int          struct_count;
    inline_method_t inlines[POSCC_MAX_INLINES];
    int          inline_count;

    dtor_var_t  dtor_vars[POSCC_MAX_DTOR_VARS];
    int         dtor_var_count;
    int         scope_depth;

    int         cur_class_id;
    int32_t     cur_this_off;
    char        cur_ns[POSCC_MAX_IDENT];
    char        using_ns[POSCC_MAX_USING_NS][POSCC_MAX_IDENT];
    int         using_ns_count;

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

static ctype_t make_ctype(uint8_t base, uint8_t ptr_depth) {
    ctype_t t = { base, ptr_depth, 0, 0, -1, 0 };
    return t;
}

static size_t ctype_size(ctype_t t) {
    if (t.is_array) {
        ctype_t elem = t;
        elem.is_array = 0;
        elem.array_len = 0;
        return ctype_size(elem) * (size_t)t.array_len;
    }
    if (t.ptr_depth > 0) return sizeof(uintptr_t);
    switch (t.base) {
        case TY_VOID:   return 0;
        case TY_BOOL:
        case TY_CHAR:
        case TY_UCHAR:  return 1;
        case TY_INT:
        case TY_UINT:   return 4;
        case TY_LONG:
        case TY_ULONG:  return 8;
        case TY_STRUCT:
            if (t.struct_id >= 0 && t.struct_id < g_cc.struct_count) {
                uint32_t sz = g_cc.structs[t.struct_id].size;
                return sz > 0 ? (size_t)sz : 1;
            }
            return 8;
        default:        return 4;
    }
}

static size_t ctype_slot_size(ctype_t t) {
    if (t.is_ref) return sizeof(uintptr_t);
    return ctype_size(t);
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

static int ctype_eq(ctype_t a, ctype_t b) {
    return a.base == b.base && a.ptr_depth == b.ptr_depth &&
           a.is_array == b.is_array && a.is_ref == b.is_ref &&
           a.struct_id == b.struct_id;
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
    if (t.base == TY_STRUCT) return; /* объект структуры остаётся адресом */
    switch (t.base) {
        case TY_BOOL:
        case TY_UCHAR: emit_u8(OP_LOADU8); break;
        case TY_CHAR:  emit_u8(OP_LOAD8); break;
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
        case TY_BOOL:
            emit_u8(OP_NOT);
            emit_u8(OP_NOT);
            emit_u8(OP_STORE8);
            break;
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
        if (c_strcmp(g_cc.tok_str, "struct") == 0)   { g_cc.tok = TK_STRUCT; return; }

        if (g_cc.cpp_mode) {
            if (c_strcmp(g_cc.tok_str, "bool") == 0)             { g_cc.tok = TK_BOOL; return; }
            if (c_strcmp(g_cc.tok_str, "true") == 0)             { g_cc.tok = TK_TRUE; return; }
            if (c_strcmp(g_cc.tok_str, "false") == 0)            { g_cc.tok = TK_FALSE; return; }
            if (c_strcmp(g_cc.tok_str, "nullptr") == 0)          { g_cc.tok = TK_NULLPTR; return; }
            if (c_strcmp(g_cc.tok_str, "class") == 0)            { g_cc.tok = TK_CLASS; return; }
            if (c_strcmp(g_cc.tok_str, "public") == 0)           { g_cc.tok = TK_PUBLIC; return; }
            if (c_strcmp(g_cc.tok_str, "private") == 0)          { g_cc.tok = TK_PRIVATE; return; }
            if (c_strcmp(g_cc.tok_str, "protected") == 0)        { g_cc.tok = TK_PROTECTED; return; }
            if (c_strcmp(g_cc.tok_str, "new") == 0)              { g_cc.tok = TK_NEW; return; }
            if (c_strcmp(g_cc.tok_str, "delete") == 0)           { g_cc.tok = TK_DELETE; return; }
            if (c_strcmp(g_cc.tok_str, "this") == 0)             { g_cc.tok = TK_THIS; return; }
            if (c_strcmp(g_cc.tok_str, "namespace") == 0)        { g_cc.tok = TK_NAMESPACE; return; }
            if (c_strcmp(g_cc.tok_str, "using") == 0)            { g_cc.tok = TK_USING; return; }
            if (c_strcmp(g_cc.tok_str, "auto") == 0)             { g_cc.tok = TK_AUTO; return; }
            if (c_strcmp(g_cc.tok_str, "inline") == 0)           { g_cc.tok = TK_INLINE; return; }
            if (c_strcmp(g_cc.tok_str, "virtual") == 0)          { g_cc.tok = TK_VIRTUAL; return; }
            if (c_strcmp(g_cc.tok_str, "override") == 0)         { g_cc.tok = TK_OVERRIDE; return; }
            if (c_strcmp(g_cc.tok_str, "static_cast") == 0)      { g_cc.tok = TK_STATIC_CAST; return; }
            if (c_strcmp(g_cc.tok_str, "reinterpret_cast") == 0) { g_cc.tok = TK_REINTERPRET_CAST; return; }
            if (c_strcmp(g_cc.tok_str, "const_cast") == 0)       { g_cc.tok = TK_CONST_CAST; return; }
        }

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
    if (c == '-' && n == '>') { next_ch(); g_cc.tok = TK_ARROW; return; }
    if (g_cc.cpp_mode && c == ':' && n == ':') { next_ch(); g_cc.tok = TK_SCOPE; return; }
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

static void qualify_name(const char *ns, const char *name, char *out, size_t max) {
    if (!ns || !ns[0]) {
        c_strcpy(out, name, max);
        return;
    }
    size_t n = 0;
    for (size_t i = 0; ns[i] && n < max - 1; i++) out[n++] = ns[i];
    if (n + 2 < max) { out[n++] = ':'; out[n++] = ':'; }
    for (size_t i = 0; name[i] && n < max - 1; i++) out[n++] = name[i];
    out[n] = '\0';
}

static int find_sym_exact(const char *name) {
    for (int i = g_cc.sym_count - 1; i >= 0; i--) {
        if (c_strcmp(g_cc.syms[i].name, name) == 0) return i;
    }
    return -1;
}

static int find_sym(const char *name) {
    int idx = find_sym_exact(name);
    if (idx >= 0 || !g_cc.cpp_mode) return idx;
    char qname[POSCC_MAX_IDENT];
    if (g_cc.cur_ns[0]) {
        qualify_name(g_cc.cur_ns, name, qname, sizeof(qname));
        idx = find_sym_exact(qname);
        if (idx >= 0) return idx;
    }
    for (int u = g_cc.using_ns_count - 1; u >= 0; u--) {
        qualify_name(g_cc.using_ns[u], name, qname, sizeof(qname));
        idx = find_sym_exact(qname);
        if (idx >= 0) return idx;
    }
    return -1;
}

static int find_func_overload(const char *name, int argc, const ctype_t *arg_types) {
    if (!g_cc.cpp_mode) return find_sym(name);
    /* Точное совпадение имени, числа и типов параметров */
    for (int pass = 0; pass < 3; pass++) {
        for (int i = g_cc.sym_count - 1; i >= 0; i--) {
            sym_t *s = &g_cc.syms[i];
            if (s->kind != SYM_FUNC && s->kind != SYM_SYSCALL) continue;
            int name_match = (c_strcmp(s->name, name) == 0);
            if (!name_match && g_cc.cur_ns[0]) {
                char qname[POSCC_MAX_IDENT];
                qualify_name(g_cc.cur_ns, name, qname, sizeof(qname));
                if (c_strcmp(s->name, qname) == 0) name_match = 1;
            }
            if (!name_match) {
                for (int u = 0; u < g_cc.using_ns_count; u++) {
                    char qname[POSCC_MAX_IDENT];
                    qualify_name(g_cc.using_ns[u], name, qname, sizeof(qname));
                    if (c_strcmp(s->name, qname) == 0) { name_match = 1; break; }
                }
            }
            if (!name_match) continue;
            if (pass == 0 && s->param_count == argc) {
                int exact = 1;
                for (int a = 0; a < argc && a < POSCC_MAX_PARAMS; a++) {
                    if (!ctype_eq(s->param_types[a], arg_types[a])) { exact = 0; break; }
                }
                if (exact) return i;
            } else if (pass == 1 && s->param_count == argc) {
                return i;
            } else if (pass == 2) {
                return i;
            }
        }
    }
    return -1;
}

static int find_struct(const char *name) {
    for (int i = g_cc.struct_count - 1; i >= 0; i--) {
        if (c_strcmp(g_cc.structs[i].name, name) == 0) return i;
    }
    if (g_cc.cpp_mode) {
        char qname[POSCC_MAX_IDENT];
        if (g_cc.cur_ns[0]) {
            qualify_name(g_cc.cur_ns, name, qname, sizeof(qname));
            for (int i = g_cc.struct_count - 1; i >= 0; i--) {
                if (c_strcmp(g_cc.structs[i].name, qname) == 0) return i;
            }
        }
        for (int u = g_cc.using_ns_count - 1; u >= 0; u--) {
            qualify_name(g_cc.using_ns[u], name, qname, sizeof(qname));
            for (int i = g_cc.struct_count - 1; i >= 0; i--) {
                if (c_strcmp(g_cc.structs[i].name, qname) == 0) return i;
            }
        }
    }
    return -1;
}

static int find_field(int sid, const char *name) {
    if (sid < 0 || sid >= g_cc.struct_count) return -1;
    struct_def_t *st = &g_cc.structs[sid];
    for (int i = 0; i < st->field_count; i++) {
        if (c_strcmp(st->fields[i].name, name) == 0) return i;
    }
    return -1;
}

static int find_method(int sid, const char *name, int argc, const ctype_t *arg_types) {
    if (sid < 0 || sid >= g_cc.struct_count) return -1;
    struct_def_t *st = &g_cc.structs[sid];
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < st->method_count; i++) {
            struct_method_t *m = &st->methods[i];
            if (c_strcmp(m->name, name) != 0) continue;
            sym_t *s = &g_cc.syms[m->sym_idx];
            if (pass == 0 && m->param_count == argc) {
                int exact = 1;
                for (int a = 0; a < argc && a + 1 < POSCC_MAX_PARAMS; a++) {
                    if (!ctype_eq(s->param_types[a + 1], arg_types[a])) { exact = 0; break; }
                }
                if (exact) return i;
            } else if (pass == 1 && m->param_count == argc) {
                return i;
            } else if (pass == 2) {
                return i;
            }
        }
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
    for (int i = 0; i < POSCC_MAX_PARAMS; i++) {
        g_cc.syms[idx].param_types[i] = make_ctype(TY_INT, 0);
    }
    return idx;
}

static void add_const_sym(const char *name, int64_t val) {
    ctype_t t = make_ctype(TY_INT, 0);
    int idx = add_sym(name, SYM_CONST, t, 0);
    if (idx >= 0) g_cc.syms[idx].const_val = val;
}

static void add_syscall_sym(const char *name, int id, uint8_t ret_base, uint8_t ret_ptr, int argc) {
    ctype_t t = make_ctype(ret_base, ret_ptr);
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
    add_syscall_sym("app_uptime_s",    SYS_UPTIME_S,    TY_ULONG, 0, 0);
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

    if (g_cc.cpp_mode) {
        add_sym("std::cout", SYM_OSTREAM, make_ctype(TY_VOID, 0), 0);
        add_sym("std::endl", SYM_ENDL,    make_ctype(TY_VOID, 0), 0);
        add_syscall_sym("std::strlen", SYS_STRLEN, TY_ULONG, 0, 1);
        add_syscall_sym("std::strcmp", SYS_STRCMP, TY_INT,   0, 2);
        add_syscall_sym("std::strcpy", SYS_STRCPY, TY_CHAR,  1, 2);
        add_syscall_sym("std::memset", SYS_MEMSET, TY_VOID,  1, 3);
        add_syscall_sym("std::memcpy", SYS_MEMCPY, TY_VOID,  1, 3);
        add_syscall_sym("std::malloc", SYS_ALLOC,  TY_VOID,  1, 1);
        add_syscall_sym("std::free",   SYS_FREE,   TY_VOID,  0, 1);
        add_syscall_sym("malloc",      SYS_ALLOC,  TY_VOID,  1, 1);
        add_syscall_sym("free",        SYS_FREE,   TY_VOID,  0, 1);
    }
}

/* ---------------- Парсер типов ---------------- */

static int is_type_start(int tk) {
    if (tk == TK_VOID || tk == TK_BOOL || tk == TK_CHAR || tk == TK_INT || tk == TK_LONG ||
        tk == TK_UNSIGNED || tk == TK_CONST || tk == TK_STATIC ||
        tk == TK_UINT8 || tk == TK_INT32 || tk == TK_UINT32 ||
        tk == TK_INT64 || tk == TK_UINT64 || tk == TK_SIZE_T ||
        tk == TK_STRUCT) {
        return 1;
    }
    if (g_cc.cpp_mode) {
        if (tk == TK_CLASS || tk == TK_AUTO || tk == TK_INLINE || tk == TK_VIRTUAL) return 1;
        if (tk == TK_IDENT && find_struct(g_cc.tok_str) >= 0) return 1;
    }
    return 0;
}

static ctype_t parse_type(void) {
    ctype_t t = make_ctype(TY_INT, 0);
    int uns = 0;
    int seen_base = 0;
    while (is_type_start(g_cc.tok)) {
        if (seen_base && (g_cc.tok == TK_IDENT || g_cc.tok == TK_STRUCT || g_cc.tok == TK_CLASS)) break;
        switch (g_cc.tok) {
            case TK_CONST:
            case TK_STATIC:
            case TK_INLINE:
            case TK_VIRTUAL:
                next_tok();
                continue;
            case TK_UNSIGNED: uns = 1; next_tok(); continue;
            case TK_VOID:   t.base = TY_VOID; seen_base = 1; next_tok(); continue;
            case TK_BOOL:   t.base = TY_BOOL; seen_base = 1; next_tok(); continue;
            case TK_CHAR:   t.base = uns ? TY_UCHAR : TY_CHAR; seen_base = 1; next_tok(); continue;
            case TK_INT:    t.base = uns ? TY_UINT : TY_INT; seen_base = 1; next_tok(); continue;
            case TK_LONG:   t.base = uns ? TY_ULONG : TY_LONG; seen_base = 1; next_tok(); continue;
            case TK_UINT8:  t.base = TY_UCHAR; seen_base = 1; next_tok(); continue;
            case TK_INT32:  t.base = TY_INT; seen_base = 1; next_tok(); continue;
            case TK_UINT32: t.base = TY_UINT; seen_base = 1; next_tok(); continue;
            case TK_INT64:  t.base = TY_LONG; seen_base = 1; next_tok(); continue;
            case TK_UINT64:
            case TK_SIZE_T: t.base = TY_ULONG; seen_base = 1; next_tok(); continue;
            case TK_AUTO:   t.base = TY_INT; seen_base = 1; next_tok(); continue;
            case TK_STRUCT:
            case TK_CLASS: {
                next_tok();
                if (g_cc.tok != TK_IDENT) { cc_error("expected struct/class name"); return t; }
                int sid = find_struct(g_cc.tok_str);
                if (sid < 0) { cc_error("unknown struct/class type"); return t; }
                t.base = TY_STRUCT;
                t.struct_id = (int16_t)sid;
                seen_base = 1;
                next_tok();
                continue;
            }
            case TK_IDENT: {
                int sid = find_struct(g_cc.tok_str);
                if (sid >= 0) {
                    t.base = TY_STRUCT;
                    t.struct_id = (int16_t)sid;
                    seen_base = 1;
                    next_tok();
                    continue;
                }
                break;
            }
            default: break;
        }
        break;
    }
    if (!seen_base && uns) t.base = TY_UINT;
    while (g_cc.tok == '*') {
        t.ptr_depth++;
        next_tok();
        while (g_cc.tok == TK_CONST) next_tok();
    }
    if (g_cc.cpp_mode && g_cc.tok == '&') {
        t.is_ref = 1;
        next_tok();
    }
    return t;
}

/* ---------------- Парсер выражений ---------------- */

typedef struct {
    ctype_t type;
    int     is_lval;
    int     is_const;
    int64_t const_val;
    int     is_ostream;
    int     is_endl;
} expr_res_t;

static expr_res_t parse_expr(void);
static expr_res_t parse_assign(void);
static expr_res_t load_if_lval(expr_res_t r);

static int any_overload_param_is_ref(const char *name, int param_idx) {
    if (!g_cc.cpp_mode || param_idx >= POSCC_MAX_PARAMS) return 0;
    for (int i = g_cc.sym_count - 1; i >= 0; i--) {
        sym_t *s = &g_cc.syms[i];
        if (s->kind != SYM_FUNC) continue;
        if (c_strcmp(s->name, name) == 0 && s->param_types[param_idx].is_ref) return 1;
    }
    return 0;
}

static int parse_call_args(const char *fn_name, int method_sid, const char *method_name,
                           ctype_t *arg_types, int max_args) {
    int argc = 0;
    if (g_cc.tok != ')') {
        for (;;) {
            int want_ref = 0;
            if (g_cc.cpp_mode && argc < POSCC_MAX_PARAMS) {
                if (method_sid >= 0) {
                    struct_def_t *st = &g_cc.structs[method_sid];
                    for (int m = 0; m < st->method_count; m++) {
                        if (c_strcmp(st->methods[m].name, method_name) == 0) {
                            int si = st->methods[m].sym_idx;
                            if (argc + 1 < POSCC_MAX_PARAMS && g_cc.syms[si].param_types[argc + 1].is_ref) {
                                want_ref = 1;
                                break;
                            }
                        }
                    }
                } else if (fn_name) {
                    want_ref = any_overload_param_is_ref(fn_name, argc);
                }
            }
            expr_res_t arg = parse_assign();
            if (arg.is_lval && !want_ref) emit_load(arg.type);
            if (argc < max_args) arg_types[argc] = arg.type;
            argc++;
            if (g_cc.tok == ',') { next_tok(); continue; }
            break;
        }
    }
    expect(')', "expected ')' after arguments");
    return argc;
}

static expr_res_t parse_primary(void) {
    expr_res_t res = { make_ctype(TY_INT, 0), 0, 0, 0, 0, 0 };
    if (g_cc.had_error) return res;

    if (g_cc.tok == TK_NUM) {
        res.is_const = 1;
        res.const_val = g_cc.tok_num;
        emit_u8(OP_IMM);
        emit_i64(g_cc.tok_num);
        next_tok();
        return res;
    }

    if (g_cc.tok == TK_TRUE || g_cc.tok == TK_FALSE) {
        int64_t v = (g_cc.tok == TK_TRUE) ? 1 : 0;
        res.type = make_ctype(TY_BOOL, 0);
        res.is_const = 1;
        res.const_val = v;
        emit_u8(OP_IMM);
        emit_i64(v);
        next_tok();
        return res;
    }

    if (g_cc.tok == TK_NULLPTR) {
        res.type = make_ctype(TY_VOID, 1);
        res.is_const = 1;
        res.const_val = 0;
        emit_u8(OP_IMM);
        emit_i64(0);
        next_tok();
        return res;
    }

    if (g_cc.tok == TK_THIS) {
        if (g_cc.cur_class_id < 0) {
            cc_error("'this' used outside class method");
            return res;
        }
        emit_u8(OP_ADDR_LOC);
        emit_i32(g_cc.cur_this_off);
        emit_u8(OP_LOADPTR);
        res.type = make_ctype(TY_STRUCT, 1);
        res.type.struct_id = (int16_t)g_cc.cur_class_id;
        res.is_lval = 0;
        next_tok();
        return res;
    }

    if (g_cc.tok == TK_STATIC_CAST || g_cc.tok == TK_REINTERPRET_CAST || g_cc.tok == TK_CONST_CAST) {
        next_tok();
        expect('<', "expected '<' after cast");
        ctype_t ct = parse_type();
        expect('>', "expected '>' after type");
        expect('(', "expected '('");
        expr_res_t inner = parse_expr();
        expect(')', "expected ')'");
        if (inner.is_lval) emit_load(inner.type);
        res.type = ct;
        return res;
    }

    if (g_cc.tok == TK_STR) {
        uint32_t off = add_string_literal(g_cc.tok_str, g_cc.tok_str_len);
        emit_u8(OP_ADDR_GLOB);
        emit_i32((int32_t)off);
        res.type = make_ctype(TY_CHAR, 1);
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

    if (g_cc.cpp_mode && (g_cc.tok == TK_BOOL || g_cc.tok == TK_CHAR ||
                          g_cc.tok == TK_INT || g_cc.tok == TK_LONG ||
                          g_cc.tok == TK_UNSIGNED)) {
        ctype_t ct = parse_type();
        expect('(', "expected '(' in functional cast");
        expr_res_t inner = parse_expr();
        expect(')', "expected ')'");
        if (inner.is_lval) emit_load(inner.type);
        res.type = ct;
        return res;
    }

    if (g_cc.tok == TK_IDENT) {
        char name[POSCC_MAX_IDENT];
        c_strcpy(name, g_cc.tok_str, sizeof(name));
        next_tok();

        int was_qualified = 0;
        while (g_cc.cpp_mode && g_cc.tok == TK_SCOPE) {
            was_qualified = 1;
            next_tok();
            if (g_cc.tok != TK_IDENT) { cc_error("expected identifier after '::'"); return res; }
            char tmp[POSCC_MAX_IDENT];
            qualify_name(name, g_cc.tok_str, tmp, sizeof(tmp));
            c_strcpy(name, tmp, sizeof(name));
            next_tok();
        }

        /* Внутри метода класса проверяем поля и методы текущего класса */
        if (g_cc.cpp_mode && !was_qualified && g_cc.cur_class_id >= 0) {
            int loc_idx = find_sym_exact(name);
            if (loc_idx < g_cc.local_start) {
                int fidx = find_field(g_cc.cur_class_id, name);
                if (fidx >= 0) {
                    struct_field_t *f = &g_cc.structs[g_cc.cur_class_id].fields[fidx];
                    emit_u8(OP_ADDR_LOC);
                    emit_i32(g_cc.cur_this_off);
                    emit_u8(OP_LOADPTR);
                    if (f->offset != 0) {
                        emit_u8(OP_IMM);
                        emit_i64(f->offset);
                        emit_u8(OP_ADD);
                    }
                    res.type = f->type;
                    if (f->type.is_ref) {
                        emit_u8(OP_LOADPTR);
                        res.type.is_ref = 0;
                        res.is_lval = 1;
                    } else {
                        res.is_lval = !f->type.is_array;
                    }
                    return res;
                }
                if (g_cc.tok == '(') {
                    int m_any = find_method(g_cc.cur_class_id, name, 0, 0);
                    if (m_any >= 0) {
                        emit_u8(OP_ADDR_LOC);
                        emit_i32(g_cc.cur_this_off);
                        emit_u8(OP_LOADPTR);
                        next_tok();
                        ctype_t arg_types[POSCC_MAX_PARAMS];
                        int argc = parse_call_args(0, g_cc.cur_class_id, name, arg_types, POSCC_MAX_PARAMS);
                        int midx = find_method(g_cc.cur_class_id, name, argc, arg_types);
                        if (midx < 0) { cc_error("no matching method overload"); return res; }
                        int sidx = g_cc.structs[g_cc.cur_class_id].methods[midx].sym_idx;
                        sym_t *ms = &g_cc.syms[sidx];
                        emit_u8(OP_CALL);
                        uint32_t fix_pos = g_cc.code_len;
                        emit_i32(ms->defined ? ms->offset : 0);
                        emit_u8((uint8_t)(argc + 1));
                        if (!ms->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                            g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                            g_cc.call_fixes[g_cc.call_fix_count].sym_idx = sidx;
                            g_cc.call_fix_count++;
                        }
                        res.type = ms->type;
                        res.is_lval = ms->type.is_ref;
                        res.type.is_ref = 0;
                        return res;
                    }
                }
            }
        }

        /* Вызов функции или сисколла */
        if (g_cc.tok == '(') {
            next_tok();
            ctype_t arg_types[POSCC_MAX_PARAMS];
            int argc = parse_call_args(name, -1, 0, arg_types, POSCC_MAX_PARAMS);
            int idx = find_func_overload(name, argc, arg_types);
            if (idx < 0) {
                cc_error("undeclared function");
                return res;
            }
            sym_t *s = &g_cc.syms[idx];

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
            res.is_lval = s->type.is_ref;
            res.type.is_ref = 0;
            return res;
        }

        int idx = find_sym(name);
        if (idx < 0) {
            cc_error("undeclared identifier");
            return res;
        }
        sym_t *s = &g_cc.syms[idx];

        if (s->kind == SYM_OSTREAM) {
            emit_u8(OP_IMM);
            emit_i64(0);
            res.is_ostream = 1;
            return res;
        }

        if (s->kind == SYM_ENDL) {
            emit_u8(OP_IMM);
            emit_i64(0);
            res.is_endl = 1;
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
            if (s->type.is_ref) {
                emit_u8(OP_LOADPTR);
                res.type = s->type;
                res.type.is_ref = 0;
                res.is_lval = 1;
            } else {
                res.type = s->type;
                res.is_lval = !s->type.is_array;
            }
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
        } else if (g_cc.tok == '.' || g_cc.tok == TK_ARROW) {
            int is_arrow = (g_cc.tok == TK_ARROW);
            next_tok();
            if (is_arrow) {
                if (res.is_lval) emit_load(res.type);
                if (res.type.base != TY_STRUCT || res.type.ptr_depth != 1 || res.type.struct_id < 0) {
                    cc_error("base operand of '->' is not a pointer to struct/class");
                    return res;
                }
            } else {
                if (res.type.base != TY_STRUCT || res.type.ptr_depth != 0 || res.type.is_array || res.type.struct_id < 0) {
                    cc_error("member access on non-struct/class type");
                    return res;
                }
            }
            if (g_cc.tok != TK_IDENT) { cc_error("expected member name"); return res; }
            char mname[POSCC_MAX_IDENT];
            c_strcpy(mname, g_cc.tok_str, sizeof(mname));
            next_tok();
            int sid = res.type.struct_id;

            if (g_cc.tok == '(') {
                next_tok();
                ctype_t arg_types[POSCC_MAX_PARAMS];
                int argc = parse_call_args(0, sid, mname, arg_types, POSCC_MAX_PARAMS);
                int midx = find_method(sid, mname, argc, arg_types);
                if (midx < 0) { cc_error("unknown method"); return res; }
                int sidx = g_cc.structs[sid].methods[midx].sym_idx;
                sym_t *ms = &g_cc.syms[sidx];
                emit_u8(OP_CALL);
                uint32_t fix_pos = g_cc.code_len;
                emit_i32(ms->defined ? ms->offset : 0);
                emit_u8((uint8_t)(argc + 1));
                if (!ms->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                    g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                    g_cc.call_fixes[g_cc.call_fix_count].sym_idx = sidx;
                    g_cc.call_fix_count++;
                }
                res.type = ms->type;
                res.is_lval = ms->type.is_ref;
                res.type.is_ref = 0;
                res.is_const = 0;
            } else {
                int fidx = find_field(sid, mname);
                if (fidx < 0) { cc_error("unknown struct/class field"); return res; }
                struct_field_t *f = &g_cc.structs[sid].fields[fidx];
                if (f->offset != 0) {
                    emit_u8(OP_IMM);
                    emit_i64(f->offset);
                    emit_u8(OP_ADD);
                }
                res.type = f->type;
                if (f->type.is_ref) {
                    emit_u8(OP_LOADPTR);
                    res.type.is_ref = 0;
                    res.is_lval = 1;
                } else {
                    res.is_lval = !f->type.is_array;
                }
                res.is_const = 0;
            }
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
    if (g_cc.tok == TK_NEW) {
        next_tok();
        ctype_t t = parse_type();
        if (g_cc.tok == '[') {
            next_tok();
            load_if_lval(parse_expr());
            expect(']', "expected ']' in new[]");
            size_t esz = ctype_size(t);
            if (esz == 0) esz = 1;
            if (esz > 1) {
                emit_u8(OP_IMM);
                emit_i64((int64_t)esz);
                emit_u8(OP_MUL);
            }
            emit_u8(OP_SYSCALL);
            emit_u8(SYS_ALLOC);
            emit_u8(1);
            expr_res_t r = { t, 0, 0, 0, 0, 0 };
            r.type.ptr_depth++;
            return r;
        }
        size_t sz = ctype_size(t);
        if (sz == 0) sz = 1;
        emit_u8(OP_IMM);
        emit_i64((int64_t)sz);
        emit_u8(OP_SYSCALL);
        emit_u8(SYS_ALLOC);
        emit_u8(1);
        if (t.base == TY_STRUCT && t.ptr_depth == 0 && t.struct_id >= 0) {
            struct_def_t *st = &g_cc.structs[t.struct_id];
            if (g_cc.tok == '(') {
                emit_u8(OP_DUP);
                next_tok();
                ctype_t arg_types[POSCC_MAX_PARAMS];
                int argc = parse_call_args(0, t.struct_id, st->name, arg_types, POSCC_MAX_PARAMS);
                int midx = find_method(t.struct_id, st->name, argc, arg_types);
                if (midx < 0) { cc_error("no matching constructor"); }
                else {
                    int sidx = st->methods[midx].sym_idx;
                    sym_t *ms = &g_cc.syms[sidx];
                    emit_u8(OP_CALL);
                    uint32_t fix_pos = g_cc.code_len;
                    emit_i32(ms->defined ? ms->offset : 0);
                    emit_u8((uint8_t)(argc + 1));
                    if (!ms->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                        g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                        g_cc.call_fixes[g_cc.call_fix_count].sym_idx = sidx;
                        g_cc.call_fix_count++;
                    }
                    emit_u8(OP_POP);
                }
            } else {
                int midx = find_method(t.struct_id, st->name, 0, 0);
                if (midx >= 0 && st->methods[midx].param_count == 0) {
                    int sidx = st->methods[midx].sym_idx;
                    sym_t *ms = &g_cc.syms[sidx];
                    emit_u8(OP_DUP);
                    emit_u8(OP_CALL);
                    uint32_t fix_pos = g_cc.code_len;
                    emit_i32(ms->defined ? ms->offset : 0);
                    emit_u8(1);
                    if (!ms->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                        g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                        g_cc.call_fixes[g_cc.call_fix_count].sym_idx = sidx;
                        g_cc.call_fix_count++;
                    }
                    emit_u8(OP_POP);
                }
            }
        } else if (g_cc.tok == '(') {
            next_tok();
            emit_u8(OP_DUP);
            load_if_lval(parse_expr());
            expect(')', "expected ')' in new");
            emit_store(t);
            emit_u8(OP_POP);
        }
        expr_res_t r = { t, 0, 0, 0, 0, 0 };
        r.type.ptr_depth++;
        return r;
    }
    if (g_cc.tok == TK_DELETE) {
        next_tok();
        int is_arr = 0;
        if (g_cc.tok == '[') { next_tok(); expect(']', "expected ']' in delete[]"); is_arr = 1; }
        expr_res_t p = load_if_lval(parse_unary());
        if (!is_arr && p.type.base == TY_STRUCT && p.type.ptr_depth == 1 && p.type.struct_id >= 0) {
            struct_def_t *st = &g_cc.structs[p.type.struct_id];
            if (st->has_dtor) {
                sym_t *ds = &g_cc.syms[st->dtor_sym_idx];
                emit_u8(OP_DUP);
                emit_u8(OP_CALL);
                uint32_t fix_pos = g_cc.code_len;
                emit_i32(ds->defined ? ds->offset : 0);
                emit_u8(1);
                if (!ds->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                    g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                    g_cc.call_fixes[g_cc.call_fix_count].sym_idx = st->dtor_sym_idx;
                    g_cc.call_fix_count++;
                }
                emit_u8(OP_POP);
            }
        }
        emit_u8(OP_SYSCALL);
        emit_u8(SYS_FREE);
        emit_u8(1);
        expr_res_t r = { make_ctype(TY_VOID, 0), 0, 0, 0, 0, 0 };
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
        expr_res_t r = { make_ctype(TY_ULONG, 0), 0, 1, (int64_t)sz, 0, 0 };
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
        if (l.is_ostream && op == TK_SHL) {
            next_tok();
            expr_res_t r = parse_add();
            if (r.is_endl) {
                emit_u8(OP_POP);
                emit_u8(OP_IMM);
                emit_i64('\n');
                emit_u8(OP_SYSCALL);
                emit_u8(SYS_PUTC);
                emit_u8(1);
                emit_u8(OP_POP);
            } else {
                r = load_if_lval(r);
                uint8_t sid = SYS_PRINT_INT;
                if (r.type.base == TY_CHAR && r.type.ptr_depth == 1) sid = SYS_PRINT;
                else if (r.type.base == TY_BOOL && r.type.ptr_depth == 0) sid = SYS_PRINT_BOOL;
                else if ((r.type.base == TY_CHAR || r.type.base == TY_UCHAR) && r.type.ptr_depth == 0) sid = SYS_PUTC;
                emit_u8(OP_SYSCALL);
                emit_u8(sid);
                emit_u8(1);
                emit_u8(OP_POP);
            }
            l.is_ostream = 1;
            continue;
        }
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

static void emit_dtor_call(int32_t obj_off, int dtor_sym_idx) {
    sym_t *ds = &g_cc.syms[dtor_sym_idx];
    emit_u8(OP_ADDR_LOC);
    emit_i32(obj_off);
    emit_u8(OP_CALL);
    uint32_t fix_pos = g_cc.code_len;
    emit_i32(ds->defined ? ds->offset : 0);
    emit_u8(1);
    if (!ds->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
        g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
        g_cc.call_fixes[g_cc.call_fix_count].sym_idx = dtor_sym_idx;
        g_cc.call_fix_count++;
    }
    emit_u8(OP_POP);
}

static void emit_dtors_down_to(int min_depth, int pop_vars) {
    for (int i = g_cc.dtor_var_count - 1; i >= 0; i--) {
        if (g_cc.dtor_vars[i].scope_depth >= min_depth) {
            emit_dtor_call(g_cc.dtor_vars[i].offset, g_cc.dtor_vars[i].dtor_sym_idx);
        }
    }
    if (pop_vars) {
        while (g_cc.dtor_var_count > 0 &&
               g_cc.dtor_vars[g_cc.dtor_var_count - 1].scope_depth >= min_depth) {
            g_cc.dtor_var_count--;
        }
    }
}

static void parse_local_decl(void) {
    int is_auto = (g_cc.cpp_mode && g_cc.tok == TK_AUTO);
    ctype_t base_t = parse_type();
    for (;;) {
        ctype_t t = base_t;
        while (g_cc.tok == '*') { t.ptr_depth++; next_tok(); }
        if (g_cc.cpp_mode && g_cc.tok == '&') { t.is_ref = 1; next_tok(); }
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

        int32_t off = alloc_local_slot(ctype_slot_size(t));
        int sym_idx = add_sym(name, SYM_LOCAL, t, off);

        if (t.base == TY_STRUCT && t.ptr_depth == 0 && !t.is_array && !t.is_ref && t.struct_id >= 0) {
            struct_def_t *st = &g_cc.structs[t.struct_id];
            if (g_cc.tok == '(') {
                emit_u8(OP_ADDR_LOC);
                emit_i32(off);
                next_tok();
                ctype_t arg_types[POSCC_MAX_PARAMS];
                int argc = parse_call_args(0, t.struct_id, st->name, arg_types, POSCC_MAX_PARAMS);
                int midx = find_method(t.struct_id, st->name, argc, arg_types);
                if (midx < 0) { cc_error("no matching constructor"); return; }
                int csidx = st->methods[midx].sym_idx;
                sym_t *ms = &g_cc.syms[csidx];
                emit_u8(OP_CALL);
                uint32_t fix_pos = g_cc.code_len;
                emit_i32(ms->defined ? ms->offset : 0);
                emit_u8((uint8_t)(argc + 1));
                if (!ms->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                    g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                    g_cc.call_fixes[g_cc.call_fix_count].sym_idx = csidx;
                    g_cc.call_fix_count++;
                }
                emit_u8(OP_POP);
            } else if (g_cc.tok == '=') {
                next_tok();
                emit_u8(OP_ADDR_LOC);
                emit_i32(off);
                expr_res_t rhs = parse_assign();
                if (!ctype_eq(rhs.type, t)) { cc_error("incompatible struct initializer"); return; }
                emit_u8(OP_IMM);
                emit_i64((int64_t)ctype_size(t));
                emit_u8(OP_SYSCALL);
                emit_u8(SYS_MEMCPY);
                emit_u8(3);
                emit_u8(OP_POP);
            } else {
                int midx = find_method(t.struct_id, st->name, 0, 0);
                if (midx >= 0 && st->methods[midx].param_count == 0) {
                    int csidx = st->methods[midx].sym_idx;
                    sym_t *ms = &g_cc.syms[csidx];
                    emit_u8(OP_ADDR_LOC);
                    emit_i32(off);
                    emit_u8(OP_CALL);
                    uint32_t fix_pos = g_cc.code_len;
                    emit_i32(ms->defined ? ms->offset : 0);
                    emit_u8(1);
                    if (!ms->defined && g_cc.call_fix_count < POSCC_MAX_CALL_FIX) {
                        g_cc.call_fixes[g_cc.call_fix_count].patch_pos = fix_pos;
                        g_cc.call_fixes[g_cc.call_fix_count].sym_idx = csidx;
                        g_cc.call_fix_count++;
                    }
                    emit_u8(OP_POP);
                }
            }
            if (st->has_dtor && g_cc.dtor_var_count < POSCC_MAX_DTOR_VARS) {
                g_cc.dtor_vars[g_cc.dtor_var_count].offset = off;
                g_cc.dtor_vars[g_cc.dtor_var_count].dtor_sym_idx = st->dtor_sym_idx;
                g_cc.dtor_vars[g_cc.dtor_var_count].scope_depth = g_cc.scope_depth;
                g_cc.dtor_var_count++;
            }
        } else if (g_cc.tok == '=') {
            next_tok();
            if (t.is_array) {
                cc_error("array initializer not supported (assign elements or use app_fs_read/memset)");
                return;
            }
            emit_u8(OP_ADDR_LOC);
            emit_i32(off);
            if (t.is_ref) {
                expr_res_t rhs = parse_assign();
                if (!rhs.is_lval) { cc_error("reference must be initialized with an lvalue"); return; }
                emit_u8(OP_STOREPTR);
                emit_u8(OP_POP);
            } else {
                expr_res_t rhs = load_if_lval(parse_assign());
                if (is_auto && sym_idx >= 0) {
                    t = rhs.type;
                    t.is_array = 0;
                    t.is_ref = base_t.is_ref;
                    g_cc.syms[sym_idx].type = t;
                }
                emit_store(t);
                emit_u8(OP_POP);
            }
        } else if (t.is_ref) {
            cc_error("reference variable must be initialized");
            return;
        }

        if (g_cc.tok == ',') { next_tok(); continue; }
        break;
    }
    expect(';', "expected ';' after declaration");
}

static void parse_block(void) {
    expect('{', "expected '{'");
    g_cc.scope_depth++;
    int saved_syms = g_cc.sym_count;
    while (g_cc.tok != '}' && g_cc.tok != TK_EOF && !g_cc.had_error) {
        if (g_cc.cpp_mode && g_cc.tok == TK_USING) {
            next_tok();
            expect(TK_NAMESPACE, "expected 'namespace' after 'using'");
            if (g_cc.tok != TK_IDENT) { cc_error("expected namespace name"); return; }
            if (g_cc.using_ns_count < POSCC_MAX_USING_NS) {
                c_strcpy(g_cc.using_ns[g_cc.using_ns_count++], g_cc.tok_str, POSCC_MAX_IDENT);
            }
            next_tok();
            expect(';', "expected ';'");
        } else if (is_type_start(g_cc.tok)) {
            parse_local_decl();
        } else {
            parse_stmt();
        }
    }
    emit_dtors_down_to(g_cc.scope_depth, 1);
    g_cc.sym_count = saved_syms;
    g_cc.scope_depth--;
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
        emit_dtors_down_to(1, 0);
        emit_u8(OP_RET);
        expect(';', "expected ';'");
        return;
    }

    load_if_lval(parse_expr());
    emit_u8(OP_POP);
    expect(';', "expected ';'");
}

/* ---------------- Верхний уровень: глобалы и функции ---------------- */

static void skip_balanced_braces(void) {
    if (g_cc.tok != '{') return;
    int depth = 1;
    next_tok();
    while (depth > 0 && g_cc.tok != TK_EOF && !g_cc.had_error) {
        if (g_cc.tok == '{') depth++;
        else if (g_cc.tok == '}') depth--;
        next_tok();
    }
}

static void skip_balanced_parens(void) {
    if (g_cc.tok != '(') return;
    int depth = 1;
    next_tok();
    while (depth > 0 && g_cc.tok != TK_EOF && !g_cc.had_error) {
        if (g_cc.tok == '(') depth++;
        else if (g_cc.tok == ')') depth--;
        next_tok();
    }
}

static void compile_func_body(int fn_idx, int class_id, int is_ctor, int is_dtor, ctype_t ret_type) {
    int saved_syms = g_cc.sym_count;
    int saved_class = g_cc.cur_class_id;
    int32_t saved_this = g_cc.cur_this_off;
    g_cc.local_bytes = 0;
    g_cc.cur_class_id = class_id;

    int param_count = 0;
    int total_slots = 0;
    if (class_id >= 0) {
        ctype_t this_t = make_ctype(TY_STRUCT, 1);
        this_t.struct_id = (int16_t)class_id;
        int32_t this_off = alloc_local_slot(sizeof(uintptr_t));
        g_cc.cur_this_off = this_off;
        add_sym("this", SYM_LOCAL, this_t, this_off);
        g_cc.syms[fn_idx].param_types[0] = this_t;
        total_slots = 1;
    }

    expect('(', "expected '('");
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
                int32_t off = alloc_local_slot(ctype_slot_size(pt));
                if (pname[0]) add_sym(pname, SYM_LOCAL, pt, off);
                if (total_slots < POSCC_MAX_PARAMS) {
                    g_cc.syms[fn_idx].param_types[total_slots] = pt;
                }
                param_count++;
                total_slots++;
                if (g_cc.tok == ',') { next_tok(); continue; }
                break;
            }
        }
    }
    expect(')', "expected ')' after parameters");

    if (g_cc.cpp_mode && g_cc.tok == TK_CONST) next_tok();
    if (g_cc.cpp_mode && g_cc.tok == TK_OVERRIDE) next_tok();

    g_cc.syms[fn_idx].offset = (int32_t)g_cc.code_len;
    g_cc.syms[fn_idx].defined = 1;
    g_cc.syms[fn_idx].param_count = (class_id >= 0) ? (param_count + 1) : param_count;
    g_cc.cur_ret_type = ret_type;

    emit_u8(OP_ENTER);
    uint32_t frame_patch = g_cc.code_len;
    emit_i32(0);

    /* Список инициализации конструктора: : field1(val1), field2(val2) */
    if (is_ctor && g_cc.tok == ':') {
        next_tok();
        for (;;) {
            if (g_cc.tok != TK_IDENT) { cc_error("expected member in initializer list"); break; }
            char fname[POSCC_MAX_IDENT];
            c_strcpy(fname, g_cc.tok_str, sizeof(fname));
            next_tok();
            expect('(', "expected '(' in initializer");
            int fidx = find_field(class_id, fname);
            if (fidx < 0) { cc_error("unknown field in initializer list"); break; }
            struct_field_t *f = &g_cc.structs[class_id].fields[fidx];
            emit_u8(OP_ADDR_LOC);
            emit_i32(g_cc.cur_this_off);
            emit_u8(OP_LOADPTR);
            if (f->offset != 0) {
                emit_u8(OP_IMM);
                emit_i64(f->offset);
                emit_u8(OP_ADD);
            }
            load_if_lval(parse_expr());
            emit_store(f->type);
            emit_u8(OP_POP);
            expect(')', "expected ')' in initializer");
            if (g_cc.tok == ',') { next_tok(); continue; }
            break;
        }
    }

    (void)is_dtor;
    parse_block();
    patch_i32(frame_patch, g_cc.local_bytes);

    /* Гарантированный возврат в конце функции */
    emit_u8(OP_IMM);
    emit_i64(0);
    emit_u8(OP_RET);

    g_cc.sym_count = saved_syms;
    g_cc.cur_class_id = saved_class;
    g_cc.cur_this_off = saved_this;
}

static void parse_top_level(void);

static void parse_struct_or_class(int is_class) {
    next_tok();
    if (g_cc.tok != TK_IDENT) { cc_error("expected struct/class name"); return; }
    char raw_name[POSCC_MAX_IDENT];
    c_strcpy(raw_name, g_cc.tok_str, sizeof(raw_name));
    char full_name[POSCC_MAX_IDENT];
    qualify_name(g_cc.cur_ns, raw_name, full_name, sizeof(full_name));
    next_tok();

    if (g_cc.struct_count >= POSCC_MAX_STRUCTS) {
        cc_error("too many structs/classes");
        return;
    }
    int sid = g_cc.struct_count++;
    struct_def_t *st = &g_cc.structs[sid];
    c_memset(st, 0, sizeof(*st));
    c_strcpy(st->name, full_name, POSCC_MAX_IDENT);
    st->is_class = is_class;
    st->base_id = -1;

    /* Наследование: class Derived : public Base */
    if (g_cc.cpp_mode && g_cc.tok == ':') {
        next_tok();
        if (g_cc.tok == TK_PUBLIC || g_cc.tok == TK_PRIVATE || g_cc.tok == TK_PROTECTED) next_tok();
        if (g_cc.tok != TK_IDENT) { cc_error("expected base class name"); return; }
        int bid = find_struct(g_cc.tok_str);
        if (bid < 0) { cc_error("unknown base class"); return; }
        st->base_id = bid;
        struct_def_t *base = &g_cc.structs[bid];
        st->size = base->size;
        for (int i = 0; i < base->field_count && st->field_count < POSCC_MAX_FIELDS; i++) {
            st->fields[st->field_count++] = base->fields[i];
        }
        for (int i = 0; i < base->method_count && st->method_count < POSCC_MAX_METHODS; i++) {
            if (!base->methods[i].is_ctor && !base->methods[i].is_dtor) {
                st->methods[st->method_count++] = base->methods[i];
            }
        }
        next_tok();
    }

    expect('{', "expected '{' in struct/class definition");
    int is_priv = is_class ? 1 : 0;
    int inline_start = g_cc.inline_count;

    while (g_cc.tok != '}' && g_cc.tok != TK_EOF && !g_cc.had_error) {
        if (g_cc.cpp_mode && (g_cc.tok == TK_PUBLIC || g_cc.tok == TK_PRIVATE || g_cc.tok == TK_PROTECTED)) {
            is_priv = (g_cc.tok != TK_PUBLIC);
            next_tok();
            expect(':', "expected ':' after access specifier");
            continue;
        }

        /* Деструктор ~ClassName() */
        if (g_cc.cpp_mode && g_cc.tok == '~') {
            next_tok();
            if (g_cc.tok != TK_IDENT || c_strcmp(g_cc.tok_str, raw_name) != 0) {
                cc_error("expected class name after '~'");
                return;
            }
            next_tok();
            size_t sig_pos = g_cc.pos;
            int sig_line = g_cc.line;
            /* Откатимся на '(' в src чтобы compile_func_body увидел '(' */
            while (sig_pos > 0 && g_cc.src[sig_pos - 1] != '(') sig_pos--;
            if (sig_pos > 0) sig_pos--;
            skip_balanced_parens();

            char mname[POSCC_MAX_IDENT];
            mname[0] = '~';
            c_strcpy(mname + 1, raw_name, POSCC_MAX_IDENT - 1);
            char mangled[POSCC_MAX_IDENT];
            qualify_name(full_name, mname, mangled, POSCC_MAX_IDENT);
            int sidx = add_sym(mangled, SYM_FUNC, make_ctype(TY_VOID, 0), 0);
            if (sidx < 0) return;
            g_cc.syms[sidx].param_count = 1;
            if (st->method_count < POSCC_MAX_METHODS) {
                struct_method_t *m = &st->methods[st->method_count++];
                c_strcpy(m->name, mname, POSCC_MAX_IDENT);
                c_strcpy(m->mangled, mangled, POSCC_MAX_IDENT);
                m->sym_idx = sidx;
                m->ret_type = make_ctype(TY_VOID, 0);
                m->is_private = (uint8_t)is_priv;
                m->is_dtor = 1;
                m->param_count = 0;
            }
            st->has_dtor = 1;
            st->dtor_sym_idx = sidx;

            if (g_cc.tok == '{') {
                if (g_cc.inline_count < POSCC_MAX_INLINES) {
                    inline_method_t *inl = &g_cc.inlines[g_cc.inline_count++];
                    inl->struct_id = sid;
                    inl->sym_idx = sidx;
                    inl->is_ctor = 0;
                    inl->is_dtor = 1;
                    inl->body_pos = sig_pos;
                    inl->body_line = sig_line;
                }
                skip_balanced_braces();
            } else {
                expect(';', "expected ';'");
            }
            continue;
        }

        /* Конструктор ClassName(...) */
        if (g_cc.cpp_mode && g_cc.tok == TK_IDENT && c_strcmp(g_cc.tok_str, raw_name) == 0) {
            next_tok();
            if (g_cc.tok == '(') {
                size_t sig_pos = g_cc.pos;
                int sig_line = g_cc.line;
                while (sig_pos > 0 && g_cc.src[sig_pos - 1] != '(') sig_pos--;
                if (sig_pos > 0) sig_pos--;

                /* Подсчитаем число параметров без генерации кода */
                int pcount = 0;
                ctype_t ptypes[POSCC_MAX_PARAMS];
                next_tok(); /* skip '(' */
                if (g_cc.tok != ')') {
                    for (;;) {
                        ctype_t pt = parse_type();
                        if (pcount < POSCC_MAX_PARAMS - 1) ptypes[pcount] = pt;
                        pcount++;
                        if (g_cc.tok == TK_IDENT) next_tok();
                        if (g_cc.tok == ',') { next_tok(); continue; }
                        break;
                    }
                }
                expect(')', "expected ')'");

                char mangled[POSCC_MAX_IDENT];
                qualify_name(full_name, raw_name, mangled, POSCC_MAX_IDENT);
                int sidx = add_sym(mangled, SYM_FUNC, make_ctype(TY_VOID, 0), 0);
                if (sidx < 0) return;
                g_cc.syms[sidx].param_count = pcount + 1;
                for (int i = 0; i < pcount && i + 1 < POSCC_MAX_PARAMS; i++) {
                    g_cc.syms[sidx].param_types[i + 1] = ptypes[i];
                }
                if (st->method_count < POSCC_MAX_METHODS) {
                    struct_method_t *m = &st->methods[st->method_count++];
                    c_strcpy(m->name, raw_name, POSCC_MAX_IDENT);
                    c_strcpy(m->mangled, mangled, POSCC_MAX_IDENT);
                    m->sym_idx = sidx;
                    m->ret_type = make_ctype(TY_VOID, 0);
                    m->is_private = (uint8_t)is_priv;
                    m->is_ctor = 1;
                    m->param_count = pcount;
                }
                if (g_cc.tok == ':' || g_cc.tok == '{') {
                    if (g_cc.tok == ':') {
                        while (g_cc.tok != '{' && g_cc.tok != TK_EOF) next_tok();
                    }
                    if (g_cc.inline_count < POSCC_MAX_INLINES) {
                        inline_method_t *inl = &g_cc.inlines[g_cc.inline_count++];
                        inl->struct_id = sid;
                        inl->sym_idx = sidx;
                        inl->is_ctor = 1;
                        inl->is_dtor = 0;
                        inl->body_pos = sig_pos;
                        inl->body_line = sig_line;
                    }
                    skip_balanced_braces();
                } else {
                    expect(';', "expected ';'");
                }
                continue;
            }
            cc_error("unexpected identifier in struct/class");
            return;
        }

        ctype_t mt = parse_type();
        if (g_cc.tok != TK_IDENT) { cc_error("expected member name"); return; }
        char mname[POSCC_MAX_IDENT];
        c_strcpy(mname, g_cc.tok_str, POSCC_MAX_IDENT);
        next_tok();

        /* Метод */
        if (g_cc.tok == '(') {
            size_t sig_pos = g_cc.pos;
            int sig_line = g_cc.line;
            while (sig_pos > 0 && g_cc.src[sig_pos - 1] != '(') sig_pos--;
            if (sig_pos > 0) sig_pos--;

            int pcount = 0;
            ctype_t ptypes[POSCC_MAX_PARAMS];
            next_tok(); /* skip '(' */
            if (g_cc.tok != ')') {
                if (g_cc.tok == TK_VOID) {
                    next_tok();
                } else {
                    for (;;) {
                        ctype_t pt = parse_type();
                        if (pcount < POSCC_MAX_PARAMS - 1) ptypes[pcount] = pt;
                        pcount++;
                        if (g_cc.tok == TK_IDENT) next_tok();
                        if (g_cc.tok == ',') { next_tok(); continue; }
                        break;
                    }
                }
            }
            expect(')', "expected ')'");
            if (g_cc.cpp_mode && g_cc.tok == TK_CONST) next_tok();
            if (g_cc.cpp_mode && g_cc.tok == TK_OVERRIDE) next_tok();

            char mangled[POSCC_MAX_IDENT];
            qualify_name(full_name, mname, mangled, POSCC_MAX_IDENT);
            int sidx = add_sym(mangled, SYM_FUNC, mt, 0);
            if (sidx < 0) return;
            g_cc.syms[sidx].param_count = pcount + 1;
            for (int i = 0; i < pcount && i + 1 < POSCC_MAX_PARAMS; i++) {
                g_cc.syms[sidx].param_types[i + 1] = ptypes[i];
            }
            if (st->method_count < POSCC_MAX_METHODS) {
                struct_method_t *m = &st->methods[st->method_count++];
                c_strcpy(m->name, mname, POSCC_MAX_IDENT);
                c_strcpy(m->mangled, mangled, POSCC_MAX_IDENT);
                m->sym_idx = sidx;
                m->ret_type = mt;
                m->is_private = (uint8_t)is_priv;
                m->param_count = pcount;
            }
            if (g_cc.tok == '{') {
                if (g_cc.inline_count < POSCC_MAX_INLINES) {
                    inline_method_t *inl = &g_cc.inlines[g_cc.inline_count++];
                    inl->struct_id = sid;
                    inl->sym_idx = sidx;
                    inl->is_ctor = 0;
                    inl->is_dtor = 0;
                    inl->body_pos = sig_pos;
                    inl->body_line = sig_line;
                }
                skip_balanced_braces();
            } else {
                expect(';', "expected ';'");
            }
            continue;
        }

        /* Поля данных */
        for (;;) {
            ctype_t ft = mt;
            if (g_cc.tok == '[') {
                next_tok();
                if (g_cc.tok != TK_NUM || g_cc.tok_num <= 0) {
                    cc_error("expected positive array size");
                    return;
                }
                ft.is_array = 1;
                ft.array_len = (uint32_t)g_cc.tok_num;
                next_tok();
                expect(']', "expected ']'");
            }
            size_t fsz = ctype_slot_size(ft);
            size_t align = (fsz >= 8) ? 8 : ((fsz >= 4) ? 4 : 1);
            st->size = (uint32_t)((st->size + align - 1u) & ~(align - 1u));
            if (st->field_count < POSCC_MAX_FIELDS) {
                struct_field_t *f = &st->fields[st->field_count++];
                c_strcpy(f->name, mname, POSCC_MAX_IDENT);
                f->type = ft;
                f->offset = (int32_t)st->size;
                f->is_private = (uint8_t)is_priv;
            }
            st->size += (uint32_t)fsz;
            if (g_cc.tok == ',') {
                next_tok();
                while (g_cc.tok == '*') { mt.ptr_depth++; next_tok(); }
                if (g_cc.tok != TK_IDENT) { cc_error("expected field name"); return; }
                c_strcpy(mname, g_cc.tok_str, POSCC_MAX_IDENT);
                next_tok();
                continue;
            }
            break;
        }
        expect(';', "expected ';' after field");
    }
    if (st->size == 0) st->size = 1;
    st->size = (st->size + 3u) & ~3u;
    expect('}', "expected '}'");
    expect(';', "expected ';' after struct/class");

    /* Компилируем тела встроенных методов после закрытия class/struct */
    if (g_cc.inline_count > inline_start) {
        size_t resume_pos = g_cc.pos;
        int resume_line = g_cc.line;
        int resume_tok = g_cc.tok;
        int64_t resume_num = g_cc.tok_num;
        char resume_str[256];
        c_strcpy(resume_str, g_cc.tok_str, sizeof(resume_str));

        for (int i = inline_start; i < g_cc.inline_count && !g_cc.had_error; i++) {
            inline_method_t *inl = &g_cc.inlines[i];
            g_cc.pos = inl->body_pos;
            g_cc.line = inl->body_line;
            next_tok();
            compile_func_body(inl->sym_idx, inl->struct_id, inl->is_ctor, inl->is_dtor,
                              g_cc.syms[inl->sym_idx].type);
        }
        g_cc.inline_count = inline_start;
        g_cc.pos = resume_pos;
        g_cc.line = resume_line;
        g_cc.tok = resume_tok;
        g_cc.tok_num = resume_num;
        c_strcpy(g_cc.tok_str, resume_str, sizeof(g_cc.tok_str));
    }
}

static void parse_top_level(void) {
    if (g_cc.cpp_mode && g_cc.tok == TK_USING) {
        next_tok();
        expect(TK_NAMESPACE, "expected 'namespace' after 'using'");
        if (g_cc.tok != TK_IDENT) { cc_error("expected namespace name"); return; }
        if (g_cc.using_ns_count < POSCC_MAX_USING_NS) {
            c_strcpy(g_cc.using_ns[g_cc.using_ns_count++], g_cc.tok_str, POSCC_MAX_IDENT);
        }
        next_tok();
        expect(';', "expected ';'");
        return;
    }

    if (g_cc.cpp_mode && g_cc.tok == TK_NAMESPACE) {
        next_tok();
        if (g_cc.tok != TK_IDENT) { cc_error("expected namespace name"); return; }
        char prev_ns[POSCC_MAX_IDENT];
        c_strcpy(prev_ns, g_cc.cur_ns, sizeof(prev_ns));
        char new_ns[POSCC_MAX_IDENT];
        qualify_name(prev_ns, g_cc.tok_str, new_ns, sizeof(new_ns));
        c_strcpy(g_cc.cur_ns, new_ns, sizeof(g_cc.cur_ns));
        next_tok();
        expect('{', "expected '{' after namespace");
        while (g_cc.tok != '}' && g_cc.tok != TK_EOF && !g_cc.had_error) {
            parse_top_level();
        }
        expect('}', "expected '}'");
        c_strcpy(g_cc.cur_ns, prev_ns, sizeof(g_cc.cur_ns));
        return;
    }

    /* struct Name { ... }; или class Name { ... }; */
    if (g_cc.tok == TK_STRUCT || g_cc.tok == TK_CLASS) {
        int is_cls = (g_cc.tok == TK_CLASS);
        size_t save_pos = g_cc.pos;
        int save_line = g_cc.line;
        next_tok();
        if (g_cc.tok == TK_IDENT) {
            next_tok();
            if (g_cc.tok == '{' || (g_cc.cpp_mode && g_cc.tok == ':')) {
                g_cc.pos = save_pos;
                g_cc.line = save_line;
                g_cc.tok = is_cls ? TK_CLASS : TK_STRUCT;
                parse_struct_or_class(is_cls);
                return;
            }
        }
        g_cc.pos = save_pos;
        g_cc.line = save_line;
        g_cc.tok = is_cls ? TK_CLASS : TK_STRUCT;
    }

    /* Внеклассовый конструктор/деструктор: ClassName::ClassName(...) или ClassName::~ClassName() */
    if (g_cc.cpp_mode && g_cc.tok == TK_IDENT && find_struct(g_cc.tok_str) >= 0) {
        int sid = find_struct(g_cc.tok_str);
        size_t save_pos = g_cc.pos;
        int save_line = g_cc.line;
        char cls_name[POSCC_MAX_IDENT];
        c_strcpy(cls_name, g_cc.tok_str, sizeof(cls_name));
        next_tok();
        if (g_cc.tok == TK_SCOPE) {
            next_tok();
            int is_dtor = 0;
            char mname[POSCC_MAX_IDENT];
            if (g_cc.tok == '~') {
                is_dtor = 1;
                next_tok();
                mname[0] = '~';
                c_strcpy(mname + 1, g_cc.tok_str, POSCC_MAX_IDENT - 1);
            } else {
                c_strcpy(mname, g_cc.tok_str, POSCC_MAX_IDENT);
            }
            next_tok();
            int midx = find_method(sid, mname, 0, 0);
            if (midx < 0) { cc_error("undeclared constructor/destructor"); return; }
            int sidx = g_cc.structs[sid].methods[midx].sym_idx;
            compile_func_body(sidx, sid, !is_dtor, is_dtor, make_ctype(TY_VOID, 0));
            return;
        }
        g_cc.pos = save_pos;
        g_cc.line = save_line;
        g_cc.tok = TK_IDENT;
        c_strcpy(g_cc.tok_str, cls_name, sizeof(g_cc.tok_str));
    }

    ctype_t base_t = parse_type();
    if (g_cc.tok != TK_IDENT) { cc_error("expected identifier at top level"); return; }

    char raw_name[POSCC_MAX_IDENT];
    c_strcpy(raw_name, g_cc.tok_str, sizeof(raw_name));
    next_tok();

    /* Внеклассовый метод: RetType ClassName::Method(...) */
    if (g_cc.cpp_mode && g_cc.tok == TK_SCOPE) {
        int sid = find_struct(raw_name);
        if (sid < 0) { cc_error("unknown class in qualified definition"); return; }
        next_tok();
        if (g_cc.tok != TK_IDENT) { cc_error("expected method name"); return; }
        char mname[POSCC_MAX_IDENT];
        c_strcpy(mname, g_cc.tok_str, POSCC_MAX_IDENT);
        next_tok();
        int midx = find_method(sid, mname, 0, 0);
        if (midx < 0) { cc_error("undeclared class method"); return; }
        int sidx = g_cc.structs[sid].methods[midx].sym_idx;
        compile_func_body(sidx, sid, 0, 0, base_t);
        return;
    }

    char name[POSCC_MAX_IDENT];
    qualify_name(g_cc.cur_ns, raw_name, name, sizeof(name));

    /* Функция */
    if (g_cc.tok == '(') {
        size_t sig_pos = g_cc.pos;
        int sig_line = g_cc.line;
        while (sig_pos > 0 && g_cc.src[sig_pos - 1] != '(') sig_pos--;
        if (sig_pos > 0) sig_pos--;

        /* Сначала узнаем число и типы параметров для перегрузки */
        int pcount = 0;
        ctype_t ptypes[POSCC_MAX_PARAMS];
        next_tok(); /* skip '(' */
        if (g_cc.tok != ')') {
            if (g_cc.tok == TK_VOID) {
                next_tok();
            } else {
                for (;;) {
                    ctype_t pt = parse_type();
                    if (pcount < POSCC_MAX_PARAMS) ptypes[pcount] = pt;
                    pcount++;
                    if (g_cc.tok == TK_IDENT) next_tok();
                    if (g_cc.tok == ',') { next_tok(); continue; }
                    break;
                }
            }
        }
        expect(')', "expected ')' after parameters");

        int fn_idx = -1;
        if (g_cc.cpp_mode) {
            for (int i = g_cc.sym_count - 1; i >= 0; i--) {
                sym_t *s = &g_cc.syms[i];
                if (s->kind == SYM_FUNC && c_strcmp(s->name, name) == 0 && s->param_count == pcount) {
                    int exact = 1;
                    for (int a = 0; a < pcount && a < POSCC_MAX_PARAMS; a++) {
                        if (!ctype_eq(s->param_types[a], ptypes[a])) { exact = 0; break; }
                    }
                    if (exact) { fn_idx = i; break; }
                }
            }
        } else {
            fn_idx = find_sym_exact(name);
        }
        if (fn_idx < 0) fn_idx = add_sym(name, SYM_FUNC, base_t, 0);
        if (fn_idx < 0) return;
        g_cc.syms[fn_idx].param_count = pcount;
        for (int a = 0; a < pcount && a < POSCC_MAX_PARAMS; a++) {
            g_cc.syms[fn_idx].param_types[a] = ptypes[a];
        }

        if (g_cc.tok == ';') {
            next_tok();
            return;
        }

        /* Откатываемся на '(' и компилируем тело через compile_func_body */
        g_cc.pos = sig_pos;
        g_cc.line = sig_line;
        next_tok();
        compile_func_body(fn_idx, -1, 0, 0, base_t);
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
            if (g_cc.tok != TK_NUM && g_cc.tok != TK_TRUE && g_cc.tok != TK_FALSE) {
                cc_error("global initializer must be constant integer");
                return;
            }
            int64_t val = (g_cc.tok == TK_TRUE) ? 1 : ((g_cc.tok == TK_FALSE) ? 0 : (neg ? -g_cc.tok_num : g_cc.tok_num));
            next_tok();
            size_t vsz = ctype_size(t);
            if (vsz <= 8) c_memcpy(&g_cc.data[off], &val, vsz);
        }

        if (g_cc.tok == ',') {
            next_tok();
            while (g_cc.tok == '*') { base_t.ptr_depth++; next_tok(); }
            if (g_cc.tok != TK_IDENT) { cc_error("expected identifier"); return; }
            c_strcpy(raw_name, g_cc.tok_str, sizeof(raw_name));
            qualify_name(g_cc.cur_ns, raw_name, name, sizeof(name));
            next_tok();
            continue;
        }
        break;
    }
    expect(';', "expected ';'");
}

static int compile_source(const char *filename, const char *src, size_t src_len,
                          uint32_t *out_entry, int cpp_mode) {
    c_memset(&g_cc, 0, sizeof(g_cc));
    g_cc.filename = filename;
    g_cc.cpp_mode = cpp_mode;
    g_cc.cur_class_id = -1;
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
        case SYS_UPTIME_S:    return (int64_t)app_uptime_s();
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
        case SYS_PRINT_INT:
            print_int(a[0]);
            return 0;
        case SYS_PRINT_BOOL:
            app_print(a[0] ? "true" : "false");
            return 0;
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

static int has_cpp_ext(const char *path) {
    if (!path) return 0;
    size_t n = c_strlen(path);
    if (n >= 4 && c_strcmp(path + n - 4, ".cpp") == 0) return 1;
    if (n >= 4 && c_strcmp(path + n - 4, ".cxx") == 0) return 1;
    if (n >= 3 && c_strcmp(path + n - 3, ".cc") == 0) return 1;
    if (n >= 2 && c_strcmp(path + n - 2, ".C") == 0) return 1;
    return 0;
}

static int compile_file_mode(const char *src_path, const char *out_path, int cpp_mode) {
    if (!src_path || !out_path) return -1;
    if (!app_fs_exists(src_path) || app_fs_is_dir(src_path)) {
        app_print(cpp_mode ? "c++: file not found: " : "cc: file not found: ");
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
    if (compile_source(src_path, src_buf, (size_t)rd, &entry_off, cpp_mode) != 0) return -1;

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

int poscc_compile_file(const char *src_path, const char *out_path) {
    return compile_file_mode(src_path, out_path, has_cpp_ext(src_path));
}

int poscxx_compile_file(const char *src_path, const char *out_path) {
    return compile_file_mode(src_path, out_path, 1);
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

static int compile_and_run_mode(const char *src_path, int argc, char **argv, int cpp_mode) {
    if (!src_path || !app_fs_exists(src_path) || app_fs_is_dir(src_path)) {
        app_print(cpp_mode ? "c++: file not found\n" : "cc: file not found\n");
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
    if (compile_source(src_path, src_buf, (size_t)rd, &entry_off, cpp_mode) != 0) return -1;
    return vm_run(g_cc.code, g_cc.code_len, g_cc.data, g_cc.data_len, entry_off, argc, argv);
}

int poscc_compile_and_run(const char *src_path, int argc, char **argv) {
    return compile_and_run_mode(src_path, argc, argv, has_cpp_ext(src_path));
}

int poscxx_compile_and_run(const char *src_path, int argc, char **argv) {
    return compile_and_run_mode(src_path, argc, argv, 1);
}
