#ifndef JMSG_PROTOCOL_H
#define JMSG_PROTOCOL_H

#include <stddef.h>
#include <proshivkaos/json.h>

#define JMSG_MAX_NICK_BYTES 32u
#define JMSG_MAX_MESSAGE_BYTES 4096u
#define JMSG_JSON_TOKENS 128u
#define JMSG_JSON_BUFFER 8192u

typedef struct {
    pos_json_doc_t doc;
    pos_json_token_t tokens[JMSG_JSON_TOKENS];
} jmsg_json_t;

int jmsg_validate_nick(const char *nick);
int jmsg_validate_text(const char *text, size_t max_bytes);
int jmsg_json_get_string(const jmsg_json_t *json, const char *key,
                         char *out, size_t capacity);
int jmsg_json_parse(jmsg_json_t *json, const char *wire, size_t length);
int jmsg_encode_join(const char *nick, char *out, size_t capacity,
                     size_t *written);
int jmsg_encode_message(const char *text, char *out, size_t capacity,
                        size_t *written);

#endif
