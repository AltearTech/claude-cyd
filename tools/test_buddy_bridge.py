"""Tests for the bridge: pure logic, the HTTP surface, and the USB / WiFi
transports end to end against a fake device on a loopback socket (the USB
path goes through pyserial's socket:// URL, so no hardware is needed).
Run: cd tools && python -m unittest test_buddy_bridge -v"""
import asyncio
import http.client
import json
import os
import shutil
import socket
import tempfile
import threading
import time
import unittest
from unittest import mock

import buddy_bridge as bb


class TestEnvelope(unittest.TestCase):
    def test_event_envelope_roundtrip(self):
        raw = bb.make_envelope("event", "sekrit", {"running": 1, "msg": "hi"})
        self.assertIsInstance(raw, bytes)
        o = json.loads(raw.decode("utf-8"))
        self.assertEqual(o, {"k": "event", "tok": "sekrit",
                             "d": {"running": 1, "msg": "hi"}})

    def test_ask_envelope_kind(self):
        o = json.loads(bb.make_envelope("ask", "t", {"tool": "Bash"}))
        self.assertEqual(o["k"], "ask")
        self.assertEqual(o["d"], {"tool": "Bash"})


class TestUsage(unittest.TestCase):
    def test_body_from_get_usage(self):
        rl = {"five_hour": {"utilization": 23.7, "resets_at": "1970-01-01T01:00:00Z"},
              "seven_day": {"utilization": 141, "resets_at": 1000 + 3 * 86400},
              "seven_day_sonnet": {"utilization": 5, "resets_at": None},
              "model_scoped": [{"display_name": "Sonnet", "utilization": 9, "resets_at": None},
                               {"display_name": "Fable", "utilization": 40.2,
                                "resets_at": "1970-01-01T00:16:40+00:00"}]}
        self.assertEqual(bb.usage_body(rl, now=1000),
                         {"s": [23, 2600], "w": [100, 3 * 86400], "f": [40, 0]})

    def test_missing_windows_are_left_out(self):
        rl = {"five_hour": {"utilization": None}, "seven_day": {"utilization": 12}}
        self.assertEqual(bb.usage_body(rl, now=0), {"w": [12, -1]})

    def test_loop_keeps_the_last_answer_and_sends_it(self):
        link = bb.Link({"token": "t"})
        sent = []

        class W:
            async def send_ask(self, env):
                sent.append(json.loads(env))
                link.quit = True  # one round is enough

        loop = asyncio.new_event_loop()
        threading.Thread(target=loop.run_forever, daemon=True).start()
        link.worker, link.loop, link.connected = W(), loop, True
        try:
            bb.usage_loop(link, fetch=lambda: {"seven_day": {"utilization": 7}}, tick=0)
        finally:
            loop.call_soon_threadsafe(loop.stop)
        self.assertEqual(sent, [{"k": "usage", "tok": "t", "d": {"w": [7, -1]}}])


class TestLatestSlot(unittest.TestCase):
    def test_take_empty_is_none(self):
        self.assertIsNone(bb.LatestSlot().take())

    def test_latest_wins(self):
        s = bb.LatestSlot()
        s.put(b"old")
        s.put(b"new")
        self.assertEqual(s.take(), b"new")

    def test_take_clears(self):
        s = bb.LatestSlot()
        s.put(b"x")
        s.take()
        self.assertIsNone(s.take())


class TestDecisionStore(unittest.TestCase):
    def test_starts_empty(self):
        self.assertEqual(bb.DecisionStore().get(), "")

    def test_set_from_notify_and_clear(self):
        d = bb.DecisionStore()
        d.set_from_notify(b'{"askId":3,"decision":"allow"}')
        self.assertEqual(d.get(), "allow")
        d.clear()
        self.assertEqual(d.get(), "")

    def test_junk_notify_ignored(self):
        d = bb.DecisionStore()
        d.set_from_notify(b"not json")
        d.set_from_notify(b'{"decision":"maybe"}')  # not allow/deny
        self.assertEqual(d.get(), "")

    def test_answer_keeps_pick_until_cleared(self):
        d = bb.DecisionStore()
        d.set_from_notify(b'{"askId":4,"decision":"answer","pick":5}')
        self.assertEqual((d.get(), d.pick()), ("answer", 5))
        d.clear()
        self.assertEqual((d.get(), d.pick()), ("", 0))


