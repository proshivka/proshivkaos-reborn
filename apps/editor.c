/* apps/editor.c — адаптивный полноэкранный текстовый редактор (text, gui, touch).
 *
 * Адаптируется под произвольное разрешение экрана/окна через editor_io_t
 * (вертикальный и горизонтальный скролл, адаптивная ширина gutter и статус-бара).
 * Поддерживает автодополнение скобок и кавычек: (), [], {}, "", ''.
 */
#include "hal.h"
#include "ramfs.h"
#include "editor.h"

#define EDITOR_MAX_LINES  200
#define EDITOR_LINE_CAP   120
#define EDITOR_MAX_COLS   240

#define CTRL_KEY(k) ((k) & 0x1f)

enum {
    PROMPT_NONE = 0,
    PROMPT_SEARCH,
    PROMPT_QUIT
};

typedef struct {
    char text[EDITOR_LINE_CAP + 1];
    int  len;
} editor_line_t;

static editor_line_t lines[EDITOR_MAX_LINES];
static int  line_count;
static int  cur_row, cur_col;
static int  top_line, left_col;
static int  ed_rows = 25, ed_cols = 80;
static int  dirty;
static int  locked;
static char cur_filename[RAMFS_MAX_PATH_LEN];
static char status_msg[EDITOR_MAX_COLS];

static int  prompt_mode;
static char prompt_buf[64];
static int  prompt_len;

/* ---------------- Геометрия ---------------- */

static int ed_gutter_w(void) { return ed_cols < 40 ? 4 : 5; }
static int ed_text_cols(void) { int c = ed_cols - ed_gutter_w(); return c > 1 ? c : 1; }
static int ed_text_rows(void) { return ed_rows > 1 ? (ed_rows - 1) : 1; }

/* ---------------- Мелкие строковые хелперы ---------------- */

