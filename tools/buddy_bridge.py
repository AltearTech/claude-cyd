#!/usr/bin/env python3
"""On-demand bridge: Claude Code hooks -> CYD buddy over USB or WiFi.

buddy_hook.py POSTs a small HTTP surface (POST /event, POST /ask, GET /) to
127.0.0.1, and this bridge relays it to the device over whichever link is
available -- the USB cable, the LAN, or the internet:
a board on a phone's hotspot dials in to a WebSocket on 127.0.0.1:8790
(/device), which a Cloudflare Tunnel publishes (docs/superpowers/plans/
2026-10-28-cyd-remoto.md). All of them carry the same messages: host->device envelopes
{"k":kind,"tok":token,"d":{...}} and device->host JSON {"t":"info"|"open"|
"view",...}; only the framing differs (docs/DESIGN.md §3).

It is spawned by the hook on demand (connection refused -> spawn), uses its
listening port as the single-instance lock, and exits on its own after
IDLE_EXIT_S without any HTTP request -- no autostart entry, no standing drain.

CLI (talks to the running bridge, starting one if needed):
  python buddy_bridge.py status
  python buddy_bridge.py wifi "<ssid>" "<password>"   # over USB only
  python buddy_bridge.py wifi --off
  python buddy_bridge.py remote wss://cyd.example.com/device   # or --off
  python buddy_bridge.py orient virar        # or deitada / em-pe / ...-invertida
  python buddy_bridge.py stop                         # e.g. before flashing
"""
import base64
import glob
import hashlib
import hmac
import json
import os
import re
import struct
import threading
import time

DEVICE_HOST = "claude-cyd.local"  # mDNS name the device announces on WiFi
WIFI_PORT = 8788                  # the device's line-protocol TCP port
LINE_PREFIX = b"@buddy "          # device->host lines on USB / TCP streams

TRANSPORTS = ("usb", "wifi", "remote")  # "auto" order: cable, LAN, internet
# USB-serial bridges a CYD may carry (CH340, CP210x, FTDI, native Espressif);
# other serial devices are never probed, so nothing else gets our JSON.
USB_VIDS = {0x1A86, 0x10C4, 0x0403, 0x303A}

IDLE_EXIT_S = 600     # no HTTP request this long -> exit (Claude idle)
SCAN_WINDOW_S = 90    # connect attempts after start/disconnect, then dormant
DORMANT_GAP_S = 20    # minimum gap between dormant attempts (a LAN try costs
                      # ~nothing; 5 min left a CYD that joined late unseen)
RETRY_S = 5           # gap between attempts while not dormant
PING_S = 30           # stream links: keepalive (the device counts them "up"
                      # for 90 s after the last envelope)
HANDSHAKE_S = 6       # stream links: wait this long for the device's info
                      # reply (covers a boot if opening the port reset it)
USAGE_ASK_S = 180     # plan limits (/usage) asked of Claude Code this often
USAGE_SEND_S = 60     # ... and re-sent this often (a rebooted device catches up)
STUCK_S = 600         # a tool still running this long gets a notice on the device
CLOCK_S = 600         # the PC's time goes to the device this often (and on connect)
WATCH_S = 20          # the watch thread's tick (stuck tools, the clock)
REMOTE_PORT = 8790    # remote boards dial in here (127.0.0.1, behind the tunnel)
REMOTE_PATH = "/device"
REMOTE_AUTH_S = 5     # a board dialing in must send its token this fast
WS_MAX = 16384        # the biggest WebSocket frame taken from a board
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"  # RFC 6455
FW_PATH = "/fw/"      # remote boards download updates here (token header)
FW_FILES = {"firmware.bin": "app", "littlefs.bin": "fs"}  # -> the "update" part
FW_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "buddy_firmware")
# POST path -> envelope kind, key and its values (rot: 1 deitada, 0 em pé,
# 3 / 2 the same upside down -- the TFT rotation)
BOARD_SETTINGS = {"/orient": ("orient", "rot", (0, 1, 2, 3)),
                  "/battery": ("batt", "batt", (0, 1, 2, 3))}
# batt 2: + the charger on IO35; 3: the cell read on IO35, the charger on IO22
ORIENTATIONS = {"deitada": 1, "em-pe": 0, "deitada-invertida": 3, "em-pe-invertida": 2}

CLAUDE_DIR = os.path.join(os.path.expanduser("~"), ".claude")
CFG = os.path.join(CLAUDE_DIR, "buddy.json")
DEVICE_CACHE = os.path.join(CLAUDE_DIR, "buddy_device.json")  # learned WiFi IP
QUEUE_STATE = os.path.join(CLAUDE_DIR, "buddy_queue.json")    # hooks' live sessions
LOCAL_SESSION = re.compile(r"^local_[A-Za-z0-9-]{1,64}$")    # Claude Desktop's rule


SUBS_MAX = 1400   # a "subs" envelope's JSON: inside the device's ENVELOPE_MAX (1536)
SUBS_TILES = 6    # the tiles its subagents screen holds


def subs_body(pj, view, now):
    """The slice of the hook's subagents data (POST /subs, see buddy_hook._subs)
    for the project the device has open: {"p", "c" color, "n" tiles in all,
    "t": up to SUBS_TILES tiles}, start times turned into ages (s), cut to
    SUBS_MAX -- the last tiles' oldest runs first, then whole tiles. A project
    no longer listed gives no tiles (the device goes back)."""
    e = (pj or {}).get(view)
    e = e if isinstance(e, dict) else {}
    src = [t for t in e.get("t") or [] if isinstance(t, list) and len(t) >= 9]
    age = lambda t0: max(0, int(now - t0)) if isinstance(t0, (int, float)) else 0
    tiles = [t[:7] + [age(t[7]), [[r[0], r[1], r[2], age(r[3])] for r in t[8]
                                   if isinstance(r, list) and len(r) >= 4]]
             for t in src[:SUBS_TILES]]
    body = {"p": view, "c": e.get("c", 0), "n": len(src), "t": tiles}
    while tiles and len(json.dumps(body, separators=(",", ":"))) > SUBS_MAX:
        with_runs = [t for t in tiles if t[8]]
        if with_runs:
            with_runs[-1][8].pop()
        else:
            tiles.pop()
    return body


def clock_body(now=None):
    """The "clock" envelope's body: Unix time and the PC's UTC offset (s), so
    the device's resting screen shows the PC's local time."""
    now = time.time() if now is None else now
    return {"t": int(now), "z": int(time.localtime(now).tm_gmtoff)}


