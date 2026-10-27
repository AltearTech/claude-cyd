"""Tests for the PC installer's helpers (nothing is installed).
Run: python -m unittest test_install_pc"""
import json
import os
import shutil
import tempfile
import unittest
from unittest import mock

import install_pc as ip


class TestInstallPc(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.src, self.dst = os.path.join(self.dir, "src"), os.path.join(self.dir, "dst")
        os.makedirs(self.src)
        for n in ip.IMAGES:
            with open(os.path.join(self.src, n), "wb") as f:
                f.write(n.encode())

    def manifest(self):
        with open(os.path.join(self.dst, "manifest.json"), encoding="utf-8") as f:
            return json.load(f)

    def test_release_images_carry_their_version_and_the_stamp(self):
        with open(os.path.join(self.src, "manifest.json"), "w", encoding="utf-8") as f:
            json.dump({"version": "9.9.9"}, f)
        self.assertTrue(ip.copy_firmware(self.src, self.dst, None, {"commit": "c", "time": 5}))
        self.assertEqual(self.manifest(), {"version": "9.9.9", "commit": "c", "time": 5})
        self.assertEqual(sorted(os.listdir(self.dst)), sorted(ip.IMAGES + ("manifest.json",)))

    def test_a_build_takes_version_h_and_a_missing_image_keeps_the_old_version(self):
        self.assertTrue(ip.copy_firmware(self.src, self.dst, None))
        self.assertEqual(self.manifest(), {"version": ip.firmware_version()})
        os.remove(os.path.join(self.src, "littlefs.bin"))
        with open(os.path.join(self.dst, "manifest.json"), "w", encoding="utf-8") as f:
            json.dump({"version": "0.1.0"}, f)
        self.assertFalse(ip.copy_firmware(self.src, self.dst, None))
        self.assertEqual(self.manifest(), {"version": "0.1.0"})

    def test_repo_url_keeps_no_credentials(self):
        for url, want in (("https://u:tok@git.example.com/g/r.git", "https://git.example.com/g/r.git"),
                          ("https://git.example.com:8443/g/r.git", "https://git.example.com:8443/g/r.git"),
                          ("git@git.example.com:g/r.git", "git@git.example.com:g/r.git"),
                          (None, None)):
            with mock.patch.object(ip, "git", return_value=url):
                self.assertEqual(ip.repo_url(), want)


if __name__ == "__main__":
    unittest.main()
