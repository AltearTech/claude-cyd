"""Tests for the board installer's offline parts (no board, no esptool run).
Run: python -m unittest test_buddy_setup"""
import hashlib
import json
import os
import shutil
import socket
import struct
import tempfile
import threading
import unittest
import zlib
from unittest import mock

import buddy_setup as bs

crc = lambda b: zlib.crc32(bytes(b), 0xFFFFFFFF) & 0xFFFFFFFF


class TestNvs(unittest.TestCase):
    def test_token_partition_passes_nvs_crcs(self):
        img = bs.build_nvs("0123456789abcdef")
        self.assertEqual(len(img), 5 * 4096)
        page = img[:4096]
        self.assertEqual(struct.unpack("<I", page[0:4])[0], 0xFFFFFFFE)  # active
        self.assertEqual(page[8], 0xFE)                                   # format v2
        self.assertEqual(crc(page[4:28]), struct.unpack("<I", page[28:32])[0])
        keys = []
        for i in (0, 1, 3):  # entry 2 is the blob's data
            e = page[64 + 32 * i:96 + 32 * i]
            self.assertEqual(crc(e[0:4] + e[8:32]), struct.unpack("<I", e[4:8])[0])
            keys.append((e[0], e[1], e[8:24].split(b"\0")[0]))
        self.assertEqual(keys, [(0, 0x01, b"buddy"), (1, 0x42, b"token"), (1, 0x48, b"token")])
        blob = page[64 + 32:96 + 32]
        self.assertEqual(crc(b"0123456789abcdef"), struct.unpack("<I", blob[28:32])[0])
        self.assertEqual(page[128:144], b"0123456789abcdef")
        self.assertEqual(page[32], 0xAA)  # four entries marked written
        self.assertEqual(set(img[4096:]), {0xFF})

    def test_orientation_is_an_i32_entry(self):
        page = bs.build_nvs("0123456789abcdef", bs.PORTRAIT)[:4096]
        e = page[64 + 32 * 4:96 + 32 * 4]
        self.assertEqual((e[0], e[1], e[2], e[8:24].split(b"\0")[0]), (1, 0x14, 1, b"rot"))
        self.assertEqual(struct.unpack("<i", e[24:28])[0], 0)
        self.assertEqual(crc(e[0:4] + e[8:32]), struct.unpack("<I", e[4:8])[0])
        self.assertEqual((page[32], page[33]), (0xAA, 0xFE))  # five entries written
        landscape = bs.build_nvs("0123456789abcdef", bs.LANDSCAPE)[:4096]
        self.assertEqual(struct.unpack("<i", landscape[64 + 128 + 24:64 + 128 + 28])[0], 1)
        with self.assertRaises(ValueError):
            bs.build_nvs("0123456789abcdef", 4)
        upside = bs.build_nvs("0123456789abcdef", 3)[:4096]  # deitada, de ponta-cabeça
        self.assertEqual(struct.unpack("<i", upside[64 + 128 + 24:64 + 128 + 28])[0], 3)

    def test_token_must_be_16_chars(self):
        with self.assertRaises(ValueError):
            bs.build_nvs("curto")
        self.assertEqual(len(bs.new_token()), 16)


class TestVersions(unittest.TestCase):
    def test_compare(self):
        self.assertTrue(bs.is_older(None, "1.0.0"))       # firmware from before versions
        self.assertTrue(bs.is_older("1.0.9", "1.0.10"))   # numbers, not text
        self.assertFalse(bs.is_older("1.0.0", "1.0.0"))
        self.assertFalse(bs.is_older("2.0", "1.9.9"))
        self.assertFalse(bs.is_older("1.0.0", None))      # nothing bundled: no offer

    def test_bundled_version_reads_the_manifest(self):
        import json
        import os
        import tempfile
        d = tempfile.mkdtemp()
        with mock.patch.object(bs, "MANIFEST", os.path.join(d, "manifest.json")):
            self.assertIsNone(bs.bundled_version())
            with open(bs.MANIFEST, "w", encoding="utf-8") as f:
                json.dump({"version": "1.2.3"}, f)
            self.assertEqual(bs.bundled_version(), "1.2.3")


class FakeBoard(threading.Thread):
    """The board's WiFi update server (src/net/ota.cpp) on localhost: it
    already holds `same`, takes the rest, checks token and MD5."""

    def __init__(self, token, same=()):
        super().__init__(daemon=True)
        self.srv = socket.socket()
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(1)
        self.port, self.token, self.same, self.got = self.srv.getsockname()[1], token, same, {}

    def run(self):
        c, _ = self.srv.accept()
        f = c.makefile("rwb")
        for line in f:
            h = json.loads(line)
            if h["tok"] != self.token:
                f.write(b"err token\n")
                break
            if h["part"] in self.same:
                f.write(b"same\n")
                f.flush()
                continue
            f.write(b"go\n")
            f.flush()
            data = f.read(h["size"])
            self.got[h["part"]] = data
            f.write(b"ok\n" if hashlib.md5(data).hexdigest() == h["md5"] else b"err md5\n")
            f.flush()
        f.close()
        c.close()
        self.srv.close()


class TestWifiUpdate(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        for _, name, _ in bs.OTA_PARTS:
            with open(os.path.join(self.dir, name), "wb") as f:
                f.write(os.urandom(10000))
        p = mock.patch.object(bs, "FW_DIR", self.dir)
        p.start()
        self.addCleanup(p.stop)

    def board(self, **kw):
        b = FakeBoard("0123456789abcdef", **kw)
        b.start()
        p = mock.patch.object(bs, "OTA_PORT", b.port)
        p.start()
        self.addCleanup(p.stop)
        return b

    def test_sends_only_what_the_board_lacks(self):
        b = self.board(same=("fs",))
        self.assertEqual(bs.wifi_update("127.0.0.1", "0123456789abcdef"), 1)
        with open(os.path.join(self.dir, "firmware.bin"), "rb") as f:
            self.assertEqual(b.got, {"app": f.read()})

    def test_a_wrong_token_is_refused(self):
        self.board()
        with self.assertRaises(bs.SetupError):
            bs.wifi_update("127.0.0.1", "ffffffffffffffff")

    def test_regions_match_the_partition_table(self):
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        with open(os.path.join(root, "partitions.csv"), encoding="utf-8") as f:
            rows = [[c.strip() for c in l.split(",")] for l in f if l.strip() and l[0] != "#"]
        at = {r[0]: int(r[3], 16) for r in rows}
        addr = {n: a for n, a, _ in bs.REGIONS}
        self.assertEqual((addr[bs.NVS], addr[bs.OTADATA], addr["firmware.bin"],
                          addr["littlefs.bin"]),
                         (at["nvs"], at["otadata"], at["app0"], at["littlefs"]))


class TestBoards(unittest.TestCase):
    def test_only_cyd_usb_chips_are_listed(self):
        P = lambda dev, vid, desc: mock.Mock(device=dev, vid=vid, description=desc)
        ports = [P("COM14", 0x1A86, "USB-SERIAL CH340"), P("COM5", None, "Bluetooth"),
                 P("COM9", 0x2341, "Arduino")]
        with mock.patch("serial.tools.list_ports.comports", return_value=ports):
            self.assertEqual(bs.find_boards(), [("COM14", "USB-SERIAL CH340")])

    def test_mac_and_progress_parsing(self):
        self.assertEqual(bs._mac("Chip is ESP32\nMAC: 20:9b:a9:93:c5:54\n"), "20:9b:a9:93:c5:54")
        self.assertIsNone(bs._mac("A fatal error occurred"))


if __name__ == "__main__":
    unittest.main()