class TestAskGate(unittest.TestCase):
    def setUp(self):
        self.t = 100.0
        self.g = bb.AskGate(hold_s=30, clock=lambda: self.t)

    def test_one_prompt_at_a_time(self):
        self.assertTrue(self.g.try_begin())
        self.assertFalse(self.g.try_begin())

    def test_end_reopens(self):
        self.g.try_begin()
        self.g.end()
        self.assertTrue(self.g.try_begin())

    def test_unanswered_prompt_expires(self):
        self.g.try_begin()
        self.t += 29.9
        self.assertFalse(self.g.try_begin())
        self.t += 0.2
        self.assertTrue(self.g.try_begin())

    def test_question_holds_the_gate_longer(self):
        self.assertTrue(self.g.try_begin(hold_s=125))
        self.t += 60  # past a tool prompt's 30 s, still inside the question's
        self.assertFalse(self.g.try_begin())
        self.t += 66
        self.assertTrue(self.g.try_begin())


class _FakeWorker:
    def __init__(self):
        self.sent = []

    async def send_ask(self, envelope):
        self.sent.append(envelope)


class TestAskHttp(unittest.TestCase):
    """The /ask + /decision flow through the real Handler on a loopback
    port, with a fake worker standing in for the device side."""

    def setUp(self):
        self.link = bb.Link()
        bb.Handler.link = self.link
        self.httpd = bb.ThreadingHTTPServer(("127.0.0.1", 0), bb.Handler)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()
        self.loop = asyncio.new_event_loop()
        threading.Thread(target=self.loop.run_forever, daemon=True).start()

    def tearDown(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.loop.call_soon_threadsafe(self.loop.stop)

    def _req(self, method, path, body=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        raw = json.dumps(body).encode() if body is not None else None
        c.request(method, path, body=raw, headers={"X-Buddy-Token": "t"})
        r = c.getresponse()
        out = (r.status, json.loads(r.read().decode()))
        c.close()
        return out

    def _connect(self):
        self.link.worker = _FakeWorker()
        self.link.loop = self.loop
        self.link.connected = True

    def _subs(self, n=1):
        for _ in range(100):  # push_subs schedules on the loop thread
            got = [json.loads(e) for e in self.link.worker.sent]
            got = [e for e in got if e["k"] == "subs"]
            if len(got) >= n:
                break
            time.sleep(0.02)
        return got

    def test_subagents_go_only_for_the_open_project(self):
        tile = lambda kind, name, t0: [kind, 1, name, "x", 1, 0, 3, t0,
                                       [["Bash", "ls", 1, t0]]]
        now = time.time()
        pj = {"a": {"c": 2, "t": [tile("m", "principal", now - 30), tile("s", "Plan", now - 5)]}}
        self.assertEqual(self._req("POST", "/subs", {"pj": []})[0], 400)
        self._connect()
        self.assertEqual(self._req("POST", "/subs", {"pj": pj}), (200, {"ok": True}))
        self.assertEqual(self._subs(), [])  # no screen open: nothing goes
        self.link.on_message({"t": "view", "p": "a"})
        env, = self._subs()
        self.assertEqual(env["tok"], "t")
        d = env["d"]
        self.assertEqual((d["p"], d["c"], d["n"], len(d["t"])), ("a", 2, 2, 2))
        self.assertTrue(29 <= d["t"][0][7] <= 40)  # starts became ages (+ the 2 s wait above)
        self.assertEqual(d["t"][1][8][0][:3], ["Bash", "ls", 1])
        self._req("POST", "/subs", {"pj": pj})  # the same again: not resent
        self.assertEqual(len(self._subs(2)), 1)
        self.link.on_message({"t": "view", "p": "gone"})  # a project that left
        self.assertEqual(self._subs(2)[-1]["d"]["t"], [])

    def test_subs_body_fits_the_envelope(self):
        runs = [["Bash", "x" * 40, 1, 0]] * 5
        pj = {"a": {"c": 0, "t": [["s", 1, "general", "y" * 40, 1, 0, 9, 0, list(runs)]
                                  for _ in range(9)]}}
        d = bb.subs_body(pj, "a", 10)
        self.assertLessEqual(len(json.dumps(d, separators=(",", ":"))), bb.SUBS_MAX)
        self.assertEqual((d["n"], len(d["t"])), (9, 6))
        self.assertEqual(len(d["t"][0][8]), 5)  # the first tiles keep their runs
        self.assertLess(len(d["t"][-1][8]), 5)  # the last ones gave theirs up

    def test_disconnected_ask_fails_and_releases_gate(self):
        self.assertEqual(self._req("POST", "/ask", {"tool": "A"})[0], 502)
        # not 409: a failed ask must not block the next one
        self.assertEqual(self._req("POST", "/ask", {"tool": "B"})[0], 502)

    def test_second_ask_refused_until_answer_is_read(self):
        self._connect()
        self.assertEqual(self._req("POST", "/ask", {"tool": "A"})[0], 200)
        self.assertEqual(self._req("POST", "/ask", {"tool": "B"})[0], 409)
        self.assertEqual(len(self.link.worker.sent), 1)  # B never shown
        self.link.decisions.set_from_notify(b'{"askId":1,"decision":"allow"}')
        self.assertEqual(self._req("GET", "/decision"),
                         (200, {"decision": "allow"}))
        self.assertEqual(self._req("POST", "/ask", {"tool": "C"})[0], 200)
        # the new prompt starts undecided -- A's answer can't leak into it
        self.assertEqual(self._req("GET", "/decision"),
                         (200, {"decision": ""}))

    def test_question_answer_carries_pick(self):
        self._connect()
        q = {"q": "Which?", "o": ["A", "B"], "m": False}
        self.assertEqual(self._req("POST", "/ask", q)[0], 200)
        self.assertEqual(json.loads(self.link.worker.sent[0])["d"], q)
        self.link.decisions.set_from_notify(
            b'{"askId":1,"decision":"answer","pick":2}')
        self.assertEqual(self._req("GET", "/decision"),
                         (200, {"decision": "answer", "pick": 2}))

    def test_pending_poll_keeps_gate_closed(self):
        self._connect()
        self._req("POST", "/ask", {"tool": "A"})
        self.assertEqual(self._req("GET", "/decision"), (200, {"decision": ""}))
        self.assertEqual(self._req("POST", "/ask", {"tool": "B"})[0], 409)

    def test_orientation_goes_to_the_device(self):
        self.assertEqual(self._req("POST", "/orient", {"rot": 0})[0], 502)  # no device
        self._connect()
        for bad in (4, -1, True, "0", None):
            self.assertEqual(self._req("POST", "/orient", {"rot": bad})[0], 400)
        for rot in (0, 3):  # 3: lying down, upside down
            self.assertEqual(self._req("POST", "/orient", {"rot": rot}), (200, {"ok": True}))
            env = json.loads(self.link.worker.sent[-1])
            self.assertEqual((env["k"], env["d"]), ("orient", {"rot": rot}))

    def test_battery_setting_goes_to_the_device(self):
        self.assertEqual(self._req("POST", "/battery", {"batt": 1})[0], 502)  # no device
        self._connect()
        for bad in (2, True, "1", None):
            self.assertEqual(self._req("POST", "/battery", {"batt": bad})[0], 400)
        self.assertEqual(self._req("POST", "/battery", {"batt": 1}), (200, {"ok": True}))
        env = json.loads(self.link.worker.sent[-1])
        self.assertEqual((env["k"], env["d"]), ("batt", {"batt": 1}))


class TestHelpers(unittest.TestCase):
    def test_parse_line_skips_debug_output(self):
        self.assertIsNone(bb.parse_line(b"[stats] saved tokAll=5\r\n"))
        self.assertIsNone(bb.parse_line(b"@buddy not json\n"))
        self.assertEqual(bb.parse_line(b'@buddy {"t":"info","wifi":"off"}\r\n'),
                         {"t": "info", "wifi": "off"})

    def test_transport_order(self):
        self.assertEqual(bb.transport_order({}), ["usb", "wifi", "remote"])
        self.assertEqual(bb.transport_order({"transport": "WiFi"}), ["wifi"])
        self.assertEqual(bb.transport_order({"transport": "remote"}), ["remote"])
        self.assertEqual(bb.transport_order({"transport": ["wifi", "usb",
                                                           "wifi", "x"]}),
                         ["wifi", "usb"])
        self.assertEqual(bb.transport_order({"transport": "bogus"}),
                         ["usb", "wifi", "remote"])

    def test_split_host(self):
        self.assertEqual(bb.split_host("claude-cyd.local", 8788),
                         ("claude-cyd.local", 8788))
        self.assertEqual(bb.split_host("10.0.0.9:9000", 8788),
                         ("10.0.0.9", 9000))
        self.assertEqual(bb.split_host("[::1]:9000", 8788), ("::1", 9000))
        self.assertEqual(bb.split_host("fe80::1", 8788), ("fe80::1", 8788))


class TestOpenProject(unittest.TestCase):
    """A tile tapped on the device -> that project's session in Claude Desktop."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.queue = os.path.join(self.dir, "queue.json")
        now = time.time()
        with open(self.queue, "w", encoding="utf-8") as f:
            json.dump({"sessions": {
                "a": {"p": "yb", "id": "cli-old", "t": now - 60},
                "b": {"p": "yb", "id": "cli-run", "run": True, "t": now - 30},
                "c": {"p": "yb", "id": "cli-wait", "w": True, "t": now - 90},
                "d": {"p": "other", "id": "cli-x", "w": True, "t": now},
                "e": {"p": "nr", "t": now}}}, f)  # older hook: no id
        self.sessions = os.path.join(self.dir, "claude-code-sessions")
        org = os.path.join(self.sessions, "acct", "org")
        os.makedirs(org)
        for local, cli, at in (("local_aa-1", "cli-wait", 5), ("local_bb-2", "cli-wait", 9),
                               ("local_cc-3", "cli-run", 9), ("local_../x", "cli-old", 9)):
            name = "local_%d.json" % at if "/" in local else local + ".json"
            with open(os.path.join(org, name), "w", encoding="utf-8") as f:
                json.dump({"sessionId": local, "cliSessionId": cli, "lastActivityAt": at}, f)

    def test_waiting_session_wins_then_working_then_newest(self):
        self.assertEqual(bb.session_for("yb", self.queue), "cli-wait")
        self.assertEqual(bb.session_for("nr", self.queue), "")
        self.assertEqual(bb.session_for("nope", self.queue), "")
        self.assertEqual(bb.session_for("yb", os.path.join(self.dir, "missing")), "")

    def test_desktop_session_maps_the_cli_id_newest_first(self):
        self.assertEqual(bb.desktop_session("cli-wait", [self.sessions]), "local_bb-2")
        self.assertEqual(bb.desktop_session("cli-old", [self.sessions]), "")  # bad id
        self.assertEqual(bb.desktop_session("cli-x", [self.sessions]), "")

    def test_open_project_opens_the_app_link(self):
        opened = []
        url = bb.open_project("yb", opened.append, self.queue, [self.sessions])
        self.assertEqual(opened, ["claude://code/continue?session=local_bb-2"])
        self.assertEqual(url, opened[0])
        self.assertEqual(bb.open_project("other", opened.append, self.queue,
                                         [self.sessions]), "")  # a terminal session
        self.assertEqual(len(opened), 1)


class TestWorkerSends(unittest.TestCase):
    def test_sends_never_overlap(self):
        """The pump, an ask from the HTTP thread and the goodbye can all send
        at once; a serial port must only ever see one write in flight."""
        class SlowTransport:
            pings = True
            active = peak = 0
            sent = []

            async def send(self, env):
                SlowTransport.active += 1
                SlowTransport.peak = max(SlowTransport.peak,
                                         SlowTransport.active)
                await asyncio.sleep(0.02)
                SlowTransport.sent.append(env)
                SlowTransport.active -= 1

        async def go():
            w = bb.Worker(bb.Link(), ["usb"])
            w._send_lock = asyncio.Lock()
            w.transport = SlowTransport()
            await asyncio.gather(w._send(w.transport, b"event"),
                                 w.send_ask(b"ask"), w.goodbye())

        asyncio.run(go())
        self.assertEqual(SlowTransport.peak, 1)
        self.assertEqual(len(SlowTransport.sent), 3)


class FakeDevice:
    """Speaks the firmware's stream protocol on a loopback TCP port: one
    envelope per line in, "@buddy {json}" lines out (with some debug noise
    mixed in, as on the real USB serial). Only authenticated envelopes are
    answered, like the hub."""
    TOKEN = "sekrit"

    def __init__(self, decide=None):
        self.decide = decide  # "allow"/"deny": answer asks with it
        self.got = []         # (kind, body) of every authenticated envelope
        self.wifi, self.ip, self.rem = "off", "", "off"
        self.clients = []
        self.srv = socket.socket()
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(4)
        self.port = self.srv.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def kinds(self):
        return [k for k, _ in self.got]

    def _accept(self):
        while True:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            self.clients.append(c)
            threading.Thread(target=self._serve, args=(c,), daemon=True).start()

    def drop(self):
        """The cable is pulled: every open connection goes away."""
        for c in self.clients:
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def _out(self, c, obj):
        c.sendall(b"[debug] noise\r\n@buddy " + json.dumps(obj).encode() + b"\r\n")

    def _info(self, c):
        self._out(c, {"t": "info", "wifi": self.wifi, "ip": self.ip, "rem": self.rem})

    def _serve(self, c):
        buf = b""
        try:
            while True:
                data = c.recv(4096)
                if not data:
                    return
                buf += data
                *lines, buf = buf.split(b"\n")
                for raw in lines:
                    env = json.loads(raw)
                    if env.get("tok") != self.TOKEN:
                        continue
                    k, d = env["k"], env.get("d", {})
                    self.got.append((k, d))
                    if k == "hello":
                        self._info(c)
                    elif k == "ask" and self.decide:
                        self._out(c, {"t": "decision", "askId": 1,
                                      "decision": self.decide})
                    elif k == "remote":
                        self.rem = "off" if d.get("off") else "connecting"
                        self._info(c)
                    elif k == "wifi":
                        if d.get("off"):
                            self.wifi, self.ip = "off", ""
                        else:
                            self.wifi = "connecting"
                            self._info(c)
                            self.wifi, self.ip = "up", "10.0.0.9"
                        self._info(c)
        except (OSError, ValueError):
            pass
        finally:
            c.close()

    def close(self):
        self.srv.close()


class TestStreamTransports(unittest.TestCase):
    """Worker + Handler over the WiFi (TCP) and USB (pyserial socket://)
    transports, against FakeDevice."""

    def setUp(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        for name, val in (("DEVICE_CACHE", os.path.join(d, "device.json")),
                          ("HANDSHAKE_S", 2), ("RETRY_S", 0.2)):
            p = mock.patch.object(bb, name, val)
            p.start()
            self.addCleanup(p.stop)
        self.dev = FakeDevice(decide="allow")
        self.addCleanup(self.dev.close)

    def _start(self, cfg, order):
        link = bb.Link(dict(cfg, token=FakeDevice.TOKEN))
        link.worker = bb.Worker(link, order)
        threading.Thread(target=lambda: asyncio.run(link.worker.run()),
                         daemon=True).start()
        bb.Handler.link = link
        httpd = bb.ThreadingHTTPServer(("127.0.0.1", 0), bb.Handler)
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        self.addCleanup(httpd.server_close)
        self.addCleanup(httpd.shutdown)
        self.port = httpd.server_address[1]
        self._until(lambda: link.connected)
        return link

    def _until(self, cond, timeout=8):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if cond():
                return
            time.sleep(0.05)
        self.fail("timed out")

    def _req(self, method, path, body=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request(method, path,
                  body=json.dumps(body).encode() if body is not None else None,
                  headers={"X-Buddy-Token": FakeDevice.TOKEN})
        r = c.getresponse()
        out = (r.status, json.loads(r.read().decode()))
        c.close()
        return out

    def _wifi(self):
        return self._start({"device": "127.0.0.1:%d" % self.dev.port},
                           ["wifi"])

    def _usb(self):
        return self._start({"serial": "socket://127.0.0.1:%d" % self.dev.port},
                           ["usb"])

    def test_wifi_link_carries_events_and_asks(self):
        link = self._wifi()
        self.assertEqual(link.transport, "WiFi")
        self.assertEqual(self._req("POST", "/event", {"running": 1})[0], 202)
        self._until(lambda: ("event", {"running": 1}) in self.dev.got)
        self.assertEqual(self._req("POST", "/ask", {"tool": "Bash"})[0], 200)
        self._until(lambda: self._req("GET", "/decision")[1]["decision"]
                    == "allow")

    def test_reconnect_replays_the_last_event_and_usage(self):
        link = self._wifi()
        ev = {"pj": [["a", 1, 1, 0, "lendo"]]}
        self.assertEqual(self._req("POST", "/event", ev)[0], 202)
        self._until(lambda: ("event", ev) in self.dev.got)
        link.last_usage = bb.make_envelope("usage", FakeDevice.TOKEN, {"w": [7, -1]})
        n = len(self.dev.got)
        self.dev.drop()  # the CYD is unplugged, then powered on again
        self._until(lambda: self.dev.got[n:][-2:] == [("event", ev), ("usage", {"w": [7, -1]})])
        self.assertIn("hello", self.dev.kinds()[n:])  # a fresh handshake came first

    def test_cable_plugged_in_while_dormant_links_in_seconds(self):
        url = "socket://127.0.0.1:%d" % self.dev.port
        plugged = [True]
        with mock.patch.object(bb, "SCAN_WINDOW_S", 0), \
                mock.patch.object(bb, "DORMANT_GAP_S", 999), \
                mock.patch.object(bb.SerialTransport, "_candidates",
                                  lambda self: [url] if plugged[0] else []):
            link = self._usb()
            plugged[0] = False
            self.dev.drop()
            self._until(lambda: not link.connected)
            time.sleep(1.5)  # gone long enough to be dormant (next full try: 999 s)
            plugged[0] = True
            self._until(lambda: link.connected, timeout=5)

    def test_wifi_credentials_refused_off_usb(self):
        self._wifi()
        code, r = self._req("POST", "/wifi", {"ssid": "home", "pass": "pw"})
        self.assertEqual(code, 409)
        self.assertNotIn("wifi", self.dev.kinds())  # never left the bridge
        self.assertEqual(self._req("POST", "/wifi", {"off": True}),
                         (200, {"ok": True, "wifi": "off", "ip": ""}))

    def test_usb_link_sets_up_wifi_and_learns_the_address(self):
        link = self._usb()
        self.assertEqual(link.transport, "USB")
        self.assertEqual(self._req("POST", "/wifi", {"ssid": "home",
                                                     "pass": "pw"}),
                         (200, {"ok": True, "wifi": "up", "ip": "10.0.0.9"}))
        self.assertEqual(self.dev.got[-1], ("wifi", {"ssid": "home",
                                                     "pass": "pw"}))
        with open(bb.DEVICE_CACHE, encoding="utf-8") as f:
            self.assertEqual(json.load(f), {"ip": "10.0.0.9"})
        status = self._req("GET", "/")[1]
        self.assertEqual((status["link"], status["device"]["ip"]),
                         ("USB", "10.0.0.9"))

    def test_remote_address_goes_to_the_board(self):
        self._wifi()  # any link: the address is no secret, the token guards it
        url = "wss://cyd.example.com/device"
        self.assertEqual(self._req("POST", "/remote", {"url": url}),
                         (200, {"ok": True, "remote": "connecting"}))
        self.assertEqual(self.dev.got[-1], ("remote", {"url": url}))
        self.assertEqual(self._req("POST", "/remote", {"off": True}),
                         (200, {"ok": True, "remote": "off"}))
        for bad in ("", "wss://a b/device", "ftp://x/y", "x" * 130):
            self.assertEqual(self._req("POST", "/remote", {"url": bad})[0], 400, bad)

    def test_bad_credentials_rejected_before_sending(self):
        self._usb()
        self.assertEqual(self._req("POST", "/wifi", {"ssid": "x" * 33})[0], 400)
        self.assertNotIn("wifi", self.dev.kinds())

    def test_keepalive_and_goodbye(self):
        with mock.patch.object(bb, "PING_S", 0.3):
            link = self._usb()
            self._until(lambda: "ping" in self.dev.kinds())
        asyncio.run_coroutine_threadsafe(link.worker.goodbye(),
                                         link.loop).result(timeout=3)
        self._until(lambda: "bye" in self.dev.kinds())

    def test_quit_stops_the_bridge(self):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()
        with mock.patch.object(bb, "load_cfg", lambda: {}):
            th = threading.Thread(target=bb.main,
                                  args=(["--no-link", "--port", str(port)],),
                                  daemon=True)
            th.start()
            self.port = port
            self._until(lambda: self._try_quit())
            th.join(timeout=5)
        self.assertFalse(th.is_alive())

    def _try_quit(self):
        try:
            return self._req("POST", "/quit", {})[0] == 200
        except OSError:
            return False

    def test_wrong_token_never_connects(self):
        link = bb.Link({"token": "wrong",
                        "device": "127.0.0.1:%d" % self.dev.port})
        t = bb.TcpTransport(link)
        self.assertFalse(asyncio.run(t.open()))
        self.assertEqual(self.dev.got, [])


class FakeRemoteBoard:
    """A board on the internet: dials the bridge's WebSocket (masked frames,
    as a client must), sends {"t":"auth"}, then plays the firmware -- info for
    hello, a decision for ask -- over text frames."""

    def __init__(self, port, token=FakeDevice.TOKEN, path="/device", decide="allow",
                 info=None):
        self.got, self.decide = [], decide
        self.info = dict({"t": "info", "wifi": "up", "ip": "10.1.1.1"}, **(info or {}))
        self.s = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.s.sendall(("GET %s HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
                        "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                        "Sec-WebSocket-Version: 13\r\n\r\n" % path).encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.s.recv(1)
            if not chunk:
                break
            head += chunk
        self.status = head.split(b" ")[1] if head else b""
        self.accept = head
        if self.status == b"101":
            self.send({"t": "auth", "tok": token})
            threading.Thread(target=self._serve, daemon=True).start()

    def send(self, obj):
        data, mask = json.dumps(obj).encode(), b"\x01\x02\x03\x04"
        self.s.sendall(bytes([0x81, 0x80 | len(data)]) + mask
                       + bytes(c ^ mask[i % 4] for i, c in enumerate(data)))

    def _recv(self, n):
        b = b""
        while len(b) < n:
            c = self.s.recv(n - len(b))
            if not c:
                raise OSError("closed")
            b += c
        return b

    def _serve(self):
        try:
            while True:
                b0, b1 = self._recv(2)
                n = b1 & 0x7F
                if n == 126:
                    n = int.from_bytes(self._recv(2), "big")
                data = self._recv(n)
                if b0 & 0x0F == 8:
                    return
                env = json.loads(data)
                if env.get("tok") != FakeDevice.TOKEN:
                    continue
                self.got.append((env["k"], env.get("d", {})))
                if env["k"] == "hello":
                    self.send(self.info)
                elif env["k"] == "ask":
                    self.send({"t": "decision", "askId": 1, "decision": self.decide})
        except (OSError, ValueError):
            pass

    def kinds(self):
        return [k for k, _ in self.got]

    def close(self):
        self.s.close()


class TestRemoteTransport(unittest.TestCase):
    """A board on the internet dials in to the bridge's WebSocket (what the
    Cloudflare Tunnel publishes), instead of the bridge finding it."""
    _until = TestStreamTransports._until
    _req = TestStreamTransports._req

    def setUp(self):
        for name, val in (("HANDSHAKE_S", 2), ("RETRY_S", 0.2)):
            p = mock.patch.object(bb, name, val)
            p.start()
            self.addCleanup(p.stop)

    def _remote(self):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        self.rport = s.getsockname()[1]
        s.close()
        link = bb.Link(dict(remote_port=self.rport, token=FakeDevice.TOKEN))
        link.worker = bb.Worker(link, ["remote"])
        threading.Thread(target=lambda: asyncio.run(link.worker.run()), daemon=True).start()
        bb.Handler.link = link
        httpd = bb.ThreadingHTTPServer(("127.0.0.1", 0), bb.Handler)
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        self.addCleanup(httpd.server_close)
        self.addCleanup(httpd.shutdown)
        self.port = httpd.server_address[1]
        self._until(lambda: link.remote is not None and link.remote.server is not None)
        return link

    def _board(self, **kw):
        b = FakeRemoteBoard(self.rport, **kw)
        self.addCleanup(b.close)
        return b

    def test_remote_board_carries_events_and_asks(self):
        link = self._remote()
        board = self._board()
        self.assertEqual(board.status, b"101")
        self.assertIn(b"s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", board.accept)  # RFC 6455 example
        self._until(lambda: link.connected)
        self.assertEqual(link.transport, "Remoto")
        self.assertEqual(self._req("POST", "/event", {"running": 1})[0], 202)
        self._until(lambda: ("event", {"running": 1}) in board.got)
        self.assertEqual(self._req("POST", "/ask", {"tool": "Bash"})[0], 200)
        self._until(lambda: self._req("GET", "/decision")[1]["decision"] == "allow")
        self.assertEqual(self._req("GET", "/")[1]["link"], "Remoto")

    def test_wrong_token_gets_nothing(self):
        link = self._remote()
        board = self._board(token="wrong")
        time.sleep(1)
        self.assertFalse(link.connected)
        self.assertEqual(board.got, [])  # not even the hello (it carries the token)

    def test_only_the_device_path_upgrades(self):
        self._remote()
        self.assertEqual(self._board(path="/event").status, b"404")

    def _fw_dir(self, ver="1.5.0"):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        for name, data in (("partitions.bin", b"P" * 3072), ("firmware.bin", b"app!" * 10),
                           ("littlefs.bin", b"fs" * 7)):
            with open(os.path.join(d, name), "wb") as f:
                f.write(data)
        with open(os.path.join(d, "manifest.json"), "w", encoding="utf-8") as f:
            json.dump({"version": ver}, f)
        import hashlib
        return d, hashlib.md5(b"P" * 3072).hexdigest()[:8]

    def test_update_offered_only_to_an_older_board_on_the_same_table(self):
        d, pt = self._fw_dir()
        old = {"ver": "1.4.1", "pt": pt, "ota": 1}
        up = bb.remote_update(old, d)
        self.assertEqual(up["ver"], "1.5.0")
        self.assertEqual([(p["p"], p["f"], p["n"]) for p in up["parts"]],
                         [("fs", "littlefs.bin", 14), ("app", "firmware.bin", 40)])
        import hashlib
        self.assertEqual(up["parts"][1]["md5"], hashlib.md5(b"app!" * 10).hexdigest())
        self.assertIsNone(bb.remote_update(dict(old, ver="1.5.0"), d))   # up to date
        self.assertIsNone(bb.remote_update(dict(old, pt="00000000"), d))  # other table: cable
        self.assertIsNone(bb.remote_update({"ver": "1.4.1", "ota": 1}, d))  # no pt: cable
        self.assertIsNone(bb.remote_update(dict(old, ota=0), d))
        self.assertIsNone(bb.remote_update(old, os.path.join(d, "nada")))

    def _get(self, path, token=FakeDevice.TOKEN):
        c = http.client.HTTPConnection("127.0.0.1", self.rport, timeout=5)
        c.request("GET", path, headers={"X-Buddy-Token": token} if token else {})
        r = c.getresponse()
        out = (r.status, r.read())
        c.close()
        return out

    def test_firmware_is_served_with_the_token_only(self):
        d, _ = self._fw_dir()
        with mock.patch.object(bb, "FW_DIR", d):
            self._remote()
            self.assertEqual(self._get("/fw/firmware.bin"), (200, b"app!" * 10))
            self.assertEqual(self._get("/fw/firmware.bin", token="wrong")[0], 401)
            self.assertEqual(self._get("/fw/firmware.bin", token=None)[0], 401)
            self.assertEqual(self._get("/fw/manifest.json")[0], 404)
            self.assertEqual(self._get("/fw/../buddy.json")[0], 404)

    def test_an_older_remote_board_gets_the_update_once(self):
        d, pt = self._fw_dir()
        with mock.patch.object(bb, "FW_DIR", d):
            link = self._remote()
            board = self._board(info={"ver": "1.4.1", "pt": pt, "ota": 1, "mac": "aa"})
            self._until(lambda: "update" in board.kinds())
            self.assertEqual(dict(board.got)["update"]["ver"], "1.5.0")
            board.close()  # it restarts into the update... or drops and comes back
            again = self._board(info={"ver": "1.4.1", "pt": pt, "ota": 1, "mac": "aa"})
            self._until(lambda: "hello" in again.kinds())
            time.sleep(0.5)
            self.assertNotIn("update", again.kinds())  # not offered twice in a row
            self.assertTrue(link.connected)

    def test_a_board_that_comes_back_replaces_the_stale_socket(self):
        link = self._remote()
        old = self._board()
        self._until(lambda: link.connected)
        ev = {"pj": [["a", 1, 1, 0, "lendo"]]}
        self.assertEqual(self._req("POST", "/event", ev)[0], 202)
        self._until(lambda: ("event", ev) in old.got)
        new = self._board()  # the hotspot dropped; the board dialed in again
        self._until(lambda: ("event", ev) in new.got)  # caught up on the new socket
        self.assertTrue(link.connected)


if __name__ == "__main__":
    unittest.main()
