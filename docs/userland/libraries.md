# proshivkaOS Userland libraries

This directory contains reusable C libraries for Ring 3 applications. They are
ordinary static libraries; they are not linked into the kernel.

## Libraries

| Archive | Public header | Purpose |
| --- | --- | --- |
| `libjson.a` | `<proshivkaos/json.h>` | JSON tokenizer/parser, accessors and string escaping |
| `libini.a` | `<proshivkaos/ini.h>` | In-place INI parser and typed accessors |
| `libwebsocket.a` | `<proshivkaos/websocket.h>` | RFC 6455 WebSocket protocol over caller-supplied stream callbacks |
| `libtls.a` | `<proshivkaos/tls.h>` | Existing TLS 1.3 client engine and userland wrapper (unauthenticated; development only) |
| `libnet.a` | `<proshivkaos/net.h>` | IPv4 TCP client, DNS helper and WebSocket/WSS transport adapters |

## Build

The current Ring 3 ELF ABI is x86_64. Build the target static libraries with:

```sh
make ARCH=x86_64 userland-libs
```

The resulting archives are placed in `build/userland-x86_64/lib/`:

```text
libjson.a  libini.a  libwebsocket.a  libtls.a  libnet.a
```

Run host-side unit tests with:

```sh
make test-userland-libs
```

The `lib/Makefile` can also be used independently by setting `CC`, `AR`,
`CFLAGS`, `BUILD_DIR`, and `INCLUDE_DIR`.

## JSON

The parser does not allocate memory. The caller owns the source string and
provides a token array. Both must remain alive while the parsed document is
used. `pos_json_parse()` returns zero on success or one of the `POS_JSON_ERR_*`
values on failure. `doc.error_offset` indicates the parser's failure offset.

Object lookups decode escaped member names. String accessors decode escapes
and UTF-16 surrogate pairs into UTF-8. `pos_json_escape()` writes a quoted,
JSON-escaped UTF-8 string into a caller-provided buffer.

## INI

`pos_ini_parse()` modifies its NUL-terminated input buffer in place. Sections,
keys and values are stored as pointers into that buffer; do not release or
reuse the buffer until the `pos_ini_t` is no longer needed. The parser supports
`[section]`, `key=value`, whole-line `;` and `#` comments, inline comments
outside quoted strings, and quoted values with `\\`, `\"`, `\n`, `\r` and
`\t` escapes. The last duplicate key wins.

## WebSocket and transport boundary

`libwebsocket` implements the HTTP/1.1 Upgrade handshake, validates
`Sec-WebSocket-Accept`, masks client frames, and handles text/binary messages,
fragmentation, Ping/Pong and Close control frames. Processed Ping/Pong
frames return `POS_WS_CONTROL`, allowing interactive clients to resume their
input/event loop instead of blocking for a following data frame. It does not open sockets or
perform TLS itself. For a plain `ws://` connection, `libnet` provides the
IPv4 TCP client and a `pos_ws_io_t` callback adapter.

The x86_64 Ring 3 syscall ABI now exposes a minimal IPv4 TCP client:
`pos_socket`, `pos_connect`, `pos_send`, `pos_recv`, `pos_shutdown` and
`pos_net_resolve`. The current `net/tcp.c` implementation has one global TCP
control block, so only one stream can be open system-wide. There is no UDP
socket API, IPv6, `listen`/`accept`, simultaneous independent connections or
nonblocking connect. See `docs/USERLAND_NETWORK.md` for limits and examples.

For `wss://`, `libtls` exposes the existing TLS 1.3 engine and `libnet`
provides raw-TCP TLS callbacks plus a WSS WebSocket adapter. **The current TLS
engine does not validate the peer certificate chain, signature, trust root or
hostname.** Its `pos_tls_connect_unverified()` API is intentionally named to
make that unsafe state explicit. Do not send credentials, tokens or private
data through it. The x86 kernel `getrandom` source is also currently based on
timing jitter and is not suitable for real cryptographic secrets. Production
WSS requires authenticated certificates and a cryptographically secure
random generator.

Link static libraries in dependency order, for example:

```sh
-Lbuild/userland-x86_64/lib -lnet -lwebsocket -ltls -ljson -lini
```

## Example: JSON

```c
#include <proshivkaos/json.h>

static int inspect_message(const char *wire, size_t wire_len)
{
    pos_json_doc_t doc;
    pos_json_token_t tokens[128];
    if (pos_json_parse(&doc, wire, wire_len, tokens, 128) != 0)
        return -1;

    size_t type = pos_json_object_get(&doc, doc.root, "type");
    return pos_json_string_equals(&doc, type, "message") ? 0 : -1;
}
```

## Example: INI

```c
#include <proshivkaos/ini.h>

static int read_port(char *mutable_ini_text, int64_t *port)
{
    pos_ini_t config;
    if (pos_ini_parse(&config, mutable_ini_text) != 0)
        return -1;
    return pos_ini_get_int(&config, "connection", "port", port);
}
```

## Example: WebSocket

```c
#include <proshivkaos/websocket.h>

/* The callbacks must be backed by an already-connected stream. */
static pos_ws_io_t stream_io = {
    .ctx = /* transport context */ 0,
    .send = /* stream send callback */ 0,
    .recv = /* stream receive callback */ 0,
    .close = 0,
    .random = /* secure random callback */ 0,
};

/* pos_ws_handshake(&ws, &stream_io, "chat.example", 80, "/ws", 5000); */
```
