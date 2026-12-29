# jmsg — proshivkaOS CLI client

A standalone x86_64 ELF command-line client for the jmsg WebSocket protocol.
It uses the system Userland libraries; JSON, INI, TCP, TLS and WebSocket are
not reimplemented in this application.

## System library dependencies

- `libjson` — incoming protocol JSON and outgoing JSON string escaping.
- `libini` — configuration parsing.
- `libnet` — DNS, TCP and transport callbacks.
- `libtls` — TLS 1.3 for `wss://` endpoints.
- `libwebsocket` — WebSocket handshake, framing, masking and Ping/Pong.

The app only owns protocol policy and the CLI.

## Build

From the repository root:

```sh
make ARCH=x86_64 userland-libs
make -C apps/jmsg ARCH=x86_64
```

Or use the root convenience target after applying the patch:

```sh
make ARCH=x86_64 jmsg
```

Output: `build/userland-x86_64/apps/jmsg.elf`.

The build is static and freestanding (`-nostdlib`); it targets the current
proshivkaOS x86_64 ELF process ABI, not Linux. The system `.a` libraries are
linked into the executable because the current Userland ABI does not yet have
a dynamic loader. `APP_CC` can select the cross-compiler, e.g.
`APP_CC=x86_64-elf-gcc`.

Create an installable package with `make ARCH=x86_64 jmsg-package`. It is
written to `build/userland-x86_64/apps/jmsg.ppkg`. Install from a local file
with `pkg install /path/to/jmsg.ppkg`; after installation,
run `jmsg`. The package manager stores native applications as
`/bin/jmsg.elf`. The large-file tail requires disk-backed persistent RamFS;
without a persistent disk, RamFS limits a file to its 16 KiB in-memory window.

## Configuration

Copy `examples/jmsg.ini` to `/etc/jmsg.ini` or `./jmsg.ini`:

```ini
[connection]
host = 127.0.0.1
port = 8080
path = /ws
tls = false

[user]
nickname = Wiros

[client]
max_message_bytes = 4096
```

Run `jmsg`; the nickname prompt appears when no nickname is configured. A
custom configuration can be passed as `jmsg ./jmsg.ini [nickname]`.

## Commands

- `/help` — show commands.
- `/clear` — scroll the text console with blank lines (does not require an
  ANSI terminal implementation).
- `/quit` — close the WebSocket and exit.

Other input lines are sent as chat messages. The client sends exactly the
protocol-defined `join` and `message` objects; it does not send a client-chosen
`nick` with chat messages.

## Network / security notes

The current kernel Userland network API exposes one global IPv4 TCP control
block, so this client uses a single connection. `tls = true` enables the
existing `pos_tls_connect_unverified()` implementation. That implementation
currently does not authenticate the server certificate or hostname; use it
only in isolated test networks and do not send secrets over it. Plain `ws://`
is the development default.
