#!/usr/bin/env python3
"""tools/pos_send.py — передача файлов с хоста в эмулятор proshivkaOS.

Два режима:
  1. Запись в образ диска disk.img (офлайн, до запуска QEMU; работает для
     всех архитектур: x86, x86_64, arm64):
       python3 tools/pos_send.py disk disk.img hello.ppkg /tmp/hello.ppkg

  2. Передача в запущенный QEMU по TCP-serial или PTY (через команду `rx`):
       qemu-... -serial tcp::4444,server,nowait
       python3 tools/pos_send.py serial 127.0.0.1:4444 hello.ppkg /tmp/hello.ppkg
"""
import argparse
import os
import socket
import struct
import sys
import time
import zlib
from pathlib import Path

SECTOR = 512
PS_SB_MAGIC = 0x50534642
PS_SLOT_MAGIC = 0x544C5350
PS_VERSION = 2
MAX_ENTRIES = 128
MAX_FILE_SIZE = 4096
MAX_PATH_LEN = 96
CLUSTER_BYTES = 1024 * 1024
MAX_CLUSTERS = 64

DATA_SECTORS = MAX_FILE_SIZE // SECTOR
COPY_SECTORS = 1 + DATA_SECTORS
SLOT_SECTORS = 2 * COPY_SECTORS
F_USED = 1
H_MAP = 32 + MAX_PATH_LEN


def build_superblock() -> bytes:
    sb = bytearray(SECTOR)
    struct.pack_into(
        "<7I",
        sb,
        0,
        PS_SB_MAGIC,
        PS_VERSION,
        MAX_ENTRIES,
        MAX_FILE_SIZE,
        MAX_PATH_LEN,
        CLUSTER_BYTES,
        MAX_CLUSTERS,
    )
    crc = zlib.crc32(sb[:28]) & 0xFFFFFFFF
    struct.pack_into("<I", sb, 28, crc)
    return bytes(sb)


def slot_lba(idx: int, copy: int) -> int:
    return 1 + idx * SLOT_SECTORS + copy * COPY_SECTORS


def read_slot(img: bytearray, idx: int):
    best = None
    for copy in (0, 1):
        off = slot_lba(idx, copy) * SECTOR
        hdr = img[off : off + SECTOR]
        magic, seq, flags, size, crc, ncl, tcrc = struct.unpack_from("<7I", hdr, 0)
        if magic != PS_SLOT_MAGIC or size > MAX_FILE_SIZE or ncl != 0:
            continue
        win = img[off + SECTOR : off + SECTOR + size]
        tmp = bytearray(hdr)
        struct.pack_into("<I", tmp, 16, 0)
        calc = zlib.crc32(tmp[:H_MAP])
        calc = zlib.crc32(win, calc) & 0xFFFFFFFF
        if calc != crc:
            continue
        path = hdr[32 : 32 + MAX_PATH_LEN].split(b"\x00", 1)[0].decode("utf-8", "replace")
        if best is None or ((seq - best["seq"]) & 0xFFFFFFFF) < 0x80000000:
            best = {"seq": seq, "copy": copy, "flags": flags, "path": path, "size": size}
    return best


def write_slot(img: bytearray, idx: int, seq: int, copy: int, path: str, is_dir: bool, data: bytes):
    off = slot_lba(idx, copy) * SECTOR
    if not is_dir and len(data) > 0:
        padded = data + b"\x00" * ((SECTOR - (len(data) % SECTOR)) % SECTOR)
        img[off + SECTOR : off + SECTOR + len(padded)] = padded

    hdr = bytearray(SECTOR)
    flags = F_USED | (2 if is_dir else 0)
    size = 0 if is_dir else len(data)
    struct.pack_into("<7I", hdr, 0, PS_SLOT_MAGIC, seq, flags, size, 0, 0, 0)
    pb = path.encode("utf-8")[: MAX_PATH_LEN - 1]
    hdr[32 : 32 + len(pb)] = pb
    crc = zlib.crc32(hdr[:H_MAP])
    if size > 0:
        crc = zlib.crc32(data, crc)
    struct.pack_into("<I", hdr, 16, crc & 0xFFFFFFFF)
    img[off : off + SECTOR] = hdr


def ensure_norm_path(p: str) -> str:
    if not p.startswith("/"):
        p = "/" + p
    if len(p) > 1 and p.endswith("/"):
        p = p[:-1]
    return p


