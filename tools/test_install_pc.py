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

    def test_server_unit_keeps_the_bridge_up_for_remote_boards(self):
        u = ip.bridge_unit("/usr/bin/python3", "/home/u/.claude/buddy_bridge.py")
        self.assertIn('ExecStart="/usr/bin/python3" "/home/u/.claude/buddy_bridge.py" --serve\n', u)
        self.assertIn("Restart=always", u)
        self.assertIn("WantedBy=default.target", u)

    def test_tunnel_publishes_only_the_boards_path(self):
        c = ip.tunnel_config("cyd.example.com", "/home/u")
        self.assertIn("  - hostname: cyd.example.com\n    path: ^/(device|fw/.+)$\n"
                      "    service: http://127.0.0.1:8790\n", c)
        self.assertTrue(c.rstrip().endswith("service: http_status:404"))  # the rest: 404
        self.assertIn("credentials-file: /home/u/.cloudflared/", c)

    def test_server_takes_the_boards_token(self):
        cfg = os.path.join(self.dir, "buddy.json")
        with open(cfg, "w", encoding="utf-8") as f:
            json.dump({"token": "old", "python": "/x"}, f)
        with mock.patch.object(ip, "CLAUDE", self.dir), \
                mock.patch.object(ip, "repo_url", return_value=None):
            self.assertEqual(ip.ensure_cfg("abcd1234")["token"], "abcd1234")
            self.assertEqual(ip.ensure_cfg()["token"], "abcd1234")  # kept after
        with open(cfg, encoding="utf-8") as f:
            self.assertEqual(json.load(f), {"token": "abcd1234", "python": "/x"})


if __name__ == "__main__":
    unittest.main()
