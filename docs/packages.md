# proshivkaOS packages (.ppkg)

The `.ppkg` format uses a 122-byte `PPKG` version 1 header and a payload type:

| Type | Value | Payload | Install path |
|---|---:|---|---|
| C | 1 | `.c` source, compiled by `poscc` | `/bin/<name>.pbin` |
| PBIN | 2 | proshivkaOS bytecode | `/bin/<name>.pbin` |
| ELF | 3 | ELF64 little-endian executable for x86_64 | `/bin/<name>.elf` |

ELF packages are accepted only for ET_EXEC / AMD64. The installer validates the
ELF header and PT_LOAD bounds from the file before installation, and the ELF
runtime validates the image again before launch. PBIN packages are checked for
the PBIN magic/version and section bounds. Installation is performed by
`pkg install`; removal uses `pkg remove <name>`. The shell can launch an
installed ELF as `jmsg` or `run jmsg`; the full path works as
`run /bin/jmsg.elf`.

## Size limits and streaming install

The package size limit is 64 MiB (`PPKG_MAX_SIZE`). The installer does not load
the whole package into RAM: it reads the 122-byte header, validates the payload
from the source file, copies the payload to a temporary file in 4-KiB chunks
through the streaming RamFS API, and atomically replaces `/bin/<name>.*` with
`rename`. The package database is updated only after the binary is in place,
and a failed install removes its temporary file.

A payload larger than the 16-KiB RamFS inline window requires a mounted
persistent disk (`RAMFS_MAX_BIG_SIZE` is the hard ceiling). Without a disk the
install fails cleanly and leaves the previously installed version untouched.
Downloading a package by name (`pkg install <name>`) streams the HTTP response
directly into a temporary RamFS file; the repository index still uses a small
fixed buffer (16 KiB).

Package metadata is stored in `/var/pkg.db` as `name|version|path|desc` lines
(16-KiB database limit). Upgrades replace the previous binary even if its type
changes (for example `.pbin` to `.elf`), and the old payload is removed.

## Building an ELF package

```sh
make ARCH=x86_64 jmsg-package
# Result: build/userland-x86_64/apps/jmsg.ppkg
```
