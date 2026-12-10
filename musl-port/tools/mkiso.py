#!/usr/bin/env python3
"""tools/mkiso.py — собрать UEFI-загрузочный ISO9660 без внешних утилит.

На вход даётся каталог ESP (EFI/BOOT/BOOTX64.EFI, boot/limine/limine.conf,
boot/kernel.elf) и путь к выходному ISO. Инструмент:

  1. строит компактный образ FAT16 из содержимого ESP;
  2. оборачивает его в ISO9660 с записью El Torito (platform = EFI 0xEF)
     для CD/DVD и разделом MBR типа ESP для записи того же образа на USB.

Требуется x86_64 UEFI с отключённым Secure Boot (загрузчик не подписан).
Совместимость с конкретной прошивкой ПК требует проверки на этом ПК.

Внешних зависимостей нет — только стандартная библиотека Python 3, поэтому
образ собирается и на macOS, и на Linux без доустановки пакетов.

Использование:
    python3 tools/mkiso.py <esp_dir> <out.iso>
"""

import os
import sys

SECTOR = 512
FAT_SIZE = 8 * 1024 * 1024   # 8 MiB — с запасом под ядро и BOOTX64.EFI
ISO_SECTOR = 2048

# Абсолютные номера секторов ISO под служебные структуры
LBA_PVD        = 16
LBA_BOOTREC    = 17
LBA_TERM       = 18
LBA_PATH_L     = 19
LBA_PATH_M     = 20
LBA_ROOTDIR    = 21
LBA_BOOTCAT    = 22
LBA_FAT_IMAGE  = 23


def _short_name(name):
    base, sep, ext = name.upper().rpartition('.')
    if not sep:
        base, ext = ext, ''
    valid = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'()-@^_`{}~"
    if (1 <= len(base) <= 8 and len(ext) <= 3
            and all(c in valid for c in base + ext)):
        return (base.ljust(8) + ext.ljust(3)).encode('ascii')
    return None


def _lfn(name, short):
    encoded = name.encode('utf-16le')
    if not encoded or len(encoded) > 510 or name.endswith((' ', '.')):
        raise ValueError('Invalid FAT filename: ' + name)
    if any(c in name for c in '\\/:*?"<>|') or any(ord(c) < 32 for c in name):
        raise ValueError('Invalid FAT filename: ' + name)
    checksum = 0
    for c in short:
        checksum = (((checksum & 1) << 7) + (checksum >> 1) + c) & 0xff
    count = (len(encoded) + 25) // 26
    encoded = (encoded + b'\x00\x00').ljust(count * 26, b'\xff')[:count * 26]
    body = bytearray()
    for seq in range(count, 0, -1):
        entry = bytearray(32)
        entry[0] = seq | (0x40 if seq == count else 0)
        entry[11] = 0x0f
        entry[13] = checksum
        chunk = encoded[(seq - 1) * 26:seq * 26]
        entry[1:11], entry[14:26], entry[28:32] = chunk[:10], chunk[10:22], chunk[22:]
        body += entry
    return body


