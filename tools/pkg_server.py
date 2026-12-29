#!/usr/bin/env python3
"""tools/pkg_server.py — HTTP-сервер репозитория пакетов для proshivkaOS.

Запуск:
    python3 tools/pkg_server.py [--host 0.0.0.0] [--port 8080] [--dir repo]

Собрать .ppkg файл вручную:
    python3 tools/pkg_server.py --pack repo/sysinfo.c -o sysinfo.ppkg

Внутри QEMU (user-mode NAT) хост доступен по 10.0.2.2:8080:
    pkg update
    pkg avail
    pkg install sysinfo
"""
import argparse
import http.server
import os
import re
import struct
import sys
from pathlib import Path

PPKG_MAGIC = b"PPKG"
PPKG_VERSION = 1
PPKG_TYPE_C = 1
PPKG_TYPE_PBIN = 2
PPKG_TYPE_ELF = 3
PPKG_HEADER_SIZE = 122
PPKG_MAX_SIZE = 64 * 1024 * 1024
PACKAGE_NAME_RE = re.compile(r"^[A-Za-z0-9_.-]{1,31}$")


def parse_c_meta(path: Path, src_text: str):
    name = path.stem
    version = "1.0.0"
    desc = f"{name} package"
    for line in src_text.splitlines()[:10]:
        m = re.match(r"^\s*//\s*pkg:\s*(.+)$", line)
        if not m:
            continue
        for k, v in re.findall(r'(\w+)=("[^"]*"|\S+)', m.group(1)):
            v = v.strip('"')
            if k == "name":
                name = v
            elif k == "version":
                version = v
            elif k == "desc":
                desc = v
    return name, version, desc


def pack_ppkg(name: str, version: str, desc: str, ptype: int, payload: bytes) -> bytes:
    if not PACKAGE_NAME_RE.fullmatch(name) or name in (".", ".."):
        raise ValueError(f"invalid package name: {name!r}")
    if ptype not in (PPKG_TYPE_C, PPKG_TYPE_PBIN, PPKG_TYPE_ELF):
        raise ValueError(f"unsupported package type: {ptype}")
    if not payload:
        raise ValueError("package payload must not be empty")
    if PPKG_HEADER_SIZE + len(payload) > PPKG_MAX_SIZE:
        raise ValueError(f"package exceeds {PPKG_MAX_SIZE} bytes")

    def fixed(s: str, n: int) -> bytes:
        b = s.encode("utf-8")[: n - 1]
        return b + b"\x00" * (n - len(b))

    hdr = (
        PPKG_MAGIC
        + struct.pack("<BB", PPKG_VERSION, ptype)
        + fixed(name, 32)
        + fixed(version, 16)
        + fixed(desc, 64)
        + struct.pack("<I", len(payload))
    )
    assert len(hdr) == PPKG_HEADER_SIZE
    return hdr + payload


def validate_ppkg(raw: bytes):
    if len(raw) < PPKG_HEADER_SIZE or len(raw) > PPKG_MAX_SIZE:
        raise ValueError("invalid .ppkg size")
    if raw[:4] != PPKG_MAGIC or raw[4] != PPKG_VERSION:
        raise ValueError("invalid .ppkg magic/version")
    if raw[5] not in (PPKG_TYPE_C, PPKG_TYPE_PBIN, PPKG_TYPE_ELF):
        raise ValueError("unknown .ppkg type")
    name = raw[6:38].split(b"\x00", 1)[0].decode("utf-8", "strict")
    if not PACKAGE_NAME_RE.fullmatch(name) or name in (".", ".."):
        raise ValueError("invalid .ppkg package name")
    payload_len = struct.unpack_from("<I", raw, 118)[0]
    if payload_len == 0 or payload_len != len(raw) - PPKG_HEADER_SIZE:
        raise ValueError(".ppkg payload length does not match file size")
    return name


