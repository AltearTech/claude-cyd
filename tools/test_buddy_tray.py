"""Tests for the tray app's settings and bridge helpers (no window is opened).
Run: python -m unittest test_buddy_tray"""
import json
import os
import shutil
import tempfile
import unittest

import buddy_tray as bt


class TestAutoUpdate(unittest.TestCase):
    """fetch_update against a real local git repo standing in for GitLab."""

    def setUp(self):
        from unittest import mock
        self.dir = tempfile.mkdtemp()
        self.addCleanup(bt.rmtree, self.dir)
        self.src = os.path.join(self.dir, "src")
        g = lambda *a: bt.git("-C", self.src, "-c", "user.name=t", "-c", "user.email=t@t", *a)
        os.makedirs(self.src)
        g("init", "-q", "-b", "main")
        open(os.path.join(self.src, "a.txt"), "w").close()
        g("add", "a.txt")
        g("commit", "-q", "-m", "one")
        self.head, t = g("log", "-1", "--format=%H %ct").split()
        self.time = int(t)
        p = mock.patch.object(bt, "REPO_DIR", os.path.join(self.dir, "clone"))
        p.start()
        self.addCleanup(p.stop)

    def test_nothing_new_is_one_request_and_no_clone(self):
        self.assertEqual(bt.fetch_update(self.src, {"commit": self.head}), (self.head, False))
        self.assertEqual(bt.fetch_update(self.src, {}, skip=self.head), (self.head, False))
        self.assertFalse(os.path.exists(bt.REPO_DIR))

    def test_a_newer_main_is_cloned(self):
        self.assertEqual(bt.fetch_update(self.src, {"commit": "old", "time": self.time - 60}),
                         (self.head, True))
        self.assertTrue(os.path.isfile(os.path.join(bt.REPO_DIR, "a.txt")))
        self.assertEqual(bt.fetch_update(self.src, {}), (self.head, True))  # replaces the clone

    def test_a_pc_ahead_of_gitlab_is_not_taken_back(self):
        self.assertEqual(bt.fetch_update(self.src, {"commit": "mine", "time": self.time + 60}),
                         (self.head, False))