def send_disk(disk_path: Path, local_file: Path, ramfs_path: str):
    data = local_file.read_bytes()
    if len(data) > MAX_FILE_SIZE:
        raise SystemExit(f"pos_send: file too large for inline disk slot ({len(data)} > {MAX_FILE_SIZE} bytes); use serial mode")

    ramfs_path = ensure_norm_path(ramfs_path)
    img = bytearray(disk_path.read_bytes())
    if len(img) < (1 + MAX_ENTRIES * SLOT_SECTORS) * SECTOR:
        raise SystemExit("pos_send: disk.img is too small")

    if all(b == 0 for b in img[:SECTOR]):
        img[:SECTOR] = build_superblock()
    else:
        magic, ver, entries = struct.unpack_from("<3I", img, 0)
        if magic != PS_SB_MAGIC or ver != PS_VERSION or entries != MAX_ENTRIES:
            raise SystemExit("pos_send: incompatible disk.img superblock (run `make disk-reset`)")

    slots = [read_slot(img, i) for i in range(MAX_ENTRIES)]

    def find_or_alloc(target: str):
        for i, s in enumerate(slots):
            if s and (s["flags"] & F_USED) and s["path"] == target:
                return i, s["seq"] + 1, s["copy"] ^ 1
        for i, s in enumerate(slots):
            if s is None or not (s["flags"] & F_USED):
                seq = (s["seq"] + 1) if s else 1
                copy = (s["copy"] ^ 1) if s else 0
                return i, seq, copy
        raise SystemExit("pos_send: RamFS is full (128 entries)")

    # Ensure parent dirs + root exist
    parts = [p for p in ramfs_path.split("/") if p]
    cur = "/"
    idx, seq, copy = find_or_alloc("/")
    if not (slots[idx] and (slots[idx]["flags"] & F_USED)):
        write_slot(img, idx, seq, copy, "/", True, b"")
        slots[idx] = {"seq": seq, "copy": copy, "flags": F_USED | 2, "path": "/", "size": 0}
    for seg in parts[:-1]:
        cur = ("/" + seg) if cur == "/" else (cur + "/" + seg)
        idx, seq, copy = find_or_alloc(cur)
        if not (slots[idx] and (slots[idx]["flags"] & F_USED)):
            write_slot(img, idx, seq, copy, cur, True, b"")
            slots[idx] = {"seq": seq, "copy": copy, "flags": F_USED | 2, "path": cur, "size": 0}

    idx, seq, copy = find_or_alloc(ramfs_path)
    write_slot(img, idx, seq, copy, ramfs_path, False, data)
    disk_path.write_bytes(img)
    print(f"pos_send: wrote {len(data)} bytes -> {disk_path}:{ramfs_path} (slot {idx})")


def send_serial(target: str, local_file: Path, ramfs_path: str):
    data = local_file.read_bytes()
    ramfs_path = ensure_norm_path(ramfs_path)
    hex_str = data.hex()

    if ":" in target and not target.startswith("/"):
        host, port_s = target.rsplit(":", 1)
        sock = socket.create_connection((host, int(port_s)), timeout=10)
        def write_fn(b: bytes): sock.sendall(b)
        def read_fn() -> bytes: return sock.recv(4096)
        def close_fn(): sock.close()
    else:
        fd = os.open(target, os.O_RDWR | os.O_NOCTTY)
        def write_fn(b: bytes): os.write(fd, b)
        def read_fn() -> bytes: return os.read(fd, 4096)
        def close_fn(): os.close(fd)

    try:
        write_fn(f"rx {ramfs_path}\r".encode("utf-8"))
        buf = b""
        deadline = time.time() + 5.0
        while b"READY" not in buf and time.time() < deadline:
            buf += read_fn()
        if b"READY" not in buf:
            raise SystemExit("pos_send: timeout waiting for READY from shell `rx`")

        for i in range(0, len(hex_str), 64):
            write_fn((hex_str[i : i + 64] + "\n").encode("ascii"))
            time.sleep(0.002)
        write_fn(b".\n")

        buf = b""
        deadline = time.time() + 5.0
        while b"OK " not in buf and b"ERR" not in buf and time.time() < deadline:
            buf += read_fn()
        print(buf.decode("utf-8", "replace").strip())
    finally:
        close_fn()


def main():
    ap = argparse.ArgumentParser(description="Transfer files from host to proshivkaOS")
    sub = ap.add_subparsers(dest="mode", required=True)

    p_disk = sub.add_parser("disk", help="Write file directly into disk.img (BFSP v2)")
    p_disk.add_argument("disk_img", type=Path)
    p_disk.add_argument("local_file", type=Path)
    p_disk.add_argument("ramfs_path")

    p_ser = sub.add_parser("serial", help="Send file to running QEMU via `rx` command")
    p_ser.add_argument("target", help="host:port or /dev/tty... / PTY path")
    p_ser.add_argument("local_file", type=Path)
    p_ser.add_argument("ramfs_path")

    args = ap.parse_args()
    if args.mode == "disk":
        send_disk(args.disk_img, args.local_file, args.ramfs_path)
    else:
        send_serial(args.target, args.local_file, args.ramfs_path)


if __name__ == "__main__":
    main()
