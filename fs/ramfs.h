/* fs/ramfs.h — RamFS с директориями (плоский список записей с полными
 * путями вместо настоящего дерева — проще, но ведёт себя как обычная ФС
 * снаружи: ls/cd/mkdir/pwd работают ожидаемо).
 *
 * ОБРАТНАЯ СОВМЕСТИМОСТЬ: текстовый shell.c (make run-kernel) вызывает
 * ramfs_touch("name")/ramfs_lookup("name") без слэшей — такие имена
 * трактуются как находящиеся в корне "/", ровно как раньше, когда
 * директорий не было вообще. ramfs_list() тоже сохранён — листит корень.
 */
#ifndef PROSHIVKAOS_RAMFS_H
#define PROSHIVKAOS_RAMFS_H

#include "hal.h"

#define RAMFS_MAX_ENTRIES    512
#define RAMFS_MAX_FILES      RAMFS_MAX_ENTRIES   /* алиас — старое имя, используется в shell.c */
#define RAMFS_MAX_NAME_LEN   256   /* последний сегмент пути (до 255 байт) */
#define RAMFS_MAX_PATH_LEN   256   /* полный путь, включая завершающий NUL */
#define RAMFS_MAX_FILE_SIZE  16384 /* «окно» в ОЗУ: первые 16 КиБ файла */

/* БОЛЬШИЕ ФАЙЛЫ (нужен диск, см. ramfs_persist.c). У такого файла
 * size > RAMFS_MAX_FILE_SIZE, а в data[] лежат только ПЕРВЫЕ 16 КиБ; остальное
 * («хвост») — в кластерах на диске и читается через ramfs_read(). Перебирать
 * data[] до size НЕЛЬЗЯ (выход за массив) — границу даёт ramfs_inline_len().
 * Без диска файлы по-прежнему ограничены окном.
 *
 * 16 КиБ окна + 256 кластеров по 1 МиБ = 256 МиБ + 16 КиБ на файл. */
#define RAMFS_CLUSTER_BYTES  (1024u * 1024u)
#define RAMFS_MAX_CLUSTERS   256u
#define RAMFS_MAX_BIG_SIZE   (RAMFS_MAX_FILE_SIZE + RAMFS_MAX_CLUSTERS * RAMFS_CLUSTER_BYTES)

typedef struct {
    char path[RAMFS_MAX_PATH_LEN];  /* полный абсолютный путь, "/" для корня */
    char name[RAMFS_MAX_NAME_LEN];  /* последний сегмент — то, что показывает ls */
    int  is_dir;
    int  is_symlink;
    uint8_t data[RAMFS_MAX_FILE_SIZE];  /* не используется для директорий */
    size_t size;
    int used;
} ramfs_file_t;

/* Сколько байт файла лежит в data[] (для большого файла — только окно). */
static inline size_t ramfs_inline_len(const ramfs_file_t *f) {
    return f->size > RAMFS_MAX_FILE_SIZE ? RAMFS_MAX_FILE_SIZE : f->size;
}

void ramfs_init(void);   /* создаёт "/" и welcome.txt (если дерево не загружено с диска) */

/* Пути без ведущего "/" трактуются как находящиеся в корне "/" —
 * для реальной работы с текущим каталогом резолвьте путь на стороне
 * вызывающего кода (см. gui/terminal_app.c) и передавайте уже полный путь. */
int  ramfs_touch(const char *path);                        /* создать пустой файл; 0 = ok */
int  ramfs_mkdir(const char *path);
int  ramfs_symlink(const char *target, const char *path);
long ramfs_readlink(const char *path, char *buf, size_t size);                         /* создать директорию; 0 = ok */
/* Удалить файл или пустую директорию. 0 = ok; -1 — не найдено или "/";
 * -2 — директория не пуста. */
int  ramfs_rm(const char *path);
/* Принудительно удалить файл или директорию вместе с содержимым (не "/").
 * Отсутствующий путь считается успехом (0). */
int  ramfs_rm_force(const char *path);
/* Переименовать/переместить файл или пустую директорию. Существующий файл
 * назначения заменяется (как POSIX rename), каталоги не заменяются.
 * Большие файлы поддерживаются: меняется только заголовок слота.
 * 0 = ok; -1 — ошибка. */
int  ramfs_rename(const char *old_path, const char *new_path);
/* Заменить содержимое файла целиком. 0 = ok; -1 — нет такого файла или это
 * директория; -2 — файл не поместился (больше окна, а диска нет/мало места,
 * либо больше RAMFS_MAX_BIG_SIZE). При ошибке старое содержимое НЕ меняется. */
int  ramfs_write(const char *path, const char *data, size_t len);

