#include <proshivkaos/json.h>
#include <proshivkaos/ini.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_json(void) {
    const char json[] =
        "{\"type\":\"message\",\"nick\":\"Wiros\","
        "\"text\":\"Привет\\n\\uD83D\\uDE80\","
        "\"mentions\":[\"Wiros\",\"Alice\"],\"ok\":true,\"count\":-42}";
    pos_json_token_t tokens[64];
    pos_json_doc_t doc;
    assert(pos_json_parse(&doc, json, sizeof(json)-1, tokens, 64) == 0);
    assert(tokens[doc.root].type == POS_JSON_OBJECT);

    size_t type = pos_json_object_get(&doc, doc.root, "type");
    assert(pos_json_string_equals(&doc, type, "message"));
    size_t nick = pos_json_object_get(&doc, doc.root, "nick");
    assert(pos_json_string_equals(&doc, nick, "Wiros"));

    size_t text = pos_json_object_get(&doc, doc.root, "text");
    char decoded[64];
    long decoded_len = pos_json_string(&doc, text, decoded, sizeof(decoded));
    assert(decoded_len > 0);
    assert(strcmp(decoded, "Привет\n🚀") == 0);
    char tiny[2] = {'x', 'x'};
    assert(pos_json_string(&doc, text, tiny, sizeof(tiny)) == POS_JSON_ERR_OUTPUT);
    assert(tiny[1] == '\0');

    size_t mentions = pos_json_object_get(&doc, doc.root, "mentions");
    assert(pos_json_array_get(&doc, mentions, 0) != POS_JSON_NO_TOKEN);
    assert(pos_json_string_equals(&doc, pos_json_array_get(&doc, mentions, 1), "Alice"));

    int truth = 0;
    assert(pos_json_boolean(&doc, pos_json_object_get(&doc, doc.root, "ok"), &truth) == 0);
    assert(truth == 1);
    int64_t number = 0;
    assert(pos_json_integer(&doc, pos_json_object_get(&doc, doc.root, "count"), &number) == 0);
    assert(number == -42);

    char escaped[64];
    long escaped_len = pos_json_escape("a\n\"b", 4, escaped, sizeof(escaped));
    assert(escaped_len == 8);
    assert(memcmp(escaped, "\"a\\n\\\"b\"", 8) == 0);
    assert(escaped[8] == '\0');

    char long_json[700];
    memset(long_json, 'a', 300);
    long_json[300] = '\0';
    char long_wire[640];
    int long_n = snprintf(long_wire, sizeof(long_wire), "{\"%s\":\"%s\"}", long_json, long_json);
    assert(long_n > 0 && (size_t)long_n < sizeof(long_wire));
    assert(pos_json_parse(&doc, long_wire, (size_t)long_n, tokens, 64) == 0);
    size_t long_value = pos_json_object_get(&doc, doc.root, long_json);
    assert(long_value != POS_JSON_NO_TOKEN);
    assert(pos_json_string_equals(&doc, long_value, long_json));

    const char bad[] = "{\"x\":1,}";
    assert(pos_json_parse(&doc, bad, sizeof(bad)-1, tokens, 64) < 0);
    const char trailing[] = "true false";
    assert(pos_json_parse(&doc, trailing, sizeof(trailing)-1, tokens, 64) < 0);
}

static void test_ini(void) {
    char text[] =
        "; comment\n"
        "[connection] ; client settings\n"
        "host = chat.example.test\n"
        "port = 1991 ; default port\n"
        "tls = true\n"
        "[user]\n"
        "nickname = Wiros\n"
        "[customization]\n"
        "greeting = \"Hello; # welcome\\nthere\" # comment\n";
    pos_ini_t ini;
    assert(pos_ini_parse(&ini, text) == 0);
    assert(strcmp(pos_ini_get(&ini, "connection", "host"), "chat.example.test") == 0);
    int64_t port = 0;
    assert(pos_ini_get_int(&ini, "connection", "port", &port) == 0 && port == 1991);
    int tls = 0;
    assert(pos_ini_get_bool(&ini, "connection", "tls", &tls) == 0 && tls == 1);
    assert(strcmp(pos_ini_get(&ini, "user", "nickname"), "Wiros") == 0);
    assert(strcmp(pos_ini_get(&ini, "customization", "greeting"), "Hello; # welcome\nthere") == 0);

    char duplicate[] = "[x]\na=old\na=new\n";
    assert(pos_ini_parse(&ini, duplicate) == 0);
    assert(strcmp(pos_ini_get(&ini, "x", "a"), "new") == 0);

    char malformed[] = "[broken\na=b\n";
    assert(pos_ini_parse(&ini, malformed) < 0);
    assert(ini.error_line == 1);
}

int main(void) {
    test_json();
    test_ini();
    puts("JSON/INI tests: OK");
    return 0;
}