class TestTrayHelpers(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.cfg = os.path.join(self.dir, "buddy.json")
        with open(self.cfg, "w", encoding="utf-8") as f:
            json.dump({"token": "sekrit", "python": "x", "device": "10.0.0.9"}, f)

    def test_save_merges_and_removes_keys(self):
        bt.save_cfg({"transport": "wifi", "device": None, "usage": False}, self.cfg)
        self.assertEqual(bt.load_cfg(self.cfg),
                         {"token": "sekrit", "python": "x", "transport": "wifi",
                          "usage": False})
        self.assertEqual(os.listdir(self.dir), ["buddy.json"])  # no temp left over

    def test_windowless_python(self):
        exe = os.path.join(self.dir, "python.exe")
        open(exe, "w").close()
        self.assertEqual(bt.windowless(exe), exe)
        open(os.path.join(self.dir, "pythonw.exe"), "w").close()
        self.assertEqual(bt.windowless(exe), os.path.join(self.dir, "pythonw.exe"))
        self.assertEqual(bt.bridge_python({"python": exe}),
                         os.path.join(self.dir, "pythonw.exe"))

    def test_status_text(self):
        self.assertEqual(bt.status_text(None)[0], "down")
        self.assertEqual(bt.status_text((200, {"connected": False}))[0], "idle")
        self.assertEqual(bt.status_text((200, {"connected": True, "link": "WiFi",
                                               "device": {"ip": "192.168.1.57"}})),
                         ("up", "conectada por WiFi · 192.168.1.57"))

    def test_icon_file_holds_every_size_as_png(self):
        path = os.path.join(self.dir, "c.ico")
        bt.write_icon(path, sizes=(16, 32, 256))
        data = open(path, "rb").read()
        self.assertEqual(data[:6], b"\x00\x00\x01\x00\x03\x00")  # icon, 3 images
        for k, n in enumerate((16, 32, 0)):  # 256 is stored as 0
            w, h, _, _, planes, bpp, size, off = bt.struct.unpack(
                "<BBBBHHII", data[6 + 16 * k:22 + 16 * k])
            self.assertEqual((w, h, planes, bpp), (n, n, 1, 32))
            self.assertEqual(data[off:off + 8], b"\x89PNG\r\n\x1a\n")
        px = bt.clawd_rgba(32, bt.ORANGE)
        self.assertIn(bytes(bt.ORANGE) + b"\xff", bytes(px))  # Clawd is there
        self.assertEqual(px[3], 0)  # the tile's rounded corner stays clear

    def test_older_board_gets_one_balloon_and_a_menu_item(self):
        from unittest import mock
        import buddy_setup as bs
        calls = []
        tray = type("T", (), {"update_label": None})()
        tray.balloon = lambda title, text: calls.append(text)
        tray.set_status = lambda state, tip: calls.append(tip)
        app = bt.App.__new__(bt.App)
        app.tray, app.notified, app.update = tray, None, None
        old = (200, {"connected": True, "link": "USB",
                     "device": {"ver": "0.9.0", "mac": "20:9b:a9:93:c5:54"}})
        with mock.patch.object(bs, "bundled_version", return_value="1.0.0"):
            app.on_status(old)
            app.on_status(old)  # the next poll: no second balloon
            self.assertEqual(app.update, ("0.9.0", "1.0.0"))
            self.assertIn("1.0.0", tray.update_label)
            self.assertEqual(sum("Clique aqui" in c for c in calls), 1)
            app.on_status((200, {"connected": True, "link": "USB",
                                 "device": {"ver": "1.0.0", "mac": "20:9b:a9:93:c5:54"}}))
            self.assertIsNone(app.update)
            self.assertIsNone(tray.update_label)

    def test_board_details(self):
        from unittest import mock
        import buddy_setup as bs
        self.assertEqual(bt.board_info((200, {"connected": False, "device": {"ver": "1"}})), {})
        dev = {"mac": "20:9b:a9:93:c5:54", "ver": "1.3.0", "rot": 0, "batt": 0, "ota": 1,
               "wifi": "up", "ip": "192.168.1.57", "heap": 167936, "pt": "abcd1234"}
        self.assertEqual(bt.board_info((200, {"connected": True, "device": dev})), dev)
        with mock.patch.object(bs, "bundled_version", return_value="1.4.0"), \
                mock.patch.object(bs, "bundled_layout", return_value="abcd1234"):
            facts = dict(bt.board_facts(dev))
            old = dict(bt.board_facts({"wifi": "off"}))
            none = dict(bt.board_facts({}))
        self.assertEqual(facts, {"Versão": "1.3.0", "Tela": "em pé", "Bateria": "no cabo",
                                 "Atualiza": "pelo WiFi", "MAC": "20:9b:a9:93:c5:54",
                                 "WiFi": "192.168.1.57", "RAM livre": "164 KB",
                                 "Neste PC": "firmware 1.4.0"})
        self.assertEqual((old["Versão"], old["WiFi"], old["Atualiza"]),
                         ("antiga", "desligado", "pelo cabo"))
        self.assertEqual((none["Versão"], none["MAC"], none["Atualiza"]), ("-", "-", "-"))

    def test_account_and_wifi_target(self):
        path = os.path.join(self.dir, ".claude.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump({"oauthAccount": {"displayName": "Ana", "emailAddress": "ana@x.com",
                                        "organizationName": "Org", "organizationType":
                                        "claude_max"}}, f)
        a = bt.claude_account(path)
        self.assertEqual(bt.account_text(a), ("Ana · ana@x.com",
                                              "Org · plano Max · conta do Claude Code neste PC"))
        self.assertEqual(bt.initials({"displayName": "ana maria souza"}), "AM")
        self.assertEqual(bt.claude_account(os.path.join(self.dir, "none.json")), {})
        self.assertIn("claude auth login", bt.account_text({})[1])
        from unittest import mock
        import buddy_setup as bs
        with mock.patch.object(bs, "bundled_layout", return_value="abcd1234"):
            up = {"ota": 1, "wifi": "up", "ip": "10.0.0.5", "pt": "abcd1234"}
            self.assertEqual(bt.wifi_target(up), "10.0.0.5")
            self.assertIsNone(bt.wifi_target(dict(up, ota=0)))
            self.assertIsNone(bt.wifi_target(dict(up, wifi="off")))
            self.assertIsNone(bt.wifi_target(dict(up, pt="00000000")))  # another table: cable
            no_pt = dict(up)
            del no_pt["pt"]
            self.assertIsNone(bt.wifi_target(no_pt))  # older firmware: cable once

    def test_bridge_call_without_a_bridge_is_none(self):
        with open(self.cfg, "w", encoding="utf-8") as f:
            json.dump({"token": "t", "port": 1}, f)  # nothing listens on port 1
        orig = bt.CFG
        bt.CFG = self.cfg
        try:
            self.assertIsNone(bt.bridge_call("GET", "/", timeout=1))
        finally:
            bt.CFG = orig