static size_t str_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static void str_copy(char *dst, const char *src, size_t max) {
    size_t i = 0;
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void put_str(char *dst, int *pos, int max, const char *s) {
    while (*s && *pos < max) dst[(*pos)++] = *s++;
}

static void put_int(char *dst, int *pos, int max, int n) {
    char tmp[12];
    int  i = 0;
    if (n == 0) {
        tmp[i++] = '0';
    } else {
        int neg = n < 0;
        if (neg) n = -n;
        while (n > 0) { tmp[i++] = (char)('0' + (n % 10)); n /= 10; }
        if (neg) tmp[i++] = '-';
    }
    while (i > 0 && *pos < max) dst[(*pos)++] = tmp[--i];
}

/* ---------------- Редактирование буфера строк ---------------- */

static void line_insert_char(int row, int col, char c) {
    editor_line_t *l = &lines[row];
    if (l->len >= EDITOR_LINE_CAP) return;

    for (int i = l->len; i > col; i--) l->text[i] = l->text[i - 1];
    l->text[col] = c;
    l->len++;
    l->text[l->len] = '\0';
    dirty = 1;
}

static void line_delete_char(int row, int col) {
    editor_line_t *l = &lines[row];
    if (col < 0 || col >= l->len) return;

    for (int i = col; i < l->len - 1; i++) l->text[i] = l->text[i + 1];
    l->len--;
    l->text[l->len] = '\0';
    dirty = 1;
}

static void editor_insert_newline(void) {
    if (line_count >= EDITOR_MAX_LINES) return;

    for (int i = line_count; i > cur_row + 1; i--) lines[i] = lines[i - 1];

    editor_line_t *cur  = &lines[cur_row];
    editor_line_t *next = &lines[cur_row + 1];

    int tail_len = cur->len - cur_col;
    for (int i = 0; i < tail_len; i++) next->text[i] = cur->text[cur_col + i];
    next->text[tail_len] = '\0';
    next->len = tail_len;

    cur->text[cur_col] = '\0';
    cur->len = cur_col;

    line_count++;
    cur_row++;
    cur_col = 0;
    dirty = 1;
}

static int is_empty_pair(char open_ch, char close_ch) {
    return (open_ch == '(' && close_ch == ')') ||
           (open_ch == '[' && close_ch == ']') ||
           (open_ch == '{' && close_ch == '}') ||
           (open_ch == '"' && close_ch == '"') ||
           (open_ch == '\'' && close_ch == '\'');
}

static char matching_close(char c) {
    if (c == '(') return ')';
    if (c == '[') return ']';
    if (c == '{') return '}';
    if (c == '"') return '"';
    if (c == '\'') return '\'';
    return 0;
}

static void editor_delete_backward(void) {
    if (cur_col > 0) {
        editor_line_t *l = &lines[cur_row];
        if (cur_col < l->len && is_empty_pair(l->text[cur_col - 1], l->text[cur_col])) {
            line_delete_char(cur_row, cur_col);
            line_delete_char(cur_row, cur_col - 1);
            cur_col--;
            return;
        }
        line_delete_char(cur_row, cur_col - 1);
        cur_col--;
        return;
    }
    if (cur_row == 0) return;

    editor_line_t *prev = &lines[cur_row - 1];
    editor_line_t *cur  = &lines[cur_row];
    int new_col = prev->len;

    for (int i = 0; i < cur->len && prev->len < EDITOR_LINE_CAP; i++)
        prev->text[prev->len++] = cur->text[i];
    prev->text[prev->len] = '\0';

    for (int i = cur_row; i < line_count - 1; i++) lines[i] = lines[i + 1];
    line_count--;

    cur_row--;
    cur_col = new_col;
    dirty = 1;
}

static void editor_delete_forward(void) {
    editor_line_t *cur = &lines[cur_row];
    if (cur_col < cur->len) {
        line_delete_char(cur_row, cur_col);
        return;
    }
    if (cur_row + 1 >= line_count) return;

    editor_line_t *next = &lines[cur_row + 1];
    for (int i = 0; i < next->len && cur->len < EDITOR_LINE_CAP; i++)
        cur->text[cur->len++] = next->text[i];
    cur->text[cur->len] = '\0';

    for (int i = cur_row + 1; i < line_count - 1; i++) lines[i] = lines[i + 1];
    line_count--;
    dirty = 1;
}

/* ---------------- Навигация ---------------- */

static void move_cursor(int key) {
    int tr = ed_text_rows();
    switch (key) {
        case HAL_KEY_LEFT:
            if (cur_col > 0) cur_col--;
            else if (cur_row > 0) { cur_row--; cur_col = lines[cur_row].len; }
            break;
        case HAL_KEY_RIGHT:
            if (cur_col < lines[cur_row].len) cur_col++;
            else if (cur_row + 1 < line_count) { cur_row++; cur_col = 0; }
            break;
        case HAL_KEY_UP:
            if (cur_row > 0) cur_row--;
            break;
        case HAL_KEY_DOWN:
            if (cur_row + 1 < line_count) cur_row++;
            break;
        case HAL_KEY_HOME:
            cur_col = 0;
            break;
        case HAL_KEY_END:
            cur_col = lines[cur_row].len;
            break;
        case HAL_KEY_PAGE_UP:
            cur_row -= tr;
            if (cur_row < 0) cur_row = 0;
            break;
        case HAL_KEY_PAGE_DOWN:
            cur_row += tr;
            if (cur_row >= line_count) cur_row = line_count - 1;
            break;
        default:
            break;
    }
    if (cur_col > lines[cur_row].len) cur_col = lines[cur_row].len;
}

/* ---------------- Загрузка и сохранение ---------------- */

static void editor_load(const char *path) {
    str_copy(cur_filename, path, sizeof(cur_filename));
    line_count = 1;
    lines[0].len = 0;
    lines[0].text[0] = '\0';
    cur_row = cur_col = top_line = left_col = 0;
    dirty = 0;
    locked = 0;
    prompt_mode = PROMPT_NONE;
    prompt_len = 0;
    prompt_buf[0] = '\0';
    status_msg[0] = '\0';

    const ramfs_file_t *f = ramfs_lookup(path);
    if (!f) {
        str_copy(status_msg, "novyy fayl", sizeof(status_msg));
        return;
    }
    if (f->size > RAMFS_MAX_FILE_SIZE) {
        locked = 1;
        str_copy(status_msg, "bolshoy fayl: tolko chtenie", sizeof(status_msg));
    }

    int row = 0, col = 0;
    size_t lim = ramfs_inline_len(f);
    for (size_t i = 0; i < lim && row < EDITOR_MAX_LINES; i++) {
        char c = (char)f->data[i];
        if (c == '\r') continue;
        if (c == '\n') {
            lines[row].text[col] = '\0';
            lines[row].len = col;
            row++;
            col = 0;
            if (row < EDITOR_MAX_LINES) { lines[row].len = 0; lines[row].text[0] = '\0'; }
        } else if (col < EDITOR_LINE_CAP) {
            lines[row].text[col++] = c;
        }
    }

    if (row < EDITOR_MAX_LINES && (col > 0 || row == 0)) {
        lines[row].text[col] = '\0';
        lines[row].len = col;
        row++;
    }

    line_count = row > 0 ? row : 1;
}

static void editor_save(void) {
    if (locked) {
        str_copy(status_msg, "bolshoy fayl: ne sohranen", sizeof(status_msg));
        return;
    }
    static char out[RAMFS_MAX_FILE_SIZE];
    size_t total = 0;

    for (int i = 0; i < line_count; i++) {
        for (int j = 0; j < lines[i].len && total < RAMFS_MAX_FILE_SIZE - 1; j++)
            out[total++] = lines[i].text[j];
        if (total < RAMFS_MAX_FILE_SIZE - 1)
            out[total++] = '\n';
    }

    if (!ramfs_lookup(cur_filename)) ramfs_touch(cur_filename);
    ramfs_write(cur_filename, out, total);
    dirty = 0;
    str_copy(status_msg, "sohraneno", sizeof(status_msg));
}

/* ---------------- Поиск (Ctrl+F) ---------------- */

static int line_find_from(const editor_line_t *l, int start_col, const char *needle, int needle_len) {
    if (needle_len == 0) return -1;
    for (int i = start_col; i + needle_len <= l->len; i++) {
        int match = 1;
        for (int j = 0; j < needle_len; j++) {
            if (l->text[i + j] != needle[j]) { match = 0; break; }
        }
        if (match) return i;
    }
    return -1;
}

static void editor_do_search(const char *query) {
    int qlen = (int)str_len(query);
    if (qlen == 0) return;

    int row = cur_row;
    int col = cur_col + 1;
    for (int steps = 0; steps < line_count; steps++) {
        if (col <= lines[row].len) {
            int found = line_find_from(&lines[row], col, query, qlen);
            if (found >= 0) {
                cur_row = row;
                cur_col = found;
                str_copy(status_msg, "naydeno", sizeof(status_msg));
                return;
            }
        }
        row = (row + 1) % line_count;
        col = 0;
    }
    str_copy(status_msg, "ne naydeno", sizeof(status_msg));
}

/* ---------------- Событийная обработка клавиш ---------------- */

void editor_open(const char *path) {
    editor_load(path);
}

int editor_handle_key(int c) {
    if (prompt_mode != PROMPT_NONE) {
        if (c == '\r') c = '\n';
        if (c == 27) {
            prompt_mode = PROMPT_NONE;
            prompt_len = 0;
            prompt_buf[0] = '\0';
            return 1;
        }
        if (prompt_mode == PROMPT_QUIT) {
            if (c == 'y' || c == 'Y') return 0;
            if (c == 'n' || c == 'N' || c == '\n') {
                prompt_mode = PROMPT_NONE;
                prompt_len = 0;
                prompt_buf[0] = '\0';
            }
            return 1;
        }
        /* PROMPT_SEARCH */
        if (c == '\n') {
            prompt_mode = PROMPT_NONE;
            editor_do_search(prompt_buf);
            return 1;
        }
        if (c == '\b' || c == 127) {
            if (prompt_len > 0) prompt_buf[--prompt_len] = '\0';
        } else if (c >= 32 && c < 127 && prompt_len < (int)sizeof(prompt_buf) - 1) {
            prompt_buf[prompt_len++] = (char)c;
            prompt_buf[prompt_len] = '\0';
        }
        return 1;
    }

    if (c == '\r') c = '\n';

    if (c == CTRL_KEY('s')) {
        editor_save();
    } else if (c == CTRL_KEY('q')) {
        if (!dirty) return 0;
        prompt_mode = PROMPT_QUIT;
        prompt_len = 0;
        prompt_buf[0] = '\0';
    } else if (c == CTRL_KEY('f')) {
        prompt_mode = PROMPT_SEARCH;
        prompt_len = 0;
        prompt_buf[0] = '\0';
    } else if (c == HAL_KEY_UP || c == HAL_KEY_DOWN || c == HAL_KEY_LEFT ||
               c == HAL_KEY_RIGHT || c == HAL_KEY_HOME || c == HAL_KEY_END ||
               c == HAL_KEY_PAGE_UP || c == HAL_KEY_PAGE_DOWN) {
        move_cursor(c);
    } else if (c == HAL_KEY_DEL) {
        editor_delete_forward();
    } else if (c == '\n') {
        editor_insert_newline();
    } else if (c == '\b' || c == 127) {
        editor_delete_backward();
    } else if (c == '\t') {
        for (int i = 0; i < 4; i++) { line_insert_char(cur_row, cur_col, ' '); cur_col++; }
    } else if (c >= 32 && c < 127) {
        char ch = (char)c;
        editor_line_t *l = &lines[cur_row];
        /* Пропуск уже стоящей закрывающей скобки или кавычки */
        if ((ch == ')' || ch == ']' || ch == '}' || ch == '"' || ch == '\'') &&
            cur_col < l->len && l->text[cur_col] == ch) {
            cur_col++;
        } else {
            char close_ch = matching_close(ch);
            line_insert_char(cur_row, cur_col, ch);
            cur_col++;
            if (close_ch && l->len < EDITOR_LINE_CAP) {
                line_insert_char(cur_row, cur_col, close_ch);
            }
        }
    }
    return 1;
}

/* ---------------- Адаптивная отрисовка ---------------- */

static void editor_scroll(void) {
    int tr = ed_text_rows();
    int tc = ed_text_cols();
    if (cur_row < top_line) top_line = cur_row;
    if (cur_row >= top_line + tr) top_line = cur_row - tr + 1;
    if (top_line < 0) top_line = 0;

    if (cur_col < left_col) left_col = cur_col;
    if (cur_col >= left_col + tc) left_col = cur_col - tc + 1;
    if (left_col < 0) left_col = 0;
}

void editor_render(const editor_io_t *io) {
    if (io->get_size) {
        int r = 25, c = 80;
        io->get_size(io->ctx, &r, &c);
        if (r < 6) r = 6;
        if (r > 128) r = 128;
        if (c < 20) c = 20;
        if (c > EDITOR_MAX_COLS) c = EDITOR_MAX_COLS;
        ed_rows = r;
        ed_cols = c;
    }

    editor_scroll();
    if (io->begin_frame) io->begin_frame(io->ctx);

    int tr = ed_text_rows();
    int tc = ed_text_cols();
    int gw = ed_gutter_w();
    int num_w = gw - 1;

    for (int screen_row = 0; screen_row < tr; screen_row++) {
        int file_row = top_line + screen_row;
        io->goto_xy(io->ctx, screen_row, 0);

        if (file_row < line_count) {
            io->set_color(io->ctx, HAL_COLOR_DARK_GREY, HAL_COLOR_BLACK);
            char numbuf[8];
            int  p = 0;
            put_int(numbuf, &p, (int)sizeof numbuf, file_row + 1);
            for (int pad = p; pad < num_w; pad++) io->putc(io->ctx, ' ');
            int start = p > num_w ? (p - num_w) : 0;
            for (int i = start; i < p; i++) io->putc(io->ctx, numbuf[i]);
            io->putc(io->ctx, ' ');
            io->reset_color(io->ctx);

            int avail = lines[file_row].len - left_col;
            if (avail < 0) avail = 0;
            if (avail > tc) avail = tc;
            for (int i = 0; i < avail; i++) io->putc(io->ctx, lines[file_row].text[left_col + i]);
            for (int i = gw + avail; i < ed_cols; i++) io->putc(io->ctx, ' ');
        } else {
            io->set_color(io->ctx, HAL_COLOR_BLUE, HAL_COLOR_BLACK);
            io->putc(io->ctx, '~');
            io->reset_color(io->ctx);
            for (int i = 1; i < ed_cols; i++) io->putc(io->ctx, ' ');
        }
    }

    /* Нижняя строка: статус-бар или строка запроса */
    char sline[EDITOR_MAX_COLS];
    int  pos = 0;
    int  max_s = ed_cols - 1;
    if (max_s < 1) max_s = 1;

    if (prompt_mode == PROMPT_SEARCH) {
        put_str(sline, &pos, max_s, "Poisk: ");
        put_str(sline, &pos, max_s, prompt_buf);
    } else if (prompt_mode == PROMPT_QUIT) {
        put_str(sline, &pos, max_s, "Sohranit net? Vyyti? (y/n): ");
    } else {
        put_str(sline, &pos, max_s, cur_filename);
        if (dirty) put_str(sline, &pos, max_s, "*");
        put_str(sline, &pos, max_s, " L");
        put_int(sline, &pos, max_s, cur_row + 1);
        put_str(sline, &pos, max_s, ":C");
        put_int(sline, &pos, max_s, cur_col + 1);
        if (status_msg[0]) {
            put_str(sline, &pos, max_s, " -- ");
            put_str(sline, &pos, max_s, status_msg);
        }
        if (ed_cols >= 60) put_str(sline, &pos, max_s, "  ^S save ^Q quit ^F find");
    }
    for (int i = pos; i < max_s; i++) sline[i] = ' ';

    io->goto_xy(io->ctx, ed_rows - 1, 0);
    io->set_color(io->ctx, HAL_COLOR_BLACK, HAL_COLOR_LIGHT_GREY);
    for (int i = 0; i < max_s; i++) io->putc(io->ctx, sline[i]);
    io->reset_color(io->ctx);

    int scr_r = (prompt_mode != PROMPT_NONE) ? (ed_rows - 1) : (cur_row - top_line);
    int scr_c = (prompt_mode != PROMPT_NONE) ? pos : (cur_col - left_col + gw);
    if (io->end_frame) io->end_frame(io->ctx, scr_r, scr_c);
    else io->goto_xy(io->ctx, scr_r, scr_c);
}