def stuck_runs(pj, now, told, after=STUCK_S):
    """Tool calls still running past `after` s in the hook's subagents data
    (POST /subs) -> "ask" bodies for the device's notice, each once: `told`
    keeps the (project, tool, start) already sent and is trimmed to what's
    still running. A session's own call counts only while the session works
    (an interrupted turn never settles its last call)."""
    live = set()
    out = []
    for proj, e in (pj or {}).items():
        for t in (e or {}).get("t") or []:
            if not (isinstance(t, list) and len(t) >= 9) or (t[0] == "m" and not t[4]):
                continue
            for r in t[8] if isinstance(t[8], list) else []:
                if not (isinstance(r, list) and len(r) >= 4 and r[2] == 0
                        and isinstance(r[3], (int, float))):
                    continue
                key = (proj, r[0], r[3])
                live.add(key)
                if now - r[3] >= after and key not in told:
                    told.add(key)
                    out.append({"tool": r[0], "c": r[1], "p": proj,
                                "m": int((now - r[3]) // 60), "ts": int(now * 1000)})
    told &= live
    return out


def watch_loop(link, tick=WATCH_S):
    """Bridge thread: the PC's clock every CLOCK_S, and a notice for each tool
    call that has run past STUCK_S, while a device is attached."""
    told, clocked = set(), -1e9
    while not link.quit:
        envs = []
        if link.connected and link.loop:
            if time.monotonic() - clocked >= CLOCK_S:
                envs.append(make_envelope("clock", link.token, clock_body()))
            with link.subs_lock:
                pj, tok = dict(link.subs), link.subs_tok or link.token
            envs += [make_envelope("ask", tok, b) for b in stuck_runs(pj, time.time(), told)]
        for env in envs:
            try:
                asyncio.run_coroutine_threadsafe(
                    link.worker.send_ask(env), link.loop).result(timeout=4)
                if b'"k":"clock"' in env:
                    clocked = time.monotonic()
            except Exception:
                pass
        time.sleep(tick)


def make_envelope(kind, token, body):
    """Host->device message: {"k","tok","d"} as compact UTF-8 JSON bytes.
    The device validates "tok" and dispatches on "k"."""
    return json.dumps({"k": kind, "tok": token, "d": body},
                      separators=(",", ":")).encode("utf-8")


def parse_line(raw):
    """One line from a stream link -> the device's message dict, or None for
    anything else (the firmware's own debug prints share the USB serial)."""
    raw = raw.strip()
    if not raw.startswith(LINE_PREFIX):
        return None
    try:
        o = json.loads(raw[len(LINE_PREFIX):].decode("utf-8"))
    except Exception:
        return None
    return o if isinstance(o, dict) else None


def transport_order(cfg):
    """buddy.json "transport": "auto" (default) | "usb" | "wifi" |
    a list like ["usb", "wifi"] -> the transports to try, in order."""
    t = cfg.get("transport", "auto")
    if isinstance(t, str):
        t = list(TRANSPORTS) if t in ("", "auto") else [t]
    if not isinstance(t, list):
        return list(TRANSPORTS)
    order = [x for x in (str(v).lower() for v in t) if x in TRANSPORTS]
    return list(dict.fromkeys(order)) or list(TRANSPORTS)


def split_host(addr, default_port):
    """"host", "host:port" or "[v6]:port" -> (host, port)."""
    name, _, port = addr.rpartition(":")
    bare_v6 = ":" in name and not name.endswith("]")  # "fe80::1": no port
    if not name or not port.isdigit() or bare_v6:
        return addr.strip("[]"), default_port
    return name.strip("[]"), int(port)


def load_cfg():
    try:
        with open(CFG, "r", encoding="utf-8") as f:
            c = json.load(f)
        return c if isinstance(c, dict) else {}
    except Exception:
        return {}


def fetch_usage(timeout=40):
    """The plan limits Claude Code's /usage shows, through its SDK control
    protocol: one get_usage request, no prompt (no model call), hooks off (so
    the probe session never reaches the device or any hook). It runs on the
    CLI's own claude.ai login -- the host session's CLAUDE*/ANTHROPIC* env is
    dropped, since a long-lived bridge must not lean on one session's auth.
    Returns the rate_limits dict, or None (no CLI, not logged in, error)."""
    import shutil
    import subprocess  # rare path: keep its import cost off the bridge start
    exe = shutil.which("claude") or os.path.join(
        os.path.expanduser("~"), ".local", "bin",
        "claude.exe" if sys.platform == "win32" else "claude")
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("CLAUDE", "ANTHROPIC"))}
    req = {"type": "control_request", "request_id": "usage",
           "request": {"subtype": "get_usage", "skip_behaviors": True}}
    kw = {"creationflags": 0x08000000} if sys.platform == "win32" else {}  # no window
    try:
        p = subprocess.Popen(
            [exe, "-p", "--input-format", "stream-json", "--output-format",
             "stream-json", "--verbose", "--settings", '{"disableAllHooks": true}'],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, env=env, **kw)
    except OSError:
        return None
    killer = threading.Timer(timeout, p.kill)
    killer.start()
    try:
        p.stdin.write((json.dumps(req) + "\n").encode())
        p.stdin.flush()
        for raw in p.stdout:
            try:
                o = json.loads(raw)
            except ValueError:
                continue
            if o.get("type") == "control_response":
                r = o.get("response") or {}
                r = r.get("response", r)
                rl = r.get("rate_limits") if isinstance(r, dict) else None
                return rl if isinstance(rl, dict) else None
        return None
    except OSError:
        return None
    finally:
        killer.cancel()
        try:
            p.stdin.close()
            p.wait(10)
        except Exception:
            p.kill()


def usage_body(rl, now=None):
    """get_usage's rate_limits -> the device's "usage" envelope body:
    {"s" | "w" | "f": [percent used, seconds to reset (-1 unknown)]} for the
    5-hour session, the week (all models) and the week's Fable window; a
    window Claude doesn't report is left out."""
    import datetime  # rare path
    now = time.time() if now is None else now

    def meter(m):
        if not isinstance(m, dict) or not isinstance(m.get("utilization"), (int, float)):
            return None
        r = m.get("resets_at")
        if isinstance(r, str):  # ISO from the endpoint; numbers are epoch s
            try:
                r = datetime.datetime.fromisoformat(r.replace("Z", "+00:00")).timestamp()
            except ValueError:
                r = None
        secs = max(0, int(r - now)) if isinstance(r, (int, float)) else -1
        return [max(0, min(100, int(m["utilization"]))), secs]  # floor, as /usage

    fable = next((m for m in rl.get("model_scoped") or []
                  if isinstance(m, dict) and "fable" in str(m.get("display_name", "")).lower()),
                 None)
    out = {}
    for k, m in (("s", rl.get("five_hour")), ("w", rl.get("seven_day")), ("f", fable)):
        v = meter(m)
        if v:
            out[k] = v
    return out


def usage_loop(link, fetch=fetch_usage, tick=20):
    """Bridge thread: asks the plan limits every USAGE_ASK_S while a device is
    attached and pushes them every USAGE_SEND_S (the countdowns are recomputed
    at each send, so they stay true between asks)."""
    rl, asked, sent = None, -1e9, -1e9
    while not link.quit:
        now = time.monotonic()
        if link.cfg.get("usage", True) is False:  # turned off in the tray app
            time.sleep(tick)
            continue
        if link.connected and now - asked >= USAGE_ASK_S:
            asked = now
            rl = fetch() or rl  # a failed ask keeps the last answer
            sent = -1e9
        if rl and link.connected and link.loop and now - sent >= USAGE_SEND_S:
            env = make_envelope("usage", link.token, usage_body(rl))
            link.last_usage = env
            try:
                asyncio.run_coroutine_threadsafe(
                    link.worker.send_ask(env), link.loop).result(timeout=4)
                sent = now
            except Exception:
                pass
        time.sleep(tick)


class LatestSlot:
    """Thread-safe latest-wins mailbox. Events are full snapshots, so a
    backlog collapses to the newest — a stale event has zero value."""

    def __init__(self):
        self._lock = threading.Lock()
        self._item = None
        self._loop = None
        self.event = None  # asyncio.Event, created by attach()

    def attach(self, loop):
        """Called by the worker once its asyncio loop exists, so put()
        (HTTP thread) can wake the worker across threads."""
        self._loop = loop
        self.event = asyncio.Event()

    def put(self, item):
        with self._lock:
            self._item = item
        if self._loop is not None:
            self._loop.call_soon_threadsafe(self.event.set)

    def take(self):
        with self._lock:
            item, self._item = self._item, None
        return item


class Link:
    """State shared between the HTTP threads and the transport worker."""

    def __init__(self, cfg=None):
        self.cfg = cfg if cfg is not None else {}
        self.token = self.cfg.get("token", "")
        self.slot = LatestSlot()
        self.connected = False
        self.transport = ""  # "USB" / "WiFi" / "Remoto" while connected
        self.remote = None   # RemoteHub while "remote" is a transport
        self.offered = set()  # (mac, version) updates already offered remotely
        self.info = {}       # the device's last info message
        self.info_seq = 0
        self.info_cv = threading.Condition()
        self.loop = None     # the worker's asyncio loop
        self.worker = None   # Worker, set in main()
        self.last_request = time.monotonic()
        self.quit = False    # POST /quit: exit now
        # the newest event / usage envelopes, replayed on every (re)connect so a
        # CYD just powered on shows the projects at once, not at the next hook
        self.last_event = None
        self.last_usage = None
        self.last_reply = None  # Claude's last answer (POST /reply), same idea
        # the subagents screens: every project's tiles (the hook's POST /subs),
        # the one the device has open ("" = none: it asks with a "view"
        # message) and what was last sent for it
        self.subs, self.subs_tok, self.view, self.subs_sig = {}, "", "", None
        self.subs_lock = threading.Lock()

    def touch(self):
        self.last_request = time.monotonic()

    def push_subs(self):
        """Sends the open project's slice when it changed (any thread; never
        waits on the link)."""
        with self.subs_lock:
            if not self.view:
                return
            sig = json.dumps([self.view, self.subs.get(self.view)], sort_keys=True)
            if sig == self.subs_sig:
                return
            self.subs_sig = sig
            env = make_envelope("subs", self.subs_tok or self.token,
                                subs_body(self.subs, self.view, time.time()))
        if self.connected and self.loop and self.worker:
            asyncio.run_coroutine_threadsafe(self.worker.send_ask(env), self.loop)

    def on_message(self, obj):
        """A device->host message from any transport."""
        if obj.get("t") == "info":
            _remember_ip(obj.get("ip"))  # persisted before anyone is woken
            with self.info_cv:
                self.info = obj
                self.info_seq += 1
                self.info_cv.notify_all()
        elif obj.get("t") == "view":  # the subagents screen opened / closed
            with self.subs_lock:
                self.view, self.subs_sig = str(obj.get("p") or "")[:64], None
            self.push_subs()
        elif obj.get("t") == "open":  # "Abrir no PC" (older firmware: a tile tap)
            if self.cfg.get("open_sessions", True) is not False:
                threading.Thread(target=open_project, args=(str(obj.get("p", "")),),
                                 daemon=True).start()


def _remember_ip(ip):
    """Cache the device's WiFi address, so a later session can find it over
    the LAN even when the USB cable is out."""
    if not ip or not isinstance(ip, str):
        return
    try:
        with open(DEVICE_CACHE, "r", encoding="utf-8") as f:
            if json.load(f).get("ip") == ip:
                return
    except Exception:
        pass
    try:
        with open(DEVICE_CACHE, "w", encoding="utf-8") as f:
            json.dump({"ip": ip}, f)
    except Exception:
        pass


def session_for(project, queue_path=QUEUE_STATE):
    """The Claude Code session id a project's tile stands for, from the hooks'
    live-session list: the one waiting for you, else a working one, else the
    newest (the tile's own order). "" when none is known."""
    try:
        with open(queue_path, "r", encoding="utf-8") as f:
            sessions = (json.load(f).get("sessions") or {}).values()
    except Exception:
        return ""
    mine = [s for s in sessions
            if isinstance(s, dict) and s.get("p") == project and s.get("id")]
    if not mine:
        return ""
    best = max(mine, key=lambda s: (bool(s.get("w")) and not s.get("run"),
                                    bool(s.get("run")), s.get("t", 0)))
    return str(best["id"])


def _desktop_session_dirs():
    # Store build: %LOCALAPPDATA%\Claude-Data\<package>; installer: %APPDATA%\Claude
    # Linux: $XDG_CONFIG_HOME/Claude
    if sys.platform != "win32":
        xdg = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
        return [os.path.join(xdg, "Claude", "claude-code-sessions")]
    la, ra = os.environ.get("LOCALAPPDATA", ""), os.environ.get("APPDATA", "")
    return (glob.glob(os.path.join(la, "Claude-Data", "*", "claude-code-sessions"))
            + [os.path.join(ra, "Claude", "claude-code-sessions")])


def _xdg_open(url):
    import subprocess
    subprocess.Popen(["xdg-open", url], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)


def desktop_session(cli_id, dirs=None):
    """Claude Desktop's own id (local_...) for a Claude Code session id, read
    from the app's session files; "" when the session isn't one of the app's
    (e.g. `claude` in a terminal)."""
    best, at = "", -1
    for d in _desktop_session_dirs() if dirs is None else dirs:
        for path in glob.glob(os.path.join(d, "*", "*", "local_*.json")):
            try:
                with open(path, "r", encoding="utf-8") as f:
                    raw = f.read()
                if cli_id not in raw:
                    continue
                o = json.loads(raw)
            except Exception:
                continue
            sid, act = str(o.get("sessionId", "")), o.get("lastActivityAt", 0)
            if (o.get("cliSessionId") == cli_id and LOCAL_SESSION.match(sid)
                    and isinstance(act, (int, float)) and act > at):
                best, at = sid, act
    return best


def open_project(project, opener=None, queue_path=QUEUE_STATE, dirs=None):
    """The device opened a project's page: show that session in Claude
    Desktop, which comes to the front with it. Returns the link, or "".
    shortcut: Windows (os.startfile) and Linux (xdg-open) app sessions only; a
    terminal session is left alone -- add a terminal focus if needed."""
    opener = opener or getattr(os, "startfile", None) or (
        _xdg_open if sys.platform.startswith("linux") else None)
    cli = session_for(project, queue_path)
    local = desktop_session(cli, dirs) if cli else ""
    if not (opener and local):
        return ""
    # undocumented: the app's own "Continue Last Claude Code Session" action,
    # given a session instead of "last"
    url = "claude://code/continue?session=" + local
    try:
        opener(url)
    except Exception:
        return ""
    return url


# ---- transports --------------------------------------------------------------
import argparse
import asyncio
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class Transport:
    """One way to reach the device. open() finds + connects (False when this
    link isn't available right now), send() delivers one envelope,
    wait_closed() returns when the link drops, close() tears it down."""
    name = "?"
    pings = False  # connectionless links need keepalives to stay "up"

    def __init__(self, link):
        self.link = link

    async def open(self, dormant=False):
        raise NotImplementedError

    async def send(self, env):
        raise NotImplementedError

    async def wait_closed(self):
        raise NotImplementedError

    async def close(self):
        pass


class StreamTransport(Transport):
    """USB serial and WiFi TCP: a line per message both ways. The device only
    speaks after a valid envelope, so open() sends "hello" until the device
    answers with its info line -- proof the right device (and token) is on
    the other end before any event is routed here."""
    pings = True

    def __init__(self, link):
        super().__init__(link)
        self._buf = b""
        self._closed = None  # asyncio.Event

    def _feed(self, data):
        """Bytes from the stream (loop thread) -> device messages."""
        self._buf += data
        *lines, self._buf = self._buf.split(b"\n")
        if len(self._buf) > 4096:  # a runaway line without '\n'
            self._buf = b""
        for raw in lines:
            obj = parse_line(raw)
            if obj is not None:
                self.link.on_message(obj)

    async def _handshake(self):
        hello = make_envelope("hello", self.link.token, {})
        seq = self.link.info_seq
        deadline = time.monotonic() + HANDSHAKE_S
        while time.monotonic() < deadline:
            await self.send(hello)
            for _ in range(15):  # 1.5 s per hello
                if self.link.info_seq != seq:
                    return True
                if self._closed.is_set():
                    return False
                await asyncio.sleep(0.1)
        return False

    async def wait_closed(self):
        await self._closed.wait()


class SerialTransport(StreamTransport):
    """The USB cable (the same CH340 port used for flashing). pyserial is
    only needed when this transport is used. The port is opened with DTR/RTS
    released so the board's auto-reset circuit doesn't reboot it."""
    name = "USB"

    def __init__(self, link):
        super().__init__(link)
        self._ser = None
        self._stop = threading.Event()

    def _candidates(self):
        want = self.link.cfg.get("serial")
        if want:
            return [want]  # an explicit port (or a pyserial URL)
        from serial.tools import list_ports
        return [p.device for p in list_ports.comports() if p.vid in USB_VIDS]

    def _open_port(self, port):
        import serial
        if "://" in port:
            s = serial.serial_for_url(port, do_not_open=True)
        else:
            s = serial.Serial()
            s.port = port
        s.baudrate = 115200
        s.timeout = 0.2
        s.write_timeout = 2
        s.dtr = False  # released before open: no reset pulse on the EN line
        s.rts = False
        s.open()
        return s

    async def open(self, dormant=False):
        try:
            import serial  # noqa: F401
        except ImportError:
            return False
        loop = asyncio.get_running_loop()
        try:
            ports = await loop.run_in_executor(None, self._candidates)
        except Exception:
            return False
        for port in ports:
            try:
                self._ser = await loop.run_in_executor(None, self._open_port,
                                                       port)
            except Exception:
                continue  # busy (a monitor / an upload holds it) or gone
            self._buf, self._closed = b"", asyncio.Event()
            self._stop.clear()
            threading.Thread(target=self._reader, args=(loop,),
                             daemon=True).start()
            if await self._handshake():
                return True
            await self.close()
        return False

    def _reader(self, loop):
        ser, closed = self._ser, self._closed
        try:
            while not self._stop.is_set():
                data = ser.read(ser.in_waiting or 1)
                if data:
                    loop.call_soon_threadsafe(self._feed, data)
        except Exception:
            pass  # unplugged / port error
        loop.call_soon_threadsafe(closed.set)

    async def send(self, env):
        ser = self._ser
        if ser is None:
            raise RuntimeError("not open")
        await asyncio.get_running_loop().run_in_executor(
            None, ser.write, env + b"\n")

    async def close(self):
        self._stop.set()
        ser, self._ser = self._ser, None
        if ser is not None:
            try:
                ser.close()
            except Exception:
                pass
        if self._closed is not None:
            self._closed.set()


class TcpTransport(StreamTransport):
    """WiFi: the device's line-protocol port on the LAN. Tried at buddy.json
    "device" (host or host:port) if set, else the address the device last
    reported (cached), else claude-cyd.local via mDNS."""
    name = "WiFi"

    def __init__(self, link):
        super().__init__(link)
        self._w = None

    def _hosts(self):
        want = self.link.cfg.get("device")
        if want:
            return [split_host(str(want), WIFI_PORT)]
        hosts = []
        try:
            with open(DEVICE_CACHE, "r", encoding="utf-8") as f:
                ip = json.load(f).get("ip")
            if ip:
                hosts.append((ip, WIFI_PORT))
        except Exception:
            pass
        return hosts + [(DEVICE_HOST, WIFI_PORT)]

    async def open(self, dormant=False):
        for host, port in self._hosts():
            try:
                r, w = await asyncio.wait_for(
                    asyncio.open_connection(host, port), timeout=4)
            except Exception:
                continue
            self._w, self._buf, self._closed = w, b"", asyncio.Event()
            asyncio.ensure_future(self._reader(r, self._closed))
            if await self._handshake():
                return True
            await self.close()
        return False

    async def _reader(self, r, closed):
        try:
            while True:
                data = await r.read(4096)
                if not data:
                    break
                self._feed(data)
        except Exception:
            pass
        closed.set()

    async def send(self, env):
        w = self._w
        if w is None:
            raise RuntimeError("not open")
        w.write(env + b"\n")
        await w.drain()

    async def close(self):
        w, self._w = self._w, None
        if w is not None:
            try:
                w.close()
            except Exception:
                pass
        if self._closed is not None:
            self._closed.set()


# ---- remote boards: a minimal WebSocket server (RFC 6455, server side) ------
# Only what a board needs: the upgrade, text frames, ping/pong and close; no
# extensions, no fragmentation (the firmware sends each message whole).
async def http_head(r):
    """(method, path, {lower-case header: value}) of the next request on an
    asyncio stream, or None (nothing in time, or not HTTP)."""
    try:
        head = await asyncio.wait_for(r.readuntil(b"\r\n\r\n"), REMOTE_AUTH_S)
    except Exception:
        return None
    lines = head.decode("latin-1").split("\r\n")
    req = lines[0].split()
    if len(req) < 2:
        return None
    hdr = {}
    for ln in lines[1:]:
        k, _, v = ln.partition(":")
        hdr[k.strip().lower()] = v.strip()
    return req[0], req[1].split("?")[0], hdr


def http_status(w, code, text):
    w.write(("HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
             % (code, text)).encode())


async def ws_accept(r, w, path=REMOTE_PATH, head=None):
    """Answers a WebSocket upgrade for GET `path` on an asyncio stream: True
    once the 101 is out. Anything else gets a 404 and False."""
    head = head or await http_head(r)
    if head is None:
        return False
    method, rpath, hdr = head
    key = hdr.get("sec-websocket-key", "")
    if (method != "GET" or rpath != path
            or "websocket" not in hdr.get("upgrade", "").lower() or not key):
        http_status(w, 404, "Not Found")
        return False
    acc = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()
    w.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
             "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())
    await w.drain()
    return True


def ws_frame(data, op=1):
    """One unmasked server frame (op 1 text, 8 close, 10 pong)."""
    n = len(data)
    if n < 126:
        head = bytes([0x80 | op, n])
    elif n < 65536:
        head = bytes([0x80 | op, 126]) + struct.pack(">H", n)
    else:
        head = bytes([0x80 | op, 127]) + struct.pack(">Q", n)
    return head + data


async def ws_read(r, w):
    """The next text message from a board (its frames are masked), pings
    answered on the way; None when it closes or breaks the rules (unmasked,
    fragmented or oversized: not our firmware)."""
    while True:
        b0, b1 = await r.readexactly(2)
        op, n = b0 & 0x0F, b1 & 0x7F
        if n == 126:
            n = struct.unpack(">H", await r.readexactly(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", await r.readexactly(8))[0]
        if not (b0 & 0x80 and b1 & 0x80) or n > WS_MAX:
            return None
        mask = await r.readexactly(4)
        data = bytes(c ^ mask[i % 4] for i, c in enumerate(await r.readexactly(n)))
        if op == 1:
            return data
        if op == 8:
            return None
        if op == 9:
            w.write(ws_frame(data, 10))


class RemoteHub:
    """Boards on the internet dial in here: the WebSocket server on
    127.0.0.1:remote_port (/device) that the tunnel publishes. A connection is
    handed to the worker only once its first message is {"t":"auth","tok":
    <token>} -- nothing (the token included, in every envelope) goes to a
    socket that hasn't proven it. The newest wins: a board that reconnects
    leaves a stale socket behind, so it replaces the one in use."""

    def __init__(self, link):
        self.link = link
        self.waiting = None  # (reader, writer): authenticated, not yet taken
        self.active = None   # the RemoteTransport in use
        self.server = None

    async def start(self, host, port):
        self.server = await asyncio.start_server(self._client, host, port)

    def _authentic(self, msg):
        try:
            obj = json.loads(msg.decode("utf-8")) if msg else None
        except Exception:
            return False
        tok = self.link.token
        return (isinstance(obj, dict) and obj.get("t") == "auth" and bool(tok)
                and hmac.compare_digest(str(obj.get("tok", "")).encode(), tok.encode()))

    async def _client(self, r, w):
        try:
            head = await http_head(r)
            if head is not None and head[0] == "GET" and head[1].startswith(FW_PATH):
                await self._firmware(head, w)
                return
            ok = await ws_accept(r, w, head=head or ("", "", {}))
            ok = ok and self._authentic(await asyncio.wait_for(ws_read(r, w), REMOTE_AUTH_S))
        except Exception:
            ok = False
        if not ok:
            try:
                w.write(ws_frame(b"", 8))
                w.close()
            except Exception:
                pass
            return
        old, self.waiting = self.waiting, (r, w)
        if old is not None:
            old[1].close()
        if self.active is not None:  # the board came back: drop the stale one
            await self.active.close()

    def take(self):
        c, self.waiting = self.waiting, None
        return c

    async def _firmware(self, head, w):
        """GET /fw/<image> with the token in X-Buddy-Token: a board updating
        over the internet fetches the images this server carries
        (buddy_firmware/, next to this file). Only those two names."""
        _, path, hdr = head
        name, tok = path[len(FW_PATH):], self.link.token
        if not (tok and hmac.compare_digest(hdr.get("x-buddy-token", "").encode(),
                                            tok.encode())):
            http_status(w, 401, "Unauthorized")
        elif name not in FW_FILES or not os.path.isfile(os.path.join(FW_DIR, name)):
            http_status(w, 404, "Not Found")
        else:
            fp = os.path.join(FW_DIR, name)
            w.write(("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                     "Content-Length: %d\r\nConnection: close\r\n\r\n"
                     % os.path.getsize(fp)).encode())
            with open(fp, "rb") as f:
                for chunk in iter(lambda: f.read(16384), b""):
                    w.write(chunk)
                    await w.drain()
        try:
            await w.drain()
            w.close()
        except Exception:
            pass


class RemoteTransport(StreamTransport):
    """The internet: a board that dialed in to RemoteHub. open() takes the
    waiting connection and runs the usual hello / info handshake over it --
    one JSON message per text frame, no "@buddy " prefix."""
    name = "Remoto"

    def __init__(self, link):
        super().__init__(link)
        self._w = None

    async def open(self, dormant=False):
        hub = self.link.remote
        c = hub.take() if hub is not None else None
        if c is None:
            return False
        r, self._w = c
        self._closed = asyncio.Event()
        asyncio.ensure_future(self._reader(r, self._w, self._closed))
        if await self._handshake():
            hub.active = self
            return True
        await self.close()
        return False

    async def _reader(self, r, w, closed):
        try:
            while True:
                msg = await ws_read(r, w)
                if msg is None:
                    break
                try:
                    obj = json.loads(msg.decode("utf-8"))
                except Exception:
                    continue
                if isinstance(obj, dict):
                    self.link.on_message(obj)
        except Exception:
            pass
        closed.set()

    async def send(self, env):
        w = self._w
        if w is None:
            raise RuntimeError("not open")
        w.write(ws_frame(env))
        await w.drain()

    async def close(self):
        hub = self.link.remote
        if hub is not None and hub.active is self:
            hub.active = None
        w, self._w = self._w, None
        if w is not None:
            try:
                w.close()
            except Exception:
                pass
        if self._closed is not None:
            self._closed.set()


def remote_update(info, fw_dir=None):
    """The "update" envelope body for a board on the internet that is older
    than the images in fw_dir (and has their partition table: another one
    moves the character pack, so it needs the cable), else None."""
    import buddy_setup as bs
    fw_dir = fw_dir or FW_DIR
    try:
        with open(os.path.join(fw_dir, "manifest.json"), encoding="utf-8") as f:
            have = json.load(f).get("version")
        with open(os.path.join(fw_dir, "partitions.bin"), "rb") as f:
            layout = hashlib.md5(f.read()).hexdigest()[:8]
    except (OSError, ValueError, AttributeError):
        return None
    if not (have and bs.is_older(info.get("ver"), have) and info.get("pt") == layout
            and info.get("ota")):
        return None
    parts = []
    for name in ("littlefs.bin", "firmware.bin"):  # the character first, as on WiFi
        with open(os.path.join(fw_dir, name), "rb") as f:
            data = f.read()
        parts.append({"p": FW_FILES[name], "f": name, "n": len(data),
                      "md5": hashlib.md5(data).hexdigest()})
    return {"ver": have, "parts": parts}


TRANSPORT_CLASSES = {"usb": SerialTransport, "wifi": TcpTransport, "remote": RemoteTransport}


class Worker:
    """Owns the device side on its own asyncio loop: tries the configured
    transports in order, pumps events over the first that connects, and
    starts over when it drops. Budgeted: RETRY_S between attempts for
    SCAN_WINDOW_S after start/disconnect, then dormant (one attempt per
    DORMANT_GAP_S) while the device stays away."""

    def __init__(self, link, order):
        self.link = link
        self.order = order
        self.transport = None
        self._send_lock = None  # asyncio.Lock, created on the worker's loop

    async def _send(self, t, env):
        """Every write goes through here, one at a time: the pump, asks from
        the HTTP thread and the goodbye can overlap, and a serial port must
        never see two writes at once (pyserial's Windows backend shares one
        OVERLAPPED per port; POSIX could interleave two envelopes)."""
        async with self._send_lock:
            await t.send(env)

    async def send_ask(self, envelope):
        """Deliver one envelope now (asks, WiFi config): the HTTP thread waits
        on this, so it fails fast when nothing is connected."""
        t = self.transport
        if t is None:
            raise RuntimeError("not connected")
        await self._send(t, envelope)

    async def goodbye(self):
        """Tell a stream link we're leaving, so the device doesn't wait out
        its 90 s liveness window before it naps."""
        t = self.transport
        if t is not None and t.pings:
            await self._send(t, make_envelope("bye", self.link.token, {}))

    async def _pump(self, t):
        link = self.link
        ev = link.slot.event
        closed = asyncio.ensure_future(t.wait_closed())
        last_tx = time.monotonic()
        try:
            while not closed.done():
                env = link.slot.take()
                if env is not None:
                    await self._send(t, env)
                    last_tx = time.monotonic()
                    continue
                if t.pings and time.monotonic() - last_tx >= PING_S:
                    await self._send(t, make_envelope("ping", link.token, {}))
                    last_tx = time.monotonic()
                try:
                    await asyncio.wait_for(ev.wait(), timeout=2)
                except asyncio.TimeoutError:
                    pass
                ev.clear()
        finally:
            closed.cancel()

    async def _connect(self, dormant, names=None):
        for name in names or self.order:
            t = TRANSPORT_CLASSES[name](self.link)
            try:
                if await t.open(dormant=dormant):
                    return t
            except Exception:
                pass
            await t.close()
        return None

    async def run(self):
        link = self.link
        self._send_lock = asyncio.Lock()
        link.loop = asyncio.get_running_loop()
        link.slot.attach(link.loop)
        if "remote" in self.order:  # boards on the internet dial in to us
            link.remote = RemoteHub(link)
            try:
                await link.remote.start(
                    str(link.cfg.get("remote_bind", "127.0.0.1")),
                    int(link.cfg.get("remote_port", REMOTE_PORT) or REMOTE_PORT))
            except OSError:
                link.remote = None  # the port is taken: no remote link here
        scan_until = time.monotonic() + SCAN_WINDOW_S
        last_try = last_usb = 0.0
        while True:
            now = time.monotonic()
            dormant = now > scan_until
            if now - last_try >= (DORMANT_GAP_S if dormant else RETRY_S):
                last_try = last_usb = now
                t = await self._connect(dormant)
            elif link.remote is not None and link.remote.waiting is not None:
                t = await self._connect(dormant, ("remote",))  # it just dialed in
            elif dormant and "usb" in self.order and now - last_usb >= RETRY_S:
                # a cable costs no radio time: a CYD plugged in while dormant
                # links within seconds instead of at the next full attempt
                last_usb = now
                t = await self._connect(dormant, ("usb",))
            else:
                await asyncio.sleep(1)
                continue
            if t is None:
                continue
            self.transport = t
            link.transport, link.connected = t.name, True
            with link.subs_lock:  # a board that's just linked asks again if it shows one
                link.view, link.subs_sig = "", None
            try:
                await self._send(t, make_envelope("clock", link.token, clock_body()))
                for env in (link.last_event, link.last_usage, link.last_reply):  # catch it up
                    if env is not None:
                        await self._send(t, env)
                if t.name == "Remoto":  # nobody pushes it from a LAN: offer it once
                    up = remote_update(link.info)
                    key = (link.info.get("mac"), up and up["ver"])
                    if up and key not in link.offered:
                        link.offered.add(key)
                        await self._send(t, make_envelope("update", link.token, up))
                await self._pump(t)
            except Exception:
                pass
            finally:
                self.transport = None
                link.transport, link.connected = "", False
                await t.close()
                # fresh attempt budget after losing the device
                scan_until = time.monotonic() + SCAN_WINDOW_S
                last_try = 0.0


# ---- HTTP surface ------------------------------------------------------------
class Handler(BaseHTTPRequestHandler):
    link = None  # class attr, set in main()

    def log_message(self, *a):  # stay silent (spawned headless by the hook)
        pass

    def _body(self):
        n = int(self.headers.get("Content-Length", 0) or 0)
        return self.rfile.read(n) if n else b""

    def _send(self, code, obj):
        raw = json.dumps(obj).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def _deliver(self, env, timeout=4):
        """Send one envelope right now; True once the transport took it."""
        link = self.link
        if not (link.connected and link.loop):
            return False
        try:
            fut = asyncio.run_coroutine_threadsafe(
                link.worker.send_ask(env), link.loop)
            fut.result(timeout=timeout)
            return True
        except Exception:
            return False

    def do_GET(self):
        self.link.touch()
        self._send(200, {"ok": True, "connected": self.link.connected,
                             "link": self.link.transport,
                             "device": self.link.info})

    def do_POST(self):
        self.link.touch()
        tok = self.headers.get("X-Buddy-Token", "")
        try:
            body = json.loads(self._body().decode("utf-8"))
        except Exception:
            self._send(400, {"ok": False, "error": "bad json"})
            return
        if self.path == "/event":
            # Always accepted: the worker delivers the newest snapshot when it
            # can; a dropped event is healed by the next one.
            env = make_envelope("event", tok, body)
            self.link.last_event = env
            self.link.slot.put(env)
            self._send(202, {"ok": True})
        elif self.path == "/subs":
            # the hook's subagents data; only the open project goes to the device
            pj = body.get("pj") if isinstance(body, dict) else None
            if not isinstance(pj, dict):
                self._send(400, {"ok": False, "error": "pj must be an object"})
                return
            with self.link.subs_lock:
                self.link.subs, self.link.subs_tok = pj, tok
            self.link.push_subs()
            self._send(200, {"ok": True})
        elif self.path == "/reply":
            # Claude's last answer, to read on the device's your-turn screen
            env = make_envelope("reply", tok, body)
            self.link.last_reply = env
            if self.link.connected and self._deliver(env):
                self._send(200, {"ok": True})
            else:
                self._send(202, {"ok": True})  # kept: it goes on the next connect
        elif self.path == "/ask":
            # a permission prompt / question shown as a notice on the device
            # (answered in Claude); a newer one simply replaces it
            if not self.link.connected:
                self._send(502, {"ok": False, "error": "device not connected"})
            elif self._deliver(make_envelope("ask", tok, body)):
                self._send(200, {"ok": True})
            else:
                self._send(502, {"ok": False, "error": "write failed"})
        elif self.path == "/wifi":
            self._wifi(tok, body)
        elif self.path == "/remote":
            self._remote(tok, body)
        elif self.path in BOARD_SETTINGS:
            # the tray app's board settings, kept in the device's NVS:
            # /orient {"rot": 1 deitada | 0 em pé | 3 / 2 upside down} (it
            # restarts into it), /battery {"batt": 1 tem bateria | 2 e o fio do carregador | 0 só no cabo}
            kind, key, values = BOARD_SETTINGS[self.path]
            v = body.get(key)
            if not (isinstance(v, int) and not isinstance(v, bool) and v in values):
                self._send(400, {"ok": False, "error": "%s must be one of %s"
                                 % (key, ", ".join(map(str, values)))})
            elif not self.link.connected:
                self._send(502, {"ok": False, "error": "device not connected"})
            elif self._deliver(make_envelope(kind, tok, {key: v})):
                self._send(200, {"ok": True})
            else:
                self._send(502, {"ok": False, "error": "write failed"})
        elif self.path == "/quit":
            # free the USB port (e.g. to flash); the next hook event respawns
            # a bridge, so this is only a pause
            self._send(200, {"ok": True})
            self.link.quit = True
        else:
            self._send(404, {"ok": False})

    def _wifi(self, tok, body):
        """{"ssid","pass"} -> the device joins that network (credentials go
        over USB only: the LAN link is unencrypted); {"off": true} -> WiFi off and
        forgotten. Answers with the device's WiFi state once it settles."""
        link = self.link
        off = bool(body.get("off"))
        if not link.connected:
            self._send(502, {"ok": False, "error": "device not connected"})
            return
        if not off and link.transport != "USB":
            self._send(409, {"ok": False, "error":
                             "WiFi credentials only go over the USB cable "
                             "(connected via %s)" % link.transport})
            return
        d = {"off": True} if off else {"ssid": str(body.get("ssid", "")),
                                       "pass": str(body.get("pass", ""))}
        if not off and not (1 <= len(d["ssid"].encode("utf-8")) <= 32
                            and len(d["pass"].encode("utf-8")) <= 64):
            self._send(400, {"ok": False, "error":
                             "SSID must be 1-32 bytes, password <= 64"})
            return
        seq = link.info_seq
        if not self._deliver(make_envelope("wifi", tok, d)):
            self._send(502, {"ok": False, "error": "write failed"})
            return
        with link.info_cv:  # "connecting" first; wait for "up" / "off"
            link.info_cv.wait_for(
                lambda: link.info_seq != seq
                and link.info.get("wifi") != "connecting", timeout=25)
            info = dict(link.info)
        self._send(200, {"ok": True, "wifi": info.get("wifi", "?"),
                         "ip": info.get("ip", "")})


    def _remote(self, tok, body):
        """{"url": "wss://host/device"} -> the device dials that server over the
        internet from now on; {"off": true} -> it stops. Answers with the
        device's remote state ("rem" in its info) once it has taken it."""
        link = self.link
        off = bool(body.get("off"))
        url = str(body.get("url", "")).strip()
        if not link.connected:
            self._send(502, {"ok": False, "error": "device not connected"})
            return
        if not off and not (url and len(url) < 128 and " " not in url
                            and re.match(r"^(wss?://)?[A-Za-z0-9.-]+(:\d+)?(/\S*)?$", url)):
            self._send(400, {"ok": False, "error": "url: wss://host[:port][/path]"})
            return
        seq = link.info_seq
        d = {"off": True} if off else {"url": url}
        if not self._deliver(make_envelope("remote", tok, d)):
            self._send(502, {"ok": False, "error": "write failed"})
            return
        with link.info_cv:
            link.info_cv.wait_for(lambda: link.info_seq != seq, timeout=10)
            info = dict(link.info)
        self._send(200, {"ok": True, "remote": info.get("rem", "?")})


# ---- CLI (client of the running bridge) ---------------------------------------
def _client(port, method, path, body=None, timeout=35):
    import http.client
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    c.request(method, path, body=json.dumps(body) if body is not None else None,
              headers={"X-Buddy-Token": load_cfg().get("token", ""),
                       "Content-Type": "application/json"})
    r = c.getresponse()
    out = (r.status, json.loads(r.read().decode("utf-8") or "{}"))
    c.close()
    return out


def _spawn_self():
    import subprocess
    kw = {"stdin": subprocess.DEVNULL, "stdout": subprocess.DEVNULL,
          "stderr": subprocess.DEVNULL, "close_fds": True}
    if sys.platform == "win32":
        # DETACHED_PROCESS | CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP
        kw["creationflags"] = 0x00000008 | 0x08000000 | 0x00000200
    else:
        kw["start_new_session"] = True
    # a console python.exe without a console opens a terminal: use pythonw.exe
    exe, w = sys.executable, os.path.join(os.path.dirname(sys.executable), "pythonw.exe")
    if os.path.basename(exe).lower() == "python.exe" and os.path.isfile(w):
        exe = w
    subprocess.Popen([exe, os.path.abspath(__file__)], **kw)


def _connected_bridge(port, wait_s=75):
    """The running bridge's status, starting one if needed and waiting for
    it to reach the device. None if no bridge could be reached."""
    spawned = False
    deadline = time.monotonic() + wait_s
    while time.monotonic() < deadline:
        try:
            _, st = _client(port, "GET", "/", timeout=5)
            if st.get("connected"):
                return st
        except ConnectionRefusedError:
            if not spawned:
                _spawn_self()
                spawned = True
        except OSError:
            pass
        time.sleep(1)
    try:
        return _client(port, "GET", "/", timeout=5)[1]
    except OSError:
        return None


def cli(argv):
    cfg = load_cfg()
    port = int(cfg.get("port", 8787) or 8787)
    ap = argparse.ArgumentParser(prog="buddy_bridge.py")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status", help="show the link and the device's WiFi state")
    sub.add_parser("stop", help="stop the running bridge (frees the USB port "
                                "for flashing until the next hook event)")
    w = sub.add_parser("wifi", help="give the buddy WiFi credentials (over "
                                    "USB) or turn its WiFi off")
    w.add_argument("ssid", nargs="?")
    w.add_argument("password", nargs="?", default="")
    w.add_argument("--off", action="store_true")
    o = sub.add_parser("orient", help="turn the buddy's screen: " + " | ".join(ORIENTATIONS)
                       + " | virar (180 degrees from where it is)")
    o.add_argument("way", choices=list(ORIENTATIONS) + ["virar"])
    r = sub.add_parser("remote", help="where the buddy dials the server over the "
                                      "internet (wss://host/device), or --off")
    r.add_argument("url", nargs="?")
    r.add_argument("--off", action="store_true")
    a = ap.parse_args(argv)
    if a.cmd == "orient":
        st = _connected_bridge(port)
        if not st or not st.get("connected"):
            print("the buddy isn't reachable (USB / WiFi / remote)")
            return 1
        rot = ORIENTATIONS.get(a.way)
        if rot is None:  # virar: the same orientation, the other way up
            rot = int((st.get("device") or {}).get("rot", 1)) ^ 2
        code, res = _client(port, "POST", "/orient", {"rot": rot})
        if code != 200:
            print("failed: %s" % res.get("error", code))
            return 1
        name = {v: k for k, v in ORIENTATIONS.items()}[rot]
        print("screen: %s (the buddy restarts into it)" % name)
        return 0
    if a.cmd == "remote":
        if not a.off and not a.url:
            ap.error("remote needs a URL (or --off)")
        st = _connected_bridge(port)
        if not st or not st.get("connected"):
            print("the buddy isn't reachable (USB / WiFi) to take the address")
            return 1
        code, res = _client(port, "POST", "/remote",
                            {"off": True} if a.off else {"url": a.url})
        if code != 200:
            print("failed: %s" % res.get("error", code))
            return 1
        print("remote: %s" % res.get("remote"))
        return 0
    if a.cmd == "stop":
        try:
            _client(port, "POST", "/quit", {}, timeout=5)
            print("bridge stopped")
        except OSError:
            print("no bridge running")
        return 0
    if a.cmd == "status":
        # a running bridge answers at once; only start one (and give it a
        # moment to find the buddy) if none is up
        try:
            st = _client(port, "GET", "/", timeout=5)[1]
        except ConnectionRefusedError:
            st = _connected_bridge(port, wait_s=25)
        except OSError:
            st = None
        if st is None:
            print("no bridge could be started on port %d" % port)
            return 1
        if not st.get("connected"):
            print("bridge running; the buddy isn't reachable right now "
                  "(USB / WiFi)")
            return 1
        dev = st.get("device") or {}
        print("link: %s   wifi: %s %s   remoto: %s" % (
            st.get("link"), dev.get("wifi", "?"), dev.get("ip", ""), dev.get("rem", "-")))
        if "heap" in dev:  # the screen draws from what's left after the radios
            print("ram: %d KB livres, maior bloco %d KB"
                  % (dev["heap"] // 1024, dev.get("maxa", 0) // 1024))
        if "lmax" in dev:  # the touch is read once per loop pass
            print("volta mais lenta do loop: %d ms (desde a info anterior)" % dev["lmax"])
        return 0
    if not a.off and not a.ssid:
        ap.error("wifi needs an SSID (or --off)")
    print("waiting for the buddy (plug in the USB cable for WiFi setup)...")
    st = _connected_bridge(port)
    if st is None:
        print("no bridge could be started on port %d" % port)
        return 1
    if not st.get("connected"):
        print("bridge is up but the buddy isn't reachable (USB / WiFi)")
        return 1
    body = {"off": True} if a.off else {"ssid": a.ssid, "pass": a.password}
    code, r = _client(port, "POST", "/wifi", body)
    if code != 200:
        print("failed: %s" % r.get("error", code))
        return 1
    if a.off:
        print("WiFi is off and forgotten")
    elif r.get("wifi") == "up":
        print("joined: %s  (also claude-cyd.local)" % r.get("ip"))
    else:
        print("saved; the buddy is still trying to join (wrong password or "
              "out of range?) -- Settings on the device shows its state")
    return 0


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv and argv[0] in ("status", "wifi", "stop", "remote", "orient"):
        return cli(argv)
    ap = argparse.ArgumentParser(description="CYD buddy bridge (USB/WiFi)")
    ap.add_argument("--port", type=int, default=None)
    ap.add_argument("--listen", default="127.0.0.1",
                    help="bind address; 0.0.0.0 lets other machines drive the "
                         "buddy through this bridge")
    ap.add_argument("--idle-exit", type=float, default=IDLE_EXIT_S)
    ap.add_argument("--serve", action="store_true",
                    help="never exit when Claude goes quiet (a server's systemd "
                         "service: remote boards stay connected)")
    ap.add_argument("--transport", default=None,
                    help="override buddy.json: auto | usb | wifi | remote")
    ap.add_argument("--no-link", action="store_true",
                    help="HTTP surface only, no device link (tests)")
    args = ap.parse_args(argv)
    if args.serve:
        args.idle_exit = float("inf")

    cfg = load_cfg()
    if args.transport:
        cfg["transport"] = args.transport
    link = Link(cfg)
    # The bind IS the single-instance lock: with SO_REUSEADDR off, a second
    # bridge's bind fails and it exits silently (the hook spawns eagerly).
    ThreadingHTTPServer.allow_reuse_address = False
    try:
        httpd = ThreadingHTTPServer(
            (args.listen, args.port or int(cfg.get("port", 8787) or 8787)),
            Handler)
    except OSError:
        return 0  # another bridge is already serving
    Handler.link = link
    threading.Thread(target=httpd.serve_forever, daemon=True).start()

    if not args.no_link:
        worker = Worker(link, transport_order(cfg))
        link.worker = worker
        threading.Thread(target=lambda: asyncio.run(worker.run()),
                         daemon=True).start()
        threading.Thread(target=usage_loop, args=(link,), daemon=True).start()
        threading.Thread(target=watch_loop, args=(link,), daemon=True).start()

    # Exit when Claude has gone quiet (device-absent costs ~zero while events
    # still flow -- the worker sits dormant, radio silent), or on POST /quit.
    while (not link.quit
           and time.monotonic() - link.last_request < args.idle_exit):
        time.sleep(0.5)
    if link.worker and link.loop:
        try:
            asyncio.run_coroutine_threadsafe(link.worker.goodbye(),
                                             link.loop).result(timeout=3)
        except Exception:
            pass
    httpd.shutdown()
    return 0


if __name__ == "__main__":
    sys.exit(main())