/* Прочитать len байт, начиная со смещения off, из файла любого размера.
 * Возвращает сколько прочитано (0 — конец файла), -1 — ошибка. */
long ramfs_read(const char *path, size_t off, void *buf, size_t len);

/* Потоковая запись (для zip/unzip): файл создаётся/усекается в begin,
 * write дописывает данные в конец, end фиксирует размер, abort удаляет
 * недописанный файл. Одновременно может быть открыт только один поток.
 * Без диска поток ограничен inline-окном (RAMFS_MAX_FILE_SIZE); с диском
 * хвост пишется в кластеры сразу, без перезаписи всего файла на каждом
 * чанке. 0 — успех, -1 — ошибка. */
int  ramfs_stream_begin(const char *path);
int  ramfs_stream_write(const void *buf, size_t len);
int  ramfs_stream_end(void);
void ramfs_stream_abort(void);
/* Write/truncate for syscall-backed descriptors, including files stored in disk clusters. */
long ramfs_write_at(const char *path, size_t off, const void *buf, size_t len);
int  ramfs_truncate(const char *path, size_t size);

/* Место под хвосты больших файлов: свободно/всего, в байтах. Без диска 0/0. */
void ramfs_space(uint32_t *free_bytes, uint32_t *total_bytes);

/* Занятость дерева для statfs/sysinfo: суммарная ёмкость inline-окон и
 * сколько из неё занято, плюс число свободных записей. Дисковый пул
 * кластеров сюда не входит — его отдаёт ramfs_space(). */
void ramfs_usage(uint64_t *capacity_bytes, uint64_t *used_bytes,
                 uint32_t *free_entries);
const ramfs_file_t *ramfs_lookup(const char *path);
int  ramfs_is_dir(const char *path);                         /* 1, если путь существует и это директория */

size_t ramfs_list(const ramfs_file_t **out, size_t max);              /* содержимое "/" — для обратной совместимости */
size_t ramfs_list_dir(const char *dir_path, const ramfs_file_t **out, size_t max);

/* ---- Постоянное хранение (fs/ramfs_persist.c) ----
 * Если в системе есть блочное устройство (hal/hal_blk.h), RamFS при старте
 * загружается с него, а каждое изменение сразу пишется обратно. Без диска
 * всё работает как раньше, только в ОЗУ. Вызывающему коду ничего делать не
 * нужно; функции ниже — для диагностики. */
enum {
    RAMFS_PERSIST_NONE = 0,       /* диска нет — работаем в ОЗУ               */
    RAMFS_PERSIST_MOUNTED,        /* дерево загружено с диска                  */
    RAMFS_PERSIST_FORMATTED,      /* чистый диск отформатирован                */
    RAMFS_PERSIST_FOREIGN,        /* на диске чужие данные — не трогаем        */
    RAMFS_PERSIST_BAD_GEOMETRY,   /* наш формат, но с другими лимитами         */
    RAMFS_PERSIST_TOO_SMALL,      /* диск меньше нужного                       */
    RAMFS_PERSIST_ERROR           /* сбой ввода-вывода при подключении         */
};

int         ramfs_persist_state(void);        /* RAMFS_PERSIST_*                       */
const char *ramfs_persist_state_name(void);   /* короткая строка для экрана/консоли   */
unsigned    ramfs_persist_errors(void);       /* сколько записей/чтений не удалось    */

/* Внутреннее: вызывается из ramfs.c */
int  ramfs_persist_attach(ramfs_file_t *tbl, size_t n);  /* 1 — дерево загружено с диска */
void ramfs_persist_save(const ramfs_file_t *tbl, size_t idx);
int  ramfs_persist_big_ok(void);                           /* 1 — хвосты на диск писать можно */
int  ramfs_persist_write_big(ramfs_file_t *tbl, size_t idx, const uint8_t *data, size_t len);
/* Потоковая запись большого файла: окно и хвост принимаются по порядку,
 * заголовок коммитится один раз в end. */
int  ramfs_persist_stream_begin(ramfs_file_t *tbl, size_t idx);
int  ramfs_persist_stream_write(ramfs_file_t *tbl, const uint8_t *data, size_t len);
int  ramfs_persist_stream_end(ramfs_file_t *tbl, size_t idx);
void ramfs_persist_stream_abort(void);
int  ramfs_persist_rename(ramfs_file_t *tbl, size_t idx);
int  ramfs_persist_rewrite(ramfs_file_t *tbl, size_t idx, size_t write_off, const void *write_buf, size_t write_len, size_t new_size);
int  ramfs_persist_read_tail(size_t idx, size_t off, void *buf, size_t len);   /* off — от конца окна */
void ramfs_persist_space(uint32_t *free_bytes, uint32_t *total_bytes);

#endif