def load_repo(repo_dir: Path):
    pkgs = {}
    if not repo_dir.exists():
        return pkgs

    for p in sorted(repo_dir.iterdir()):
        if p.suffix == ".ppkg" and p.is_file():
            raw = p.read_bytes()
            try:
                name = validate_ppkg(raw)
            except (ValueError, UnicodeDecodeError) as exc:
                print(f"pkg_server: skipping {p}: {exc}", file=sys.stderr)
                continue
            ver = raw[38:54].split(b"\x00", 1)[0].decode("utf-8", "replace")
            desc = raw[54:118].split(b"\x00", 1)[0].decode("utf-8", "replace")
            pkgs[name] = (ver, desc, raw)
        elif p.suffix == ".c" and p.is_file():
            src = p.read_text(encoding="utf-8")
            name, ver, desc = parse_c_meta(p, src)
            try:
                raw = pack_ppkg(name, ver, desc, PPKG_TYPE_C, src.encode("utf-8"))
            except ValueError as exc:
                print(f"pkg_server: skipping {p}: {exc}", file=sys.stderr)
                continue
            pkgs[name] = (ver, desc, raw)
    return pkgs


def make_handler(repo_dir: Path):
    class RepoHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"

        def do_GET(self):
            pkgs = load_repo(repo_dir)
            req = self.path.split("?", 1)[0]
            if req == "/index.txt":
                lines = [f"{n}|{v}|{d}\n" for n, (v, d, _) in sorted(pkgs.items())]
                body = "".join(lines).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/plain; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(body)
                return

            if req.startswith("/") and req.endswith(".ppkg"):
                name = req[1:-5]
                if name in pkgs:
                    body = pkgs[name][2]
                    self.send_response(200)
                    self.send_header("Content-Type", "application/octet-stream")
                    self.send_header("Content-Length", str(len(body)))
                    self.send_header("Connection", "close")
                    self.end_headers()
                    self.wfile.write(body)
                    return

            msg = b"Not Found\n"
            self.send_response(404)
            self.send_header("Content-Length", str(len(msg)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(msg)

        def log_message(self, fmt, *args):
            sys.stderr.write(f"[pkg_server] {self.address_string()} - {fmt % args}\n")

    return RepoHandler


def main():
    ap = argparse.ArgumentParser(description="proshivkaOS package repository server")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--dir", default="repo")
    ap.add_argument("--pack", help="Pack a .c, .pbin or .elf file into .ppkg and exit")
    ap.add_argument("-o", "--output", help="Output .ppkg path for --pack")
    ap.add_argument("--name", help="Package name override for --pack")
    ap.add_argument("--version", default="1.0.0")
    ap.add_argument("--desc", default="")
    args = ap.parse_args()

    if args.pack:
        src = Path(args.pack)
        raw = src.read_bytes()
        if src.suffix == ".c":
            name, ver, desc = parse_c_meta(src, raw.decode("utf-8"))
            ptype = PPKG_TYPE_C
        elif src.suffix == ".elf":
            name = args.name or src.stem
            ver = args.version
            desc = args.desc or f"{name} x86_64 ELF application"
            ptype = PPKG_TYPE_ELF
        elif src.suffix == ".pbin":
            name = args.name or src.stem
            ver = args.version
            desc = args.desc or f"{name} bytecode application"
            ptype = PPKG_TYPE_PBIN
        else:
            ap.error("--pack accepts only .c, .pbin or .elf files")
        if args.name:
            name = args.name
        if args.desc:
            desc = args.desc
        out = Path(args.output or f"{name}.ppkg")
        try:
            packed = pack_ppkg(name, ver, desc, ptype, raw)
        except ValueError as exc:
            ap.error(str(exc))
        out.write_bytes(packed)
        print(f"packed {out} ({out.stat().st_size} bytes)")
        return

    repo_dir = Path(args.dir)
    pkgs = load_repo(repo_dir)
    print(f"pkg_server: serving {len(pkgs)} package(s) from '{repo_dir}' on http://{args.host}:{args.port}")
    for n, (v, d, raw) in sorted(pkgs.items()):
        print(f"  - {n} ({v}, {len(raw)} B): {d}")

    srv = http.server.HTTPServer((args.host, args.port), make_handler(repo_dir))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nstopped.")


if __name__ == "__main__":
    main()
