#!/usr/bin/env python3
"""Format-level regression tests; run with python3 -m unittest discover -s tools -p 'mkiso_test.py'."""

import importlib.util
from pathlib import Path
import tempfile
import unittest


_spec = importlib.util.spec_from_file_location("mkiso", Path(__file__).with_name("mkiso.py"))
mkiso = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(mkiso)


def uint(data, offset, size=2, endian="little"):
    return int.from_bytes(data[offset:offset + size], endian)


class Fat16:
    """Read only on-disk BPB, FAT chains and directory entries, not builder state."""

    def __init__(self, image):
        self.image = image
        self.sector = uint(image, 11)
        self.cluster_size = self.sector * image[13]
        reserved = uint(image, 14)
        fat_size = uint(image, 22) * self.sector
        self.fats = [image[(reserved * self.sector + i * fat_size):
                           (reserved * self.sector + (i + 1) * fat_size)]
                     for i in range(image[16])]
        self.root_offset = reserved * self.sector + image[16] * fat_size
        self.root_size = uint(image, 17) * 32
        self.data_offset = self.root_offset + (
            (self.root_size + self.sector - 1) // self.sector) * self.sector
        self.cluster_count = (len(image) - self.data_offset) // self.cluster_size

    def chain(self, first):
        result, seen = [], set()
        while first < 0xFFF8:
            assert 2 <= first < self.cluster_count + 2, "invalid FAT cluster"
            assert first not in seen, "FAT cycle"
            seen.add(first)
            result.append(first)
            first = uint(self.fats[0], first * 2)
        return result

    def contents(self, first):
        return b"".join(self.image[self.data_offset + (cl - 2) * self.cluster_size:
                                   self.data_offset + (cl - 1) * self.cluster_size]
                        for cl in self.chain(first))

    def directory(self, first=0):
        data = (self.contents(first) if first else
                self.image[self.root_offset:self.root_offset + self.root_size])
        entries, pending = [], []
        for pos in range(0, len(data), 32):
            entry = data[pos:pos + 32]
            if entry[0] == 0:
                assert not pending, "orphan LFN"
                break
            if entry[0] == 0xE5:
                assert not pending, "LFN before deleted entry"
                continue
            if entry[11] == 0x0F:
                pending.append(entry)
                continue
            short = entry[:11]
            name = short[:8].decode("ascii").rstrip()
            ext = short[8:].decode("ascii").rstrip()
            if entry[12] & 0x08:
                name = name.lower()
            if entry[12] & 0x10:
                ext = ext.lower()
            if ext:
                name += "." + ext
            if pending:
                count = len(pending)
                checksum = 0
                for byte in short:
                    checksum = (((checksum & 1) << 7) + (checksum >> 1) + byte) & 255
                for index, lfn in enumerate(pending):
                    assert lfn[0] == (count - index) | (0x40 if index == 0 else 0), "LFN ordinal"
                    assert lfn[12] == 0 and uint(lfn, 26) == 0, "LFN reserved fields"
                    assert lfn[13] == checksum, "LFN checksum"
                raw = b"".join(lfn[1:11] + lfn[14:26] + lfn[28:32]
                               for lfn in reversed(pending))
                units = [raw[i:i + 2] for i in range(0, len(raw), 2)]
                if b"\x00\x00" in units:
                    end = units.index(b"\x00\x00")
                    assert all(u == b"\xff\xff" for u in units[end + 1:]), "LFN padding"
                    units = units[:end]
                name = b"".join(units).decode("utf-16le")
                pending = []
            if not entry[11] & 8:  # Skip volume labels.
                entries.append((name, short, entry[11], uint(entry, 26), uint(entry, 28, 4)))
        assert not pending, "unterminated LFN sequence"
        assert len({e[0] for e in entries}) == len(entries), "duplicate names"
        assert len({e[1] for e in entries}) == len(entries), "duplicate short aliases"
        return {e[0]: e for e in entries}


class MkisoTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.esp = Path(self.temp.name)

    def put(self, name, data=b""):
        path = self.esp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def fat(self):
        result = mkiso.build_fat(self.esp)
        self.assertIsInstance(result, tuple)
        self.assertEqual(len(result), 2)
        image, builder = result
        self.assertIsInstance(image, bytes)
        self.assertIsNotNone(builder)
        self.assertEqual(len(image), 8 * 1024 * 1024)
        return image, Fat16(image)

    def test_constants_and_fat_geometry(self):
        for name, expected in {"SECTOR": 512, "FAT_SIZE": 8 * 1024 * 1024,
                               "ISO_SECTOR": 2048, "LBA_PVD": 16, "LBA_BOOTREC": 17,
                               "LBA_TERM": 18, "LBA_PATH_L": 19, "LBA_PATH_M": 20,
                               "LBA_ROOTDIR": 21, "LBA_BOOTCAT": 22,
                               "LBA_FAT_IMAGE": 23}.items():
            with self.subTest(constant=name):
                self.assertEqual(getattr(mkiso, name), expected)
        image, fat = self.fat()
        self.assertEqual(image[510:512], b"\x55\xaa")
        self.assertEqual(fat.sector, 512)
        self.assertGreater(fat.cluster_size, 0)
        self.assertTrue(4085 <= fat.cluster_count < 65525)
        self.assertEqual(len(fat.fats), 2)
        self.assertEqual(fat.fats[0], fat.fats[1])
        total = uint(image, 19) or uint(image, 32, 4)
        self.assertEqual(total * fat.sector, len(image))
        self.assertEqual(uint(fat.fats[0], 0) & 0xFFF8, 0xFFF8)
        self.assertGreaterEqual(uint(fat.fats[0], 2), 0xFFF8)

    def test_limine_exact_name_contents_and_parent_links(self):
        config = b"timeout: 0\n/proshivkaOS\nprotocol: limine\nkernel_path: boot():/boot/kernel.elf\n"
        kernel = bytes(range(256)) * 9
        self.put("boot/limine/limine.conf", config)
        self.put("boot/kernel.elf", kernel)
        self.put("EFI/BOOT/BOOTX64.EFI", b"MZ" + b"efi" * 300)
        _, fat = self.fat()
        root = fat.directory()
        boot = root["boot"]
        self.assertTrue(boot[2] & 0x10)
        entries = fat.directory(boot[3])
        self.assertEqual(entries["."][3], boot[3])
        self.assertEqual(entries[".."][3], 0)
        limine = fat.directory(entries["limine"][3])
        self.assertEqual(limine[".."][3], boot[3])
        conf = limine["limine.conf"]
        self.assertEqual(conf[4], len(config))
        self.assertEqual(fat.contents(conf[3])[:conf[4]], config)
        entry = entries["kernel.elf"]
        self.assertGreater(len(fat.chain(entry[3])), 1)
        self.assertEqual(fat.contents(entry[3])[:entry[4]], kernel)
        efi = fat.directory(fat.directory(root["EFI"][3])["BOOT"][3])["BOOTX64.EFI"]
        self.assertEqual(fat.contents(efi[3])[:efi[4]], b"MZ" + b"efi" * 300)

    def test_colliding_long_names_and_multicluster_directory(self):
        files = {f"collision-long-file-{i:03d}.txt": f"payload-{i}".encode()
                 for i in range(80)}
        files["unicode-имя-😀.txt"] = b"utf16"
        files["exactly13name!"] = b"thirteen"
        for name, data in files.items():
            self.put("many/" + name, data)
        _, fat = self.fat()
        root = fat.directory()
        directory = root["many"]
        self.assertGreater(len(fat.chain(directory[3])), 1)
        entries = fat.directory(directory[3])
        self.assertEqual(set(entries), set(files) | {".", ".."})
        for name, data in files.items():
            with self.subTest(name=name):
                entry = entries[name]
                self.assertEqual(entry[4], len(data))
                self.assertEqual(fat.contents(entry[3])[:entry[4]], data)

    def test_fat_overflow_is_value_error(self):
        self.put("too-big.bin", b"x" * (8 * 1024 * 1024))
        with self.assertRaises(ValueError):
            mkiso.build_fat(self.esp)

    def test_root_overflow_is_value_error(self):
        # 513 short names exceed the 512-entry root without large data files.
        for i in range(513):
            self.put(f"F{i:07d}.BIN")
        with self.assertRaises(ValueError):
            mkiso.build_fat(self.esp)

    def iso(self):
        # Treat the FAT payload as opaque here so FAT failures cannot mask ISO errors.
        fat = bytes(range(256)) * (8 * 1024 * 1024 // 256)
        iso = mkiso.build_iso(fat)
        self.assertIsInstance(iso, bytes)
        self.assertEqual(len(iso), 23 * 2048 + len(fat))
        return iso, fat

    def both(self, data, offset, size, expected):
        self.assertEqual(uint(data, offset, size), expected)
        self.assertEqual(uint(data, offset + size, size, "big"), expected)

    def test_iso9660_descriptors_and_paths(self):
        iso, _ = self.iso()
        pvd = iso[16 * 2048:17 * 2048]
        self.assertEqual(pvd[:7], b"\x01CD001\x01")
        self.both(pvd, 80, 4, len(iso) // 2048)
        self.both(pvd, 120, 2, 1)
        self.both(pvd, 124, 2, 1)
        self.both(pvd, 128, 2, 2048)
        self.both(pvd, 132, 4, 10)
        self.assertEqual(uint(pvd, 140, 4), 19)
        self.assertEqual(uint(pvd, 148, 4, "big"), 20)
        self.assertEqual(pvd[881], 1)
        root = pvd[156:190]
        self.assertEqual(root[0], 34)
        self.both(root, 2, 4, 21)
        self.both(root, 10, 4, 2048)
        self.assertEqual(root[25], 2)
        self.both(root, 28, 2, 1)
        self.assertEqual(root[32:34], b"\x01\x00")
        for lba, endian in ((19, "little"), (20, "big")):
            path = iso[lba * 2048:lba * 2048 + 10]
            self.assertEqual(path[:2], b"\x01\x00")
            self.assertEqual(uint(path, 2, 4, endian), 21)
            self.assertEqual(uint(path, 6, 2, endian), 1)
            self.assertEqual(path[8:], b"\x00\x00")
        directory = iso[21 * 2048:22 * 2048]
        self.assertEqual(directory[:34], root)
        self.assertEqual(directory[34:67], root[:33])
        self.assertEqual(directory[67], 1)
        self.assertEqual(iso[18 * 2048:18 * 2048 + 7], b"\xffCD001\x01")

    def test_el_torito_catalog_and_embedded_fat(self):
        iso, fat = self.iso()
        boot = iso[17 * 2048:18 * 2048]
        self.assertEqual(boot[:7], b"\x00CD001\x01")
        self.assertEqual(boot[7:39].rstrip(b" \x00"), b"EL TORITO SPECIFICATION")
        self.assertEqual(uint(boot, 71, 4), 22)
        catalog = iso[22 * 2048:23 * 2048]
        self.assertEqual(catalog[:2], b"\x01\xef")
        self.assertEqual(catalog[30:32], b"\x55\xaa")
        # El Torito validation entry is 32 BYTES (16 little-endian words).
        self.assertEqual(sum(uint(catalog, i) for i in range(0, 32, 2)) & 0xFFFF, 0)
        entry = catalog[32:64]
        self.assertEqual(entry[:2], b"\x88\x00")
        self.assertEqual(uint(entry, 6), len(fat) // 512)
        self.assertEqual(uint(entry, 8, 4), 23)
        offset = uint(entry, 8, 4) * 2048
        self.assertEqual(iso[offset:offset + len(fat)], fat)

    def test_hybrid_mbr_partition(self):
        iso, fat = self.iso()
        self.assertEqual(iso[510:512], b"\x55\xaa")
        partition = iso[446:462]
        self.assertEqual(partition[4], 0xEF)
        self.assertEqual(uint(partition, 8, 4), 23 * 4)
        self.assertEqual(uint(partition, 12, 4), len(fat) // 512)
        start = uint(partition, 8, 4) * 512
        self.assertEqual(iso[start:start + len(fat)], fat)


if __name__ == "__main__":
    unittest.main()
