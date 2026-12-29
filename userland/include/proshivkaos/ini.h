#ifndef POS_INI_H
#define POS_INI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POS_INI_ERR_ARGUMENT (-1)
#define POS_INI_ERR_SYNTAX   (-2)
#define POS_INI_ERR_FULL     (-3)

#define POS_INI_MAX_ENTRIES 128u
#define POS_INI_MAX_NAME    64u

typedef struct {
    const char *section;
    const char *key;
    const char *value;
} pos_ini_entry_t;

typedef struct {
    pos_ini_entry_t entries[POS_INI_MAX_ENTRIES];
    size_t count;
    size_t error_line;
} pos_ini_t;

/* Parses a mutable, NUL-terminated INI buffer in place. The buffer must remain
 * alive while values are in use. Supports [sections], key=value, quoted
 * values, ;/# whole-line comments and escaped characters in quoted values.
 * Duplicate keys replace earlier values (last value wins). */
int pos_ini_parse(pos_ini_t *ini, char *text);
const char *pos_ini_get(const pos_ini_t *ini, const char *section,
                         const char *key);
int pos_ini_get_int(const pos_ini_t *ini, const char *section,
                     const char *key, int64_t *out);
int pos_ini_get_bool(const pos_ini_t *ini, const char *section,
                      const char *key, int *out);

#ifdef __cplusplus
}
#endif
#endif