def _names(items):
    # Reserve direct 8.3 names before allocating collision-free ~n aliases.
    used = set()
    folded = set()
    for name in items:
        if name.casefold() in folded:
            raise ValueError('Duplicate FAT filename: ' + name)
        folded.add(name.casefold())
        short = _short_name(name)
        if short:
            used.add(short)
    result = []
    for name in items:
        short = _short_name(name)
        if short is None:
            base, sep, ext = name.rpartition('.')
            if not sep:
                base, ext = ext, ''
            clean = lambda s: ''.join(c for c in s.upper() if c in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_')
            base, ext = clean(base) or '_', clean(ext)[:3]
            for n in range(1, 1000000):
                tail = '~' + str(n)
                candidate = (base[:8 - len(tail)] + tail).ljust(8) + ext.ljust(3)
                short = candidate.encode('ascii')
                if short not in used:
                    used.add(short)
                    break
            else:
                raise ValueError('Too many FAT aliases')
        readable = short[:8].decode().rstrip() + ('.' + short[8:].decode().rstrip() if short[8:].strip() else '')
        result.append((name, short, _lfn(name, short) if name != readable else b''))
    return result


def _dirent(name, ext, attr, cluster, size):
    b = bytearray(32)
    b[0:8] = name
    b[8:11] = ext
    b[11] = attr
    b[20:22] = (0).to_bytes(2, 'little')          # high cluster (FAT16 -> 0)
    b[26:28] = (cluster & 0xFFFF).to_bytes(2, 'little')
    b[28:32] = (size & 0xFFFFFFFF).to_bytes(4, 'little')
    return bytes(b)


def _calc_fat_size(esp_dir):
    total_bytes = 0
    for root, dirs, files in os.walk(esp_dir):
        total_bytes += (len(dirs) + len(files) + 2) * 128
        for name in files:
            sz = os.path.getsize(os.path.join(root, name))
            total_bytes += ((sz + 2047) // 2048) * 2048
    need = total_bytes + 2 * 1024 * 1024
    mb = (need + 1024 * 1024 - 1) // (1024 * 1024)
    if mb < 8:
        mb = 8
    if mb > 31:
        raise ValueError('ESP contents too large for 16-bit El Torito FAT16 image (>31 MiB)')
    return mb * 1024 * 1024


class FatBuilder:
    def __init__(self, esp_dir):
        self.esp = esp_dir
        fat_bytes = _calc_fat_size(esp_dir)
        self.img = bytearray(fat_bytes)
        self.total_sectors = fat_bytes // SECTOR
        self.spc = 2 if self.total_sectors > 32768 else 1
        self.reserved = 1
        self.num_fats = 2
        self.root_entries = 512
        self.root_dir_sectors = self.root_entries * 32 // SECTOR
        self._compute_geometry()
        self.fat = [0] * (self.max_clusters + 2)
        self.fat[0] = 0xFFF8
        self.fat[1] = 0xFFFF
        self.next_cluster = 2

    def _compute_geometry(self):
        fat_size = 1
        while True:
            data_sectors = self.total_sectors - (
                self.reserved + self.num_fats * fat_size + self.root_dir_sectors)
            clusters = data_sectors // self.spc
            need = ((clusters + 2) * 2 + SECTOR - 1) // SECTOR
            if need <= fat_size:
                break
            fat_size = need
        self.fat_size = fat_size
        self.data_start_sector = (self.reserved + self.num_fats * fat_size
                                  + self.root_dir_sectors)
        self.max_clusters = (self.total_sectors - self.data_start_sector) // self.spc

    def _cluster_bytes(self):
        return SECTOR * self.spc

    def _cluster_offset(self, cluster):
        return (self.data_start_sector + (cluster - 2) * self.spc) * SECTOR

    def _alloc(self, nbytes):
        cb = self._cluster_bytes()
        n = max(1, (nbytes + cb - 1) // cb)
        start = self.next_cluster
        if start + n > self.max_clusters + 2:
            raise ValueError('ESP contents exceed FAT16 image capacity')
        for i in range(n):
            cl = start + i
            self.fat[cl] = (cl + 1) if i < n - 1 else 0xFFFF
        self.next_cluster += n
        return start

    def _write_clusters(self, start, data):
        cb = self._cluster_bytes()
        for i in range((len(data) + cb - 1) // cb):
            chunk = data[i * cb:(i + 1) * cb]
            off = self._cluster_offset(start + i)
            self.img[off:off + len(chunk)] = chunk

    def _children(self, path, names, cluster):
        body = bytearray()
        for item, short, lfn in names:
            full = os.path.join(path, item)
            if os.path.islink(full):
                raise ValueError('Symlinks are not supported: ' + full)
            if os.path.isdir(full):
                cl = self._emit_dir(full, cluster)
                attr, size = 0x10, 0
            elif os.path.isfile(full):
                size = os.path.getsize(full)
                cl = self._alloc(size) if size else 0
                with open(full, 'rb') as f:
                    data = f.read()
                if len(data) != size:
                    raise ValueError('File changed while reading: ' + full)
                self._write_clusters(cl, data)
                attr = 0x20
            else:
                raise ValueError('Not a regular file or directory: ' + full)
            body += lfn + _dirent(short[:8], short[8:], attr, cl, size)
        return body

    def _emit_dir(self, path, parent_cluster):
        """Аллоцирует каталог с учётом LFN; родитель корня — кластер 0."""
        names = _names(sorted(os.listdir(path)))
        need_bytes = 64 + sum(32 + len(lfn) for _, _, lfn in names)
        cluster = self._alloc(need_bytes)
        body = bytearray()
        body += _dirent(b'.       ', b'   ', 0x10, cluster, 0)
        body += _dirent(b'..      ', b'   ', 0x10, parent_cluster, 0)
        body += self._children(path, names, cluster)
        self._write_clusters(cluster, body)
        return cluster

    def build(self):
        names = _names(sorted(os.listdir(self.esp)))
        if sum(32 + len(lfn) for _, _, lfn in names) > self.root_entries * 32:
            raise ValueError('FAT16 root directory is full')
        root_entries = self._children(self.esp, names, 0)

        # Boot sector
        bs = bytearray(SECTOR)
        bs[0:3] = b'\xEB\x3C\x90'
        bs[3:11] = b'MSDOS5.0'
        bs[11:13] = SECTOR.to_bytes(2, 'little')
        bs[13] = self.spc
        bs[14:16] = self.reserved.to_bytes(2, 'little')
        bs[16] = self.num_fats
        bs[17:19] = self.root_entries.to_bytes(2, 'little')
        bs[19:21] = (self.total_sectors if self.total_sectors < 0x10000 else 0).to_bytes(2, 'little')
        bs[21] = 0xF8
        bs[22:24] = self.fat_size.to_bytes(2, 'little')
        bs[24:26] = (32).to_bytes(2, 'little')
        bs[26:28] = (64).to_bytes(2, 'little')
        bs[32:36] = self.total_sectors.to_bytes(4, 'little')
        bs[36] = 0x80
        bs[38] = 0x29
        bs[39:43] = (0x12345678).to_bytes(4, 'little')
        bs[43:54] = b'NO NAME    '
        bs[54:62] = b'FAT16   '
        bs[510:512] = b'\x55\xAA'
        self.img[0:SECTOR] = bs

        # FAT tables
        fat_bytes = bytearray(len(self.fat) * 2)
        for i, v in enumerate(self.fat):
            fat_bytes[i * 2:i * 2 + 2] = (v & 0xFFFF).to_bytes(2, 'little')
        o1 = self.reserved * SECTOR
        self.img[o1:o1 + len(fat_bytes)] = fat_bytes
        o2 = (self.reserved + self.fat_size) * SECTOR
        self.img[o2:o2 + len(fat_bytes)] = fat_bytes

        # Root directory region
        o3 = (self.reserved + self.num_fats * self.fat_size) * SECTOR
        self.img[o3:o3 + len(root_entries)] = root_entries

        return bytes(self.img)


def build_fat(esp_dir):
    fb = FatBuilder(esp_dir)
    return fb.build(), fb


def _both16(v):
    return v.to_bytes(2, 'little') + v.to_bytes(2, 'big')


def _both32(v):
    return v.to_bytes(4, 'little') + v.to_bytes(4, 'big')


def _dir_record(lba, size, ident):
    """Запись каталога ISO9660 (34 байта); ident 0 = ".", 1 = ".."."""
    rec = bytearray(34)
    rec[0] = 34
    rec[2:10] = _both32(lba)
    rec[10:18] = _both32(size)
    rec[18:25] = bytes([126, 1, 1, 0, 0, 0, 0])    # 2026-01-01 00:00:00 UTC
    rec[25] = 0x02                                  # каталог
    rec[28:32] = _both16(1)
    rec[32] = 1
    rec[33] = ident
    return rec


def build_iso(fat_image):
    sector_count = len(fat_image) // SECTOR
    if len(fat_image) % SECTOR or not 1 <= sector_count <= 0xffff:
        raise ValueError('FAT image must fit the 16-bit El Torito sector count')
    total = LBA_FAT_IMAGE + (len(fat_image) + ISO_SECTOR - 1) // ISO_SECTOR
    img = bytearray(total * ISO_SECTOR)
    # MBR ESP points at exactly the same FAT image used by El Torito.
    part = bytearray(16)
    part[1:4] = part[5:8] = b'\xfe\xff\xff'
    part[4] = 0xef
    part[8:12] = (LBA_FAT_IMAGE * ISO_SECTOR // SECTOR).to_bytes(4, 'little')
    part[12:16] = sector_count.to_bytes(4, 'little')
    img[446:462] = part
    img[510:512] = b'\x55\xaa'

    def put(lba, data):
        off = lba * ISO_SECTOR
        img[off:off + len(data)] = data

    # PVD
    pvd = bytearray(ISO_SECTOR)
    pvd[0] = 1
    pvd[1:6] = b'CD001'
    pvd[6] = 1
    pvd[8:40] = b' ' * 32
    pvd[40:72] = b'PROSHIVKAOS'.ljust(32)
    pvd[80:88] = _both32(total)
    pvd[120:124] = _both16(1)
    pvd[124:128] = _both16(1)
    pvd[128:132] = _both16(ISO_SECTOR)
    pvd[132:140] = _both32(10)
    pvd[140:144] = LBA_PATH_L.to_bytes(4, 'little')
    pvd[148:152] = LBA_PATH_M.to_bytes(4, 'big')

    root = _dir_record(LBA_ROOTDIR, ISO_SECTOR, 0)
    pvd[156:190] = root
    pvd[190:813] = b' ' * 623
    for offset in (813, 830, 847, 864):
        pvd[offset:offset + 17] = b'0' * 16 + b'\x00'
    pvd[881] = 1
    put(LBA_PVD, bytes(pvd))

    # Boot Record (El Torito)
    brd = bytearray(ISO_SECTOR)
    brd[0] = 0
    brd[1:6] = b'CD001'
    brd[6] = 1
    brd[7:39] = b'EL TORITO SPECIFICATION'.ljust(32)
    brd[71:75] = LBA_BOOTCAT.to_bytes(4, 'little')
    put(LBA_BOOTREC, bytes(brd))

    # Terminator
    term = bytearray(ISO_SECTOR)
    term[0] = 255
    term[1:6] = b'CD001'
    term[6] = 1
    put(LBA_TERM, bytes(term))

    # Path tables
    for lba, big in ((LBA_PATH_L, False), (LBA_PATH_M, True)):
        rec = bytearray()
        rec += bytes([1, 0])
        rec += LBA_ROOTDIR.to_bytes(4, 'big' if big else 'little')
        rec += (1).to_bytes(2, 'big' if big else 'little')
        rec += b'\x00\x00'
        sec = bytearray(ISO_SECTOR)
        sec[0:len(rec)] = rec
        put(lba, bytes(sec))

    # Root directory (только "." и "..")
    rootdir = bytearray(ISO_SECTOR)
    dot = _dir_record(LBA_ROOTDIR, ISO_SECTOR, 0)
    dotdot = _dir_record(LBA_ROOTDIR, ISO_SECTOR, 1)
    rootdir[0:34] = dot
    rootdir[34:68] = dotdot
    put(LBA_ROOTDIR, bytes(rootdir))

    # El Torito Boot Catalog
    cat = bytearray(ISO_SECTOR)
    val = bytearray(32)
    val[0] = 0x01
    val[1] = 0xEF                       # platform = EFI
    val[4:28] = b'proshivkaOS'.ljust(24, b'\x00')
    val[30] = 0x55                      # ключ 0x55AA должен стоять ДО подсчёта
    val[31] = 0xAA                      # контрольной суммы: она берётся по всем 16 словам
    s = sum(int.from_bytes(val[i:i + 2], 'little') for i in range(0, 32, 2))
    val[28:30] = ((-s) & 0xFFFF).to_bytes(2, 'little')
    cat[0:32] = val

    ent = bytearray(32)
    ent[0] = 0x88                       # bootable
    ent[1] = 0x00                       # no emulation
    ent[2:4] = (0).to_bytes(2, 'little')
    sector_count = min((len(fat_image) + SECTOR - 1) // SECTOR, 0xFFFF)
    ent[6:8] = sector_count.to_bytes(2, 'little')
    ent[8:12] = LBA_FAT_IMAGE.to_bytes(4, 'little')
    cat[32:64] = ent
    put(LBA_BOOTCAT, bytes(cat))

    # FAT image
    off = LBA_FAT_IMAGE * ISO_SECTOR
    img[off:off + len(fat_image)] = fat_image

    return bytes(img)


def main():
    if len(sys.argv) != 3:
        sys.stderr.write("usage: mkiso.py <esp_dir> <out.iso>\n")
        return 1
    esp_dir, out_iso = sys.argv[1], sys.argv[2]

    fat_image, fb = build_fat(esp_dir)
    iso = build_iso(fat_image)
    with open(out_iso, 'wb') as f:
        f.write(iso)
    sys.stdout.write("ISO: %s (%d байт); FAT16 %d МиБ, занято %d кластеров\n"
                     % (out_iso, len(iso), FAT_SIZE // (1024 * 1024),
                        fb.next_cluster - 2))
    return 0


if __name__ == '__main__':
    sys.exit(main())
