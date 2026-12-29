#include "../protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    char wire[8192];
    size_t written = 0;
    jmsg_json_t json;
    char decoded[256];

    assert(jmsg_validate_nick("Wiros_12") == 0);
    assert(jmsg_validate_nick("bad nick") != 0);
    assert(jmsg_validate_nick("") != 0);
    assert(jmsg_validate_nick("Пользователь") == 0);
    assert(jmsg_validate_text("hello", 4096) == 0);
    assert(jmsg_validate_text("", 4096) != 0);
    assert(jmsg_validate_text("one\ntwo", 4096) != 0);

    assert(jmsg_encode_join("Wiros", wire, sizeof(wire), &written) == 0);
    assert(strcmp(wire, "{\"type\":\"join\",\"nick\":\"Wiros\"}") == 0);
    assert(jmsg_json_parse(&json, wire, written) == 0);
    assert(jmsg_json_get_string(&json, "type", decoded, sizeof(decoded)) == 0);
    assert(strcmp(decoded, "join") == 0);
    assert(jmsg_json_get_string(&json, "nick", decoded, sizeof(decoded)) == 0);
    assert(strcmp(decoded, "Wiros") == 0);

    assert(jmsg_encode_message("hello \"world\" \\ ok", wire,
                               sizeof(wire), &written) == 0);
    assert(jmsg_json_parse(&json, wire, written) == 0);
    assert(jmsg_json_get_string(&json, "type", decoded, sizeof(decoded)) == 0);
    assert(strcmp(decoded, "message") == 0);
    assert(jmsg_json_get_string(&json, "text", decoded, sizeof(decoded)) == 0);
    assert(strcmp(decoded, "hello \"world\" \\ ok") == 0);
    assert(pos_json_object_get(&json.doc, json.doc.root, "nick") == POS_JSON_NO_TOKEN);

    puts("jmsg protocol tests: OK");
    return 0;
}