class TestEnsureHooks(unittest.TestCase):
    def setUp(self):
        from unittest import mock
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        p = mock.patch.object(bt, "CFG", os.path.join(self.dir, "buddy.json"))
        p.start()
        self.addCleanup(p.stop)
        self.path = os.path.join(self.dir, "settings.json")
        self.cmd = '"py" "/x/buddy_hook.py"'

    def read(self):
        with open(self.path, encoding="utf-8") as f:
            return json.load(f)

    def test_adds_what_is_missing_and_keeps_the_rest(self):
        other = {"type": "command", "command": "rtk hook claude"}
        mine = {"type": "command", "command": 'python "C:/u/.claude/buddy_hook.py"'}
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump({"model": "x", "hooks": {"PreToolUse": [{"matcher": "Bash", "hooks": [other]}],
                                               "Stop": [{"hooks": [mine]}]}}, f)
        added = bt.ensure_hooks(self.path, self.cmd)
        self.assertNotIn("Stop", added)  # an existing buddy hook counts, any python/path
        self.assertIn("AskUserQuestion", added)
        s = self.read()
        self.assertEqual(s["model"], "x")
        self.assertEqual(s["hooks"]["Stop"], [{"hooks": [mine]}])
        self.assertEqual(s["hooks"]["PreToolUse"][0], {"matcher": "Bash", "hooks": [other]})
        cmds = [h["command"] for e in s["hooks"]["PreToolUse"] for h in e["hooks"]]
        self.assertIn(self.cmd, cmds)
        self.assertIn(self.cmd + " ask", cmds)
        self.assertEqual(len(bt.HOOK_EVENTS), sum(
            any("buddy_hook.py" in h["command"] for e in s["hooks"][ev] for h in e["hooks"])
            for ev in bt.HOOK_EVENTS))
        self.assertTrue(any(n.startswith("settings.json.bak-buddy-") for n in os.listdir(self.dir)))
        self.assertEqual(bt.ensure_hooks(self.path, self.cmd), [])  # second run: nothing

    def test_new_file_opt_out_and_broken_json(self):
        self.assertEqual(len(bt.ensure_hooks(self.path, self.cmd)), len(bt.HOOK_EVENTS) + 1)
        os.remove(self.path)
        bt.save_cfg({"hooks": False}, bt.CFG)
        self.assertEqual(bt.ensure_hooks(self.path, self.cmd), [])
        self.assertFalse(os.path.exists(self.path))
        bt.save_cfg({"hooks": None}, bt.CFG)
        with open(self.path, "w", encoding="utf-8") as f:
            f.write("{ not json")
        with self.assertRaises(ValueError):
            bt.ensure_hooks(self.path, self.cmd)
        with open(self.path, encoding="utf-8") as f:
            self.assertEqual(f.read(), "{ not json")  # untouched


@unittest.skipUnless(bt.sys.platform.startswith("linux"), "Linux side of the tray")
class TestLinux(unittest.TestCase):
    def setUp(self):
        from unittest import mock
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        p = mock.patch.object(bt, "AUTOSTART", os.path.join(self.dir, "autostart", "c.desktop"))
        p.start()
        self.addCleanup(p.stop)

    def test_run_at_login_is_an_autostart_entry(self):
        self.assertFalse(bt.run_at_login())
        bt.set_run_at_login(True)
        self.assertTrue(bt.run_at_login())
        with open(bt.AUTOSTART, encoding="utf-8") as f:
            entry = f.read()
        self.assertIn("Exec=" + bt.tray_command() + "\n", entry)
        self.assertIn("Icon=" + bt.ICON_PNG, entry)
        self.assertIn("StartupWMClass=Claude-cyd\n", entry)  # the dock's icon for our windows
        bt.set_run_at_login(False)
        self.assertFalse(bt.run_at_login())
        bt.set_run_at_login(False)  # already off: no error

    def test_a_second_copy_hands_its_window_to_the_first(self):
        import queue
        import socket
        from unittest import mock
        with mock.patch.object(bt.os, "getuid", lambda: 10 ** 9 + os.getpid()):  # a name of our own
            srv = bt.one_instance([])
            self.assertIsNotNone(srv)
            self.addCleanup(srv.close)
            cmds = queue.Queue()
            bt.threading.Thread(target=bt.serve_commands, args=(srv, cmds), daemon=True).start()
            self.assertIsNone(bt.one_instance(["--install"]))
            self.assertEqual(cmds.get(timeout=5), "install")
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:  # junk is ignored
                c.connect("\0ClaudeCydTray-%d" % bt.os.getuid())
                c.sendall(b"rm -rf")
            self.assertIsNone(bt.one_instance(["--settings"]))
            self.assertEqual(cmds.get(timeout=5), "settings")


if __name__ == "__main__":
    unittest.main()
