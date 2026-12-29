#ifndef POS_JSON_H
#define POS_JSON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POS_JSON_MAX_DEPTH 32u
#define POS_JSON_ERR_SYNTAX   (-1)
#define POS_JSON_ERR_TOKENS   (-2)
#define POS_JSON_ERR_DEPTH    (-3)
#define POS_JSON_ERR_ARGUMENT (-4)
#define POS_JSON_ERR_OUTPUT   (-5)
#define POS_JSON_NO_TOKEN  ((size_t)-1)

typedef enum {
    POS_JSON_OBJECT = 1,
    POS_JSON_ARRAY,
    POS_JSON_STRING,
    POS_JSON_NUMBER,
    POS_JSON_TRUE,
    POS_JSON_FALSE,
    POS_JSON_NULL
} pos_json_type_t;

typedef struct {
    pos_json_type_t type;
    size_t start;       /* value start; string excludes surrounding quotes */
    size_t end;         /* one past the value */
    size_t key_start;   /* object member key, or POS_JSON_NO_TOKEN */
    size_t key_len;
    size_t first_child;
    size_t next_sibling;
} pos_json_token_t;

typedef struct {
    const char *source;
    size_t source_len;
    pos_json_token_t *tokens;
    size_t token_capacity;
    size_t token_count;
    size_t root;
    size_t error_offset;
} pos_json_doc_t;

/* Parses one complete JSON value. The caller owns the source and token array.
 * Whitespace before and after the root is accepted; trailing data is not. */
int pos_json_parse(pos_json_doc_t *doc, const char *source, size_t source_len,
                    pos_json_token_t *tokens, size_t token_capacity);

/* Finds an object member by its decoded key. Returns POS_JSON_NO_TOKEN when
 * the token is not an object or the member does not exist. */
size_t pos_json_object_get(const pos_json_doc_t *doc, size_t object,
                            const char *key);
size_t pos_json_array_get(const pos_json_doc_t *doc, size_t array,
                           size_t index);

/* Decodes a JSON string token into UTF-8. Output is always NUL terminated when
 * out_capacity is non-zero. Returns decoded byte count, or a negative error. */
long pos_json_string(const pos_json_doc_t *doc, size_t token,
                      char *out, size_t out_capacity);
int pos_json_string_equals(const pos_json_doc_t *doc, size_t token,
                            const char *text);
int pos_json_integer(const pos_json_doc_t *doc, size_t token, int64_t *out);
int pos_json_boolean(const pos_json_doc_t *doc, size_t token, int *out);

/* Writes a JSON-escaped string, including surrounding quotes and a trailing
 * NUL byte. Returns the number of JSON bytes excluding NUL, or a negative
 * error if the output buffer is too small. */
long pos_json_escape(const char *text, size_t text_len,
                      char *out, size_t out_capacity);

#ifdef __cplusplus
}
#endif
#endif
