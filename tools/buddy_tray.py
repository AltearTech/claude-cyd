"""Claude CYD in the Windows notification area (tray), or the Linux top bar.

Keeps buddy_bridge.py running with no console window, shows the link to the
CYD in its icon (orange Clawd = connected, grey = looking for it) and holds the
buddy.json settings behind a small window. Run it with pythonw.exe; the hook
starts it beside the bridge, and a second copy exits at once.

On Linux the icon is an AppIndicator (Ubuntu: gir1.2-ayatanaappindicator3-0.1,
and GNOME's AppIndicator extension) and the windows need python3-tk.

The bridge stays its own process: this app only starts it when it isn't
running, reads its GET / every few seconds (which also keeps it from exiting
idle) and asks it to quit (POST /quit) so new settings take effect.

It also keeps itself up to date from the GitLab repo in buddy.json "repo"
(Updater): one `git ls-remote` every few hours, and only when main moved a
shallow clone and its install_pc.py, which replaces these files and restarts
this app.
"""
import json
import os
import queue
import shutil
import stat
import struct
import subprocess
import sys
import threading
import time
import traceback
import urllib.error
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CLAUDE_DIR = os.path.join(os.path.expanduser("~"), ".claude")
CFG = os.path.join(CLAUDE_DIR, "buddy.json")
LOG = os.path.join(CLAUDE_DIR, "buddy_tray.log")
REPO_DIR = os.path.join(CLAUDE_DIR, "buddy_repo")  # the clone an update installs from
UPDATE_LOG = os.path.join(CLAUDE_DIR, "buddy_update.log")
UPDATE_FIRST_S, UPDATE_EVERY_S, UPDATE_BUSY_S = 120, 6 * 3600, 600  # look soon, then every 6 h
QUIET = 0x08000000 | 0x00004000  # CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS
ICON = os.path.join(HERE, "claude_cyd.ico")
ICON_PNG = os.path.join(HERE, "claude_cyd.png")  # Linux menus and windows
# every window's X class: the dock pairs it with claude-cyd.desktop (StartupWMClass)
# for the icon; Tk's default is the script's name, "Toplevel" for the other windows
WM_CLASS = "Claude-cyd"
ORANGE, GREY, DARK = (230, 117, 65), (140, 140, 140), (90, 90, 90)
RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
RUN_NAME = "ClaudeCYD"
AUTOSTART = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.join(
    os.path.expanduser("~"), ".config"), "autostart", "claude-cyd.desktop")
LOGIN_LABEL = "Iniciar com o Windows" if sys.platform == "win32" else "Iniciar com o sistema"
# windowless children: no console (Windows) / their own session (POSIX), so
# they outlive the hook or app that started them
DETACHED = ({"creationflags": 0x00000008 | 0x08000000 | 0x00000200}  # DETACHED | NO_WINDOW | NEW_GROUP
            if sys.platform == "win32" else {"start_new_session": True})
POLL_S = 3
TRANSPORTS = (("auto", "Automático (cabo, depois WiFi)"),
              ("usb", "Só o cabo USB"), ("wifi", "Só WiFi"))
ROTATIONS = ((1, "Deitada (320×240, cabo USB à direita)"),
             (0, "Em pé (240×320, cabo USB embaixo)"),
             (3, "Deitada, de ponta-cabeça (cabo USB à esquerda)"),
             (2, "Em pé, de ponta-cabeça (cabo USB em cima)"))  # NVS / info "rot"
ROT_NAME = {1: "deitada", 0: "em pé", 3: "deitada, de ponta-cabeça",
            2: "em pé, de ponta-cabeça"}
BATTERY = ((0, "Não tem: fica sempre no cabo (o topo mostra USB)"),
           (1, "Tem bateria (o topo mostra a carga longe do cabo)"),
           (2, "Tem bateria e o fio do carregador no IO35 (mostra carregando na tomada)"),
           (3, "Mede a bateria no IO35 e o carregador no IO22 (carga real, em %)"))
# NVS / info "batt"; 2 and 3 need these firmwares
BATT_SINCE = {2: "1.7.0", 3: "1.8.0"}


# ---- the icon: Clawd, as on the CYD (pixel art, 12 x 7 cells) ---------------
MASCOT = ["..########..", "..#.####.#..", "############", "############",
          "..########..", "..#.#..#.#..", "..#.#..#.#.."]


def clawd_rgba(size, rgb):
    """size x size RGBA, top-down: Clawd in `rgb` on a dark rounded tile (his
    eyes are holes in him, so they show the tile)."""
    px = bytearray(size * size * 4)
    r = max(2, size // 6)
    for y in range(size):
        for x in range(size):
            dx = max(r - x, 0, x - (size - 1 - r))
            dy = max(r - y, 0, y - (size - 1 - r))
            if dx * dx + dy * dy <= r * r:
                px[(y * size + x) * 4:(y * size + x) * 4 + 4] = bytes((26, 26, 26, 255))
    s = max(1, (size * 3 // 4) // 12)
    ox, oy = (size - 12 * s) // 2, (size - 7 * s) // 2
    for row, cells in enumerate(MASCOT):
        for col, ch in enumerate(cells):
            if ch != "#":
                continue
            for y in range(oy + row * s, oy + row * s + s):
                for x in range(ox + col * s, ox + col * s + s):
                    px[(y * size + x) * 4:(y * size + x) * 4 + 4] = bytes(rgb) + b"\xff"
    return px


def png_bytes(size, rgba):
    rows = b"".join(b"\x00" + bytes(rgba[y * size * 4:(y + 1) * size * 4]) for y in range(size))
    chunk = lambda t, d: (struct.pack(">I", len(d)) + t + d
                          + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def write_icon(path, sizes=(16, 20, 24, 32, 48, 64, 128, 256), rgb=ORANGE):
    """A Windows .ico (PNG entries) of Clawd, for the windows and shortcuts."""
    images = [png_bytes(n, clawd_rgba(n, rgb)) for n in sizes]
    out = struct.pack("<HHH", 0, 1, len(sizes))
    offset = 6 + 16 * len(sizes)
    for n, img in zip(sizes, images):
        out += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(img), offset)
        offset += len(img)
    with open(path, "wb") as f:
        f.write(out + b"".join(images))


def write_png(path, size=256, rgb=ORANGE):
    with open(path, "wb") as f:
        f.write(png_bytes(size, clawd_rgba(size, rgb)))


# ---- settings and the bridge (no Win32 here: tests import these) ------------
def log(msg):
    try:
        if os.path.exists(LOG) and os.path.getsize(LOG) > 200_000:
            os.replace(LOG, LOG + ".1")
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(time.strftime("%Y-%m-%d %H:%M:%S ") + msg + "\n")
    except Exception:
        pass


def load_cfg(path=None):
    try:
        with open(path or CFG, "r", encoding="utf-8") as f:
            c = json.load(f)
        return c if isinstance(c, dict) else {}
    except Exception:
        return {}


def save_cfg(changes, path=None):
    """Merge `changes` into buddy.json (a None value removes that key) and
    write it atomically, keeping every other key (token, python, ...)."""
    path = path or CFG
    cfg = load_cfg(path)
    for k, v in changes.items():
        if v is None:
            cfg.pop(k, None)
        else:
            cfg[k] = v
    tmp = "%s.%d.tmp" % (path, os.getpid())
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, path)
    return cfg


def windowless(exe):
    """pythonw.exe beside a python.exe: a console python started without a
    console opens a terminal window (a venv's python.exe is a launcher)."""
    w = os.path.join(os.path.dirname(exe), "pythonw.exe")
    if os.path.basename(exe).lower() == "python.exe" and os.path.isfile(w):
        return w
    return exe


def bridge_python(cfg):
    p = cfg.get("python")
    return windowless(p if isinstance(p, str) and os.path.isfile(p) else sys.executable)


def tray_command():
    return '"%s" "%s"' % (windowless(sys.executable), os.path.abspath(__file__))


def bridge_call(method, path, body=None, timeout=3):
    """(status, json) from the local bridge, or None when nothing listens."""
    cfg = load_cfg()
    url = "http://127.0.0.1:%d%s" % (int(cfg.get("port", 8787) or 8787), path)
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(url, data=data, method=method, headers={
        "X-Buddy-Token": cfg.get("token", ""), "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read().decode("utf-8") or "{}")
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.loads(e.read().decode("utf-8") or "{}")
        except Exception:
            return e.code, {}
    except Exception:
        return None


def spawn_bridge():
    cfg = load_cfg()
    subprocess.Popen([bridge_python(cfg), os.path.join(HERE, "buddy_bridge.py")],
                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, close_fds=True, **DETACHED)


def status_text(st):
    """The bridge's GET / answer -> ("up" | "idle" | "down", a pt-BR line)."""
    if not st or st[0] != 200:
        return "down", "iniciando a ponte com o PC..."
    s = st[1]
    if s.get("connected"):
        dev = s.get("device") or {}
        extra = " · %s" % dev["ip"] if dev.get("ip") else ""
        return "up", "conectada por %s%s" % (s.get("link") or "?", extra)
    return "idle", "procurando a CYD (cabo USB ou WiFi)"


def board_info(st):
    """The connected board's info message from a GET / answer, or {}."""
    if st and st[0] == 200 and st[1].get("connected"):
        return st[1].get("device") or {}
    return {}


def wifi_target(dev):
    """The board's address when it can take an update over WiFi, else None:
    it must already hold the partition table of this PC's images ("pt", 1.5.0
    and later); another table moves the character pack, so the cable it is."""
    import buddy_setup as bs
    same = dev.get("pt") is not None and dev.get("pt") == bs.bundled_layout()
    return dev.get("ip") if dev.get("ota") and dev.get("wifi") == "up" and same else None


PLANS = {"claude_max": "Max", "claude_pro": "Pro", "claude_team": "Team",
         "claude_enterprise": "Enterprise"}


def claude_account(path=None):
    """The account Claude Code is logged in with on this PC (its .claude.json,
    no network): the one whose usage limits the CYD shows. {} if none."""
    base = os.environ.get("CLAUDE_CONFIG_DIR") or os.path.expanduser("~")
    try:
        with open(path or os.path.join(base, ".claude.json"), encoding="utf-8") as f:
            a = json.load(f).get("oauthAccount")
        return a if isinstance(a, dict) else {}
    except Exception:
        return {}


def account_text(a):
    """(name · e-mail, organisation · plan) of the account, in pt-BR."""
    if not a.get("emailAddress"):
        return ("Nenhuma conta logada no Claude Code deste PC",
                "rode claude auth login num terminal")
    who = " · ".join(x for x in (a.get("displayName") or a.get("fullName"),
                                 a["emailAddress"]) if x)
    plan = PLANS.get(a.get("organizationType"))
    org = [x for x in (a.get("organizationName"), plan and "plano " + plan) if x]
    return who, " · ".join(org + ["conta do Claude Code neste PC"])


def initials(a):
    words = (a.get("displayName") or a.get("fullName") or a.get("emailAddress") or "?").split()
    return "".join(w[0] for w in words[:2]).upper()


def board_facts(dev):
    """The eight (label, value) cells of the board card; "-" while unknown."""
    import buddy_setup as bs
    wifi = dev.get("wifi")
    return [("Versão", dev.get("ver") or ("antiga" if dev else "-")),
            ("Tela", ROT_NAME.get(dev.get("rot"), "-")),
            ("Bateria", {0: "no cabo", 1: "tem bateria",
                         2: "bateria e carregador",
                         3: "bateria medida"}.get(dev.get("batt"), "-")),
            ("Atualiza", ("pelo WiFi" if wifi_target(dev) else "pelo cabo") if dev else "-"),
            ("MAC", dev.get("mac") or "-"),
            ("WiFi", dev["ip"] if wifi == "up" and dev.get("ip") else
             {"off": "desligado", "connecting": "conectando"}.get(wifi, "-")),
            ("RAM livre", "%d KB" % (dev["heap"] // 1024) if dev.get("heap") else "-"),
            ("Neste PC", "firmware " + (bs.bundled_version() or "nenhum"))]


def write_desktop(path, name, args=""):
    """A freedesktop launcher (app menu, autostart) that opens this app."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("[Desktop Entry]\nType=Application\nName=%s\nExec=%s%s\nIcon=%s\n"
                "Terminal=false\nCategories=Utility;\nStartupWMClass=%s\n"
                % (name, tray_command().replace("%", "%%"), " " + args if args else "",
                   ICON_PNG, WM_CLASS))


def run_at_login():
    if sys.platform != "win32":
        return os.path.isfile(AUTOSTART)
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as k:
            winreg.QueryValueEx(k, RUN_NAME)
        return True
    except OSError:
        return False


def set_run_at_login(on):
    if sys.platform != "win32":
        if on:
            write_desktop(AUTOSTART, "Claude CYD")
        elif os.path.isfile(AUTOSTART):
            os.remove(AUTOSTART)
        return
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as k:
        if on:
            winreg.SetValueEx(k, RUN_NAME, 0, winreg.REG_SZ, tray_command())
        else:
            try:
                winreg.DeleteValue(k, RUN_NAME)
            except FileNotFoundError:
                pass


def restart_bridge():
    """Ask the bridge to quit; the supervisor starts a fresh one (re-reading
    buddy.json) within a few seconds."""
    bridge_call("POST", "/quit", {})


# the hooks the CYD needs (docs/INSTALACAO.md §3): every status event async,
# plus the synchronous AskUserQuestion one; PermissionRequest stays opt-in
HOOK_EVENTS = ("SessionStart", "UserPromptSubmit", "PreToolUse", "PostToolUse", "Stop",
               "SessionEnd", "Notification", "PostToolUseFailure", "SubagentStart",
               "SubagentStop")


def hook_command():
    """`"<python>" "<this folder>/buddy_hook.py"`: a console python, since the
    synchronous hooks answer Claude on stdout (pythonw.exe has none)."""
    exe = sys.executable
    con = os.path.join(os.path.dirname(exe), "python.exe")
    if os.path.basename(exe).lower() == "pythonw.exe" and os.path.isfile(con):
        exe = con
    hook = os.path.join(HERE, "buddy_hook.py")
    return '"%s" "%s"' % (exe.replace("\\", "/"), hook.replace("\\", "/"))


def ensure_hooks(path=None, cmd=None):
    """Adds to Claude Code's settings.json each CYD hook it lacks (any command
    naming buddy_hook.py counts, whatever its python or path), keeping every
    other key and hook, with a backup first. buddy.json "hooks": false turns
    it off. Returns the events it added to; a settings.json that isn't JSON
    is left alone."""
    if load_cfg().get("hooks") is False:
        return []
    path = path or os.path.join(os.environ.get("CLAUDE_CONFIG_DIR") or CLAUDE_DIR,
                                "settings.json")
    cmd = cmd or hook_command()
    try:
        with open(path, encoding="utf-8") as f:
            settings = json.load(f)
    except FileNotFoundError:
        settings = {}
    if not isinstance(settings, dict) or not isinstance(settings.get("hooks", {}), dict):
        raise ValueError("%s: not a settings object" % path)
    hooks = settings.setdefault("hooks", {})

    def has(event, ask):
        return any("buddy_hook.py" in str(h.get("command", ""))
                   and str(h.get("command", "")).rstrip().endswith(" ask") == ask
                   for e in hooks.get(event) or [] if isinstance(e, dict)
                   for h in e.get("hooks") or [] if isinstance(h, dict))

    added = []
    for ev in HOOK_EVENTS:
        if not has(ev, False):
            hooks.setdefault(ev, []).append(
                {"hooks": [{"type": "command", "command": cmd, "async": True, "timeout": 10}]})
            added.append(ev)
    if not has("PreToolUse", True):
        hooks.setdefault("PreToolUse", []).append(
            {"matcher": "AskUserQuestion",
             "hooks": [{"type": "command", "command": cmd + " ask", "timeout": 600}]})
        added.append("AskUserQuestion")
    if added:
        if os.path.isfile(path):
            shutil.copy2(path, path + time.strftime(".bak-buddy-%Y%m%d-%H%M%S"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        tmp = "%s.%d.tmp" % (path, os.getpid())
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(settings, f, indent=2, ensure_ascii=False)
            f.write("\n")
        os.replace(tmp, path)
    return added


def git(*args, timeout=120):
    """git with no window, at low priority, never asking for a login (the
    Windows credential manager answers, or the call just fails)."""
    r = subprocess.run(("git",) + args, capture_output=True, text=True, timeout=timeout,
                       stdin=subprocess.DEVNULL,
                       env=dict(os.environ, GIT_TERMINAL_PROMPT="0", GCM_INTERACTIVE="never"),
                       creationflags=QUIET if sys.platform == "win32" else 0)
    if r.returncode:
        raise RuntimeError("git %s: %s" % (args[0], r.stderr.strip()[-200:]))
    return r.stdout


def installed_build():
    """manifest.json of the images this PC carries: version, commit, time."""
    import buddy_setup as bs
    try:
        with open(bs.MANIFEST, encoding="utf-8") as f:
            m = json.load(f)
        return m if isinstance(m, dict) else {}
    except Exception:
        return {}


def rmtree(path):
    def force(func, p, _):  # git leaves its objects read-only
        os.chmod(p, stat.S_IWRITE)
        func(p)
    if os.path.isdir(path):
        shutil.rmtree(path, **({"onexc": force} if sys.version_info >= (3, 12) else
                               {"onerror": force}))


def fetch_update(url, have, skip=None):
    """(head, newer): GitLab's main and whether a fresh shallow clone of it now
    sits in REPO_DIR. Costs one small request when main hasn't moved; a clone
    older than what is installed (a PC ahead of GitLab) is not newer."""
    out = git("ls-remote", url, "refs/heads/main", timeout=60).split()
    head = out[0] if out else None
    if not head or head in (have.get("commit"), skip):
        return head, False
    rmtree(REPO_DIR)
    git("clone", "-q", "--depth", "1", "--branch", "main", "--single-branch", url, REPO_DIR,
        timeout=600)
    when = int(git("-C", REPO_DIR, "log", "-1", "--format=%ct").strip())
    return head, when > int(have.get("time") or 0)


class Updater(threading.Thread):
    """Looks for a newer main on GitLab now and then and installs it: its
    install_pc.py replaces this app's files and restarts it. Waits while one
    of our windows is open (the wizard may be writing a board)."""

    def __init__(self, busy):
        super().__init__(daemon=True)
        self.busy = busy
        self.skip = None  # a head already handled in this run: don't fetch it again

    def run(self):
        wait = UPDATE_FIRST_S
        while True:
            time.sleep(wait)
            wait = UPDATE_EVERY_S
            cfg = load_cfg()
            if cfg.get("auto_update") is False or not cfg.get("repo"):
                continue
            if self.busy():
                wait = UPDATE_BUSY_S
                continue
            try:
                head, newer = fetch_update(cfg["repo"], installed_build(), self.skip)
                self.skip = head
                if newer:
                    self.install(cfg, head)
            except Exception as e:
                log("update: %s" % e)

    def install(self, cfg, head):
        log("update: installing %s from GitLab" % head[:8])
        # the console python (pyserial, and the PowerShell calls inherit its
        # hidden console); the output goes to a file: this app gets closed
        py = cfg.get("python") if os.path.isfile(str(cfg.get("python"))) else sys.executable
        with open(UPDATE_LOG, "a", encoding="utf-8") as out:
            out.write(time.strftime("\n== %Y-%m-%d %H:%M:%S ") + head + "\n")
            out.flush()
            subprocess.Popen([py, os.path.join(REPO_DIR, "tools", "install_pc.py"), "--updated"],
                             cwd=REPO_DIR, stdin=subprocess.DEVNULL, stdout=out,
                             stderr=subprocess.STDOUT,
                             env=dict(os.environ, PYTHONIOENCODING="utf-8"),
                             **({"creationflags": QUIET} if sys.platform == "win32" else
                                {"start_new_session": True}))


class Supervisor(threading.Thread):
    """Keeps a bridge running and reports its state every POLL_S."""

    def __init__(self, on_status):
        super().__init__(daemon=True)
        self.on_status = on_status
        self.stopped = threading.Event()
        self._spawned = -1e9

    def run(self):
        while not self.stopped.is_set():
            st = bridge_call("GET", "/")
            if st is None and time.monotonic() - self._spawned > 10:
                self._spawned = time.monotonic()
                try:
                    spawn_bridge()
                except Exception as e:
                    log("spawn failed: %r" % e)
            self.on_status(st)
            self.stopped.wait(POLL_S)


# ---- the tray icon (Win32 through ctypes: no extra packages) ------------------
if sys.platform == "win32":
    import ctypes
    import ctypes.wintypes as wt

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    shell32 = ctypes.WinDLL("shell32", use_last_error=True)
    gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    LRESULT = ctypes.c_ssize_t
    WNDPROC = ctypes.WINFUNCTYPE(LRESULT, wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM)

    class WNDCLASSEXW(ctypes.Structure):
        _fields_ = [("cbSize", wt.UINT), ("style", wt.UINT), ("lpfnWndProc", WNDPROC),
                    ("cbClsExtra", ctypes.c_int), ("cbWndExtra", ctypes.c_int),
                    ("hInstance", wt.HINSTANCE), ("hIcon", wt.HICON),
                    ("hCursor", wt.HANDLE), ("hbrBackground", wt.HBRUSH),
                    ("lpszMenuName", wt.LPCWSTR), ("lpszClassName", wt.LPCWSTR),
                    ("hIconSm", wt.HICON)]

    class GUID(ctypes.Structure):
        _fields_ = [("Data1", wt.DWORD), ("Data2", wt.WORD), ("Data3", wt.WORD),
                    ("Data4", ctypes.c_ubyte * 8)]

    class NOTIFYICONDATAW(ctypes.Structure):
        _fields_ = [("cbSize", wt.DWORD), ("hWnd", wt.HWND), ("uID", wt.UINT),
                    ("uFlags", wt.UINT), ("uCallbackMessage", wt.UINT),
                    ("hIcon", wt.HICON), ("szTip", wt.WCHAR * 128),
                    ("dwState", wt.DWORD), ("dwStateMask", wt.DWORD),
                    ("szInfo", wt.WCHAR * 256), ("uVersion", wt.UINT),
                    ("szInfoTitle", wt.WCHAR * 64), ("dwInfoFlags", wt.DWORD),
                    ("guidItem", GUID), ("hBalloonIcon", wt.HICON)]

    class ICONINFO(ctypes.Structure):
        _fields_ = [("fIcon", wt.BOOL), ("xHotspot", wt.DWORD), ("yHotspot", wt.DWORD),
                    ("hbmMask", wt.HBITMAP), ("hbmColor", wt.HBITMAP)]

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG),
                    ("biPlanes", wt.WORD), ("biBitCount", wt.WORD),
                    ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                    ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG),
                    ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD)]

    user32.DefWindowProcW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
    user32.DefWindowProcW.restype = LRESULT
    user32.RegisterClassExW.argtypes = [ctypes.POINTER(WNDCLASSEXW)]
    user32.RegisterClassExW.restype = wt.ATOM
    user32.CreateWindowExW.argtypes = [wt.DWORD, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD,
                                       ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                       ctypes.c_int, wt.HWND, wt.HMENU, wt.HINSTANCE,
                                       wt.LPVOID]
    user32.CreateWindowExW.restype = wt.HWND
    user32.GetMessageW.argtypes = [ctypes.POINTER(wt.MSG), wt.HWND, wt.UINT, wt.UINT]
    user32.TranslateMessage.argtypes = [ctypes.POINTER(wt.MSG)]
    user32.DispatchMessageW.argtypes = [ctypes.POINTER(wt.MSG)]
    user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
    user32.DestroyWindow.argtypes = [wt.HWND]
    user32.RegisterWindowMessageW.argtypes = [wt.LPCWSTR]
    user32.RegisterWindowMessageW.restype = wt.UINT
    user32.CreatePopupMenu.restype = wt.HMENU
    user32.AppendMenuW.argtypes = [wt.HMENU, wt.UINT, ctypes.c_size_t, wt.LPCWSTR]
    user32.TrackPopupMenu.argtypes = [wt.HMENU, wt.UINT, ctypes.c_int, ctypes.c_int,
                                      ctypes.c_int, wt.HWND, wt.LPVOID]
    user32.DestroyMenu.argtypes = [wt.HMENU]
    user32.SetForegroundWindow.argtypes = [wt.HWND]
    user32.GetCursorPos.argtypes = [ctypes.POINTER(wt.POINT)]
    user32.CreateIconIndirect.argtypes = [ctypes.POINTER(ICONINFO)]
    user32.CreateIconIndirect.restype = wt.HICON
    user32.DestroyIcon.argtypes = [wt.HICON]
    shell32.Shell_NotifyIconW.argtypes = [wt.DWORD, ctypes.POINTER(NOTIFYICONDATAW)]
    gdi32.CreateDIBSection.argtypes = [wt.HDC, ctypes.POINTER(BITMAPINFOHEADER), wt.UINT,
                                       ctypes.POINTER(ctypes.c_void_p), wt.HANDLE,
                                       wt.DWORD]
    gdi32.CreateDIBSection.restype = wt.HBITMAP
    gdi32.CreateBitmap.argtypes = [ctypes.c_int, ctypes.c_int, wt.UINT, wt.UINT,
                                   ctypes.c_void_p]
    gdi32.CreateBitmap.restype = wt.HBITMAP
    gdi32.DeleteObject.argtypes = [wt.HGDIOBJ]
    kernel32.GetModuleHandleW.restype = wt.HMODULE
    kernel32.CreateMutexW.argtypes = [wt.LPVOID, wt.BOOL, wt.LPCWSTR]
    kernel32.CreateMutexW.restype = wt.HANDLE
    user32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
    user32.FindWindowW.restype = wt.HWND

    WM_DESTROY, WM_CLOSE, WM_COMMAND = 0x0002, 0x0010, 0x0111
    WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_RBUTTONUP = 0x0202, 0x0203, 0x0205
    WM_TRAY, WM_REFRESH, WM_OPEN = 0x8001, 0x8002, 0x8003  # WM_APP + n; OPEN wp 1 = wizard
    WM_BALLOON = 0x8004
    NIN_BALLOONUSERCLICK = 0x0405  # WM_USER + 5: the balloon was clicked
    NIM_ADD, NIM_MODIFY, NIM_DELETE = 0, 1, 2
    NIF_MESSAGE, NIF_ICON, NIF_TIP, NIF_INFO = 1, 2, 4, 0x10
    MF_STRING, MF_GRAYED, MF_CHECKED, MF_POPUP, MF_SEPARATOR = 0, 1, 8, 0x10, 0x800
    TPM_RIGHTBUTTON, TPM_NONOTIFY, TPM_RETURNCMD = 0x2, 0x80, 0x100
    ID_SETTINGS, ID_RECONNECT, ID_LOGIN, ID_QUIT, ID_INSTALL, ID_UPDATE, ID_T0 = (
        10, 11, 12, 13, 14, 15, 20)

    def make_icon(rgb):
        """The 32 x 32 tray icon: clawd_rgba() as a Win32 icon."""
        size = 32
        px = clawd_rgba(size, rgb)
        px[0::4], px[2::4] = px[2::4], px[0::4]  # RGBA -> BGRA
        bmi = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), size, -size, 1, 32)
        bits = ctypes.c_void_p()
        color = gdi32.CreateDIBSection(None, ctypes.byref(bmi), 0, ctypes.byref(bits),
                                       None, 0)
        ctypes.memmove(bits, bytes(px), len(px))
        mask = gdi32.CreateBitmap(size, size, 1, 1, (ctypes.c_ubyte * (size * size // 8))())
        icon = user32.CreateIconIndirect(ctypes.byref(ICONINFO(True, 0, 0, mask, color)))
        gdi32.DeleteObject(color)
        gdi32.DeleteObject(mask)
        return icon

    class Tray(threading.Thread):
        """The icon, its tooltip and its menu, on a hidden window with its
        own message loop (Win32 windows belong to the thread that made them).
        Menu choices go to `commands` for the Tk thread, or run here."""

        def __init__(self, commands):
            super().__init__(daemon=True)
            self.commands = commands
            self.hwnd = None
            self.icons = {"up": make_icon(ORANGE), "idle": make_icon(GREY),
                          "down": make_icon(DARK)}
            self.state, self.tip = "down", "iniciando..."
            self.update_label = None  # menu item while an update is waiting
            self._balloon = None      # (title, text) to show on the next refresh
            self._click = "update"    # the command a click on the balloon sends
            self.taskbar_created = None  # messages arrive before run() sets it
            self.ready = threading.Event()
            self._proc = WNDPROC(self._wndproc)  # keep a reference: ctypes callback

        def run(self):
            hinst = kernel32.GetModuleHandleW(None)
            wc = WNDCLASSEXW(ctypes.sizeof(WNDCLASSEXW), 0, self._proc, 0, 0, hinst,
                             None, None, None, None, "ClaudeCydTray", None)
            user32.RegisterClassExW(ctypes.byref(wc))
            self.hwnd = user32.CreateWindowExW(0, "ClaudeCydTray", "Claude CYD", 0, 0, 0, 0,
                                               0, None, None, hinst, None)
            self.taskbar_created = user32.RegisterWindowMessageW("TaskbarCreated")
            self._notify(NIM_ADD)
            self.ready.set()
            msg = wt.MSG()
            while user32.GetMessageW(ctypes.byref(msg), None, 0, 0) > 0:
                user32.TranslateMessage(ctypes.byref(msg))
                user32.DispatchMessageW(ctypes.byref(msg))

        def _notify(self, op):
            nid = NOTIFYICONDATAW()
            nid.cbSize = ctypes.sizeof(NOTIFYICONDATAW)
            nid.hWnd, nid.uID = self.hwnd, 1
            nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP
            nid.uCallbackMessage = WM_TRAY
            nid.hIcon = self.icons[self.state]
            nid.szTip = ("Claude CYD: " + self.tip)[:127]
            b, self._balloon = self._balloon, None
            if b and op == NIM_MODIFY:
                nid.uFlags |= NIF_INFO
                nid.szInfoTitle, nid.szInfo = b[0][:63], b[1][:255]
                nid.dwInfoFlags = 1  # NIIF_INFO
            if not shell32.Shell_NotifyIconW(op, ctypes.byref(nid)) and op == NIM_ADD:
                log("Shell_NotifyIcon(NIM_ADD) failed")

        def set_status(self, state, tip):  # any thread
            self.state, self.tip = state, tip
            if self.hwnd:
                user32.PostMessageW(self.hwnd, WM_REFRESH, 0, 0)

        def balloon(self, title, text, click="update"):  # any thread
            self._balloon, self._click = (title, text), click
            if self.hwnd:
                user32.PostMessageW(self.hwnd, WM_BALLOON, 0, 0)

        def close(self):  # any thread
            if self.hwnd:
                user32.PostMessageW(self.hwnd, WM_CLOSE, 0, 0)

        def _wndproc(self, hwnd, msg, wp, lp):
            try:
                if msg == WM_TRAY:
                    if lp == WM_RBUTTONUP:
                        self._menu()
                    elif lp in (WM_LBUTTONUP, WM_LBUTTONDBLCLK):
                        self.commands.put("settings")
                    elif lp == NIN_BALLOONUSERCLICK:
                        self.commands.put(self._click)
                    return 0
                if msg in (WM_REFRESH, WM_BALLOON):
                    self._notify(NIM_MODIFY)
                    return 0
                if msg == WM_OPEN:  # a second copy asked for a window
                    self.commands.put("install" if wp == 1 else "settings")
                    return 0
                if msg == self.taskbar_created:  # Explorer restarted: icon again
                    self._notify(NIM_ADD)
                    return 0
                if msg == WM_CLOSE:
                    self._notify(NIM_DELETE)
                    user32.DestroyWindow(hwnd)
                    return 0
                if msg == WM_DESTROY:
                    user32.PostQuitMessage(0)
                    return 0
            except Exception:
                log("tray: " + traceback.format_exc())
            return user32.DefWindowProcW(hwnd, msg, wp, lp)

        def _menu(self):
            cur = str(load_cfg().get("transport", "auto")).lower()
            m, sub = user32.CreatePopupMenu(), user32.CreatePopupMenu()
            user32.AppendMenuW(m, MF_STRING | MF_GRAYED, 0, "CYD: " + self.tip)
            user32.AppendMenuW(m, MF_SEPARATOR, 0, None)
            user32.AppendMenuW(m, MF_STRING, ID_SETTINGS, "Configurações...")
            if self.update_label:
                user32.AppendMenuW(m, MF_STRING, ID_UPDATE, self.update_label)
            user32.AppendMenuW(m, MF_STRING, ID_INSTALL, "Instalar numa CYD nova...")
            for i, (key, label) in enumerate(TRANSPORTS):
                user32.AppendMenuW(sub, MF_STRING | (MF_CHECKED if cur == key else 0),
                                   ID_T0 + i, label)
            user32.AppendMenuW(m, MF_POPUP, sub, "Conexão")
            user32.AppendMenuW(m, MF_STRING, ID_RECONNECT, "Reconectar")
            user32.AppendMenuW(m, MF_STRING | (MF_CHECKED if run_at_login() else 0),
                               ID_LOGIN, "Iniciar com o Windows")
            user32.AppendMenuW(m, MF_SEPARATOR, 0, None)
            user32.AppendMenuW(m, MF_STRING, ID_QUIT, "Sair")
            pt = wt.POINT()
            user32.GetCursorPos(ctypes.byref(pt))
            user32.SetForegroundWindow(self.hwnd)  # or the menu won't close on a click away
            cmd = user32.TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD,
                                        pt.x, pt.y, 0, self.hwnd, None)
            user32.PostMessageW(self.hwnd, 0, 0, 0)
            user32.DestroyMenu(m)  # its submenu goes with it
            if cmd == ID_SETTINGS:
                self.commands.put("settings")
            elif cmd == ID_INSTALL:
                self.commands.put("install")
            elif cmd == ID_UPDATE:
                self.commands.put("update")
            elif cmd == ID_RECONNECT:
                threading.Thread(target=restart_bridge, daemon=True).start()
            elif cmd == ID_LOGIN:
                set_run_at_login(not run_at_login())
            elif cmd == ID_QUIT:
                self.commands.put("quit")
            elif ID_T0 <= cmd < ID_T0 + len(TRANSPORTS):
                save_cfg({"transport": TRANSPORTS[cmd - ID_T0][0]})
                threading.Thread(target=restart_bridge, daemon=True).start()

else:
    class Tray(threading.Thread):
        """Linux: the icon and its menu as an AppIndicator, on a Gtk main loop
        of its own thread (Gtk is only ever touched here); balloons are
        notify-send notifications. Without AppIndicator the app still runs:
        no icon, the windows open from the app menu."""

        def __init__(self, commands):
            super().__init__(daemon=True)
            self.commands = commands
            self.state, self.tip = "down", "iniciando..."
            self.update_label = None  # menu item while an update is waiting
            self.ready = threading.Event()
            self.ind = None
            self._shown = None  # what the current menu was built from

        def run(self):
            try:
                import gi
                gi.require_version("Gtk", "3.0")
                gi.require_version("AyatanaAppIndicator3", "0.1")
                from gi.repository import AyatanaAppIndicator3 as AI, GLib, Gtk
                self.GLib, self.Gtk = GLib, Gtk
                icons = os.path.join(CLAUDE_DIR, "buddy_icons")
                os.makedirs(icons, exist_ok=True)
                for st, rgb in (("up", ORANGE), ("idle", GREY), ("down", DARK)):
                    write_png(os.path.join(icons, "claude-cyd-%s.png" % st), 64, rgb)
                self.ind = AI.Indicator.new("claude-cyd", "claude-cyd-down",
                                            AI.IndicatorCategory.APPLICATION_STATUS)
                self.ind.set_icon_theme_path(icons)
                self.ind.set_title("Claude CYD")
                self.ind.set_status(AI.IndicatorStatus.ACTIVE)
                self._refresh()
            except Exception:
                log("tray: no AppIndicator (sudo apt install gir1.2-ayatanaappindicator3-0.1)\n"
                    + traceback.format_exc())
                self.ind = None
                return
            finally:
                self.ready.set()
            Gtk.main()

        def _refresh(self):  # Gtk thread
            self.ind.set_icon_full("claude-cyd-" + self.state, self.tip)
            cur = str(load_cfg().get("transport", "auto")).lower()
            key = (self.tip, self.update_label, cur, run_at_login())
            if key == self._shown:
                return False
            self._shown = key
            Gtk = self.Gtk
            m, sub = Gtk.Menu(), Gtk.Menu()

            def add(menu, label, do=None, check=None, radio=False):
                it = Gtk.CheckMenuItem(label=label) if check is not None else Gtk.MenuItem(label=label)
                if check is not None:
                    it.set_draw_as_radio(radio)
                    it.set_active(check)
                if do:
                    it.connect("activate", lambda _: do())
                else:
                    it.set_sensitive(False)
                menu.append(it)
                return it

            def put(cmd):
                return lambda: self.commands.put(cmd)

            def restart():
                threading.Thread(target=restart_bridge, daemon=True).start()

            def transport(k):
                return lambda: (save_cfg({"transport": k}), restart())

            add(m, "CYD: " + self.tip)
            m.append(Gtk.SeparatorMenuItem())
            self.ind.set_secondary_activate_target(add(m, "Configurações...", put("settings")))
            if self.update_label:
                add(m, self.update_label, put("update"))
            add(m, "Instalar numa CYD nova...", put("install"))
            for k, label in TRANSPORTS:
                add(sub, label, transport(k), check=cur == k, radio=True)
            conn = Gtk.MenuItem(label="Conexão")
            conn.set_submenu(sub)
            m.append(conn)
            add(m, "Reconectar", restart)
            add(m, LOGIN_LABEL, lambda: set_run_at_login(not run_at_login()),
                check=run_at_login())
            m.append(Gtk.SeparatorMenuItem())
            add(m, "Sair", put("quit"))
            m.show_all()
            self.ind.set_menu(m)
            return False

        def set_status(self, state, tip):  # any thread
            self.state, self.tip = state, tip
            if self.ind:
                self.GLib.idle_add(self._refresh)

        def balloon(self, title, text, click="update"):  # any thread
            def show():
                try:  # --action waits for the click (or the notification closing)
                    r = subprocess.run(["notify-send", "-a", "Claude CYD", "-i", ICON_PNG,
                                        "--action=default=Abrir", title, text],
                                       capture_output=True, text=True, timeout=3600)
                except Exception:
                    return
                if r.stdout.strip() == "default":
                    self.commands.put(click)
            threading.Thread(target=show, daemon=True).start()

        def close(self):  # any thread
            if self.ind:
                self.GLib.idle_add(self.Gtk.main_quit)


def one_instance(argv):
    """Linux: the listening socket that makes this the one running copy, or
    None after handing --settings / --install to the copy already running."""
    import socket
    name = "\0ClaudeCydTray-%d" % os.getuid()  # abstract: gone with the process
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        srv.bind(name)
    except OSError:
        srv.close()
        want = "install" if "--install" in argv else "settings" if "--settings" in argv else None
        if want:
            try:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:
                    c.connect(name)
                    c.sendall(want.encode())
            except OSError:
                pass
        return None
    srv.listen(4)
    return srv


def serve_commands(srv, commands):
    """Windows a second copy (a menu shortcut, the installer) asks for."""
    while True:
        try:
            c, _ = srv.accept()
            with c:
                cmd = c.recv(64).decode("ascii", "replace").strip()
            if cmd in ("settings", "install", "quit"):
                commands.put(cmd)
        except OSError:
            return


# ---- the look: the CYD's black and Claude orange, flat cards -----------------
BG, SIDE, CARD, EDGE = "#141414", "#0F0F0F", "#1E1E1E", "#2A2A2A"
TEXT, MUTED, TINT, ACCENT, RED = "#F5F5F5", "#9A9A9A", "#2A1A12", "#E67541", "#F07167"
SANS, MONO = ("Segoe UI", "Consolas") if sys.platform == "win32" else ("Ubuntu", "Ubuntu Mono")


def semi(size):  # Tk on Linux knows only normal / bold, not "Semibold" faces
    return ("Segoe UI Semibold", size) if sys.platform == "win32" else (SANS, size, "bold")


FONT, BOLD = (SANS, 10), semi(10)


def apply_theme(root):
    """Every window of the app in the CYD's colours (ttk "clam" takes them)."""
    from tkinter import ttk
    s = ttk.Style(root)
    s.theme_use("clam")
    s.configure(".", background=BG, foreground=TEXT, fieldbackground=CARD, bordercolor=EDGE,
                lightcolor=EDGE, darkcolor=EDGE, troughcolor=EDGE, focuscolor=ACCENT,
                selectbackground=TINT, selectforeground=TEXT, insertcolor=TEXT, font=FONT,
                arrowcolor=TEXT)
    s.map(".", foreground=[("disabled", "#5A5A5A")])
    for pre, bg in (("", BG), ("Card.", CARD), ("Side.", SIDE)):
        s.configure(pre + "TFrame", background=bg)
        s.configure(pre + "TLabel", background=bg, foreground=TEXT)
        s.configure(pre + "Muted.TLabel", background=bg, foreground=MUTED)
        for kind in ("TRadiobutton", "TCheckbutton"):
            s.configure(pre + kind, background=bg, foreground=TEXT, indicatorbackground=BG,
                        indicatorforeground=ACCENT, upperbordercolor=MUTED,
                        lowerbordercolor=MUTED)
            s.map(pre + kind, background=[("active", bg)],
                  indicatorbackground=[("pressed", TINT), ("selected", BG)])
    s.configure("Title.TLabel", font=semi(13))
    s.configure("Chip.TLabel", background=TINT, foreground=ACCENT, padding=(10, 3))
    s.configure("ChipOff.TLabel", background=EDGE, foreground=MUTED, padding=(10, 3))
    for name, bg, fg, hover, down in (("TButton", CARD, TEXT, "#262626", EDGE),
                                      ("Accent.TButton", ACCENT, "#1A0D06", "#F0874F", "#C9602F"),
                                      ("Nav.TButton", SIDE, MUTED, "#1A1A1A", "#1A1A1A"),
                                      ("NavOn.TButton", TINT, ACCENT, TINT, TINT)):
        edge = "#3A3A3A" if name == "TButton" else bg
        s.configure(name, background=bg, foreground=fg, bordercolor=edge, lightcolor=bg,
                    darkcolor=bg, padding=(14, 6) if name[:3] == "Nav" else (12, 5),
                    anchor="w" if name[:3] == "Nav" else "center",
                    font=BOLD if name == "Accent.TButton" else FONT)
        s.map(name, background=[("pressed", down), ("active", hover)],
              lightcolor=[("pressed", down), ("active", hover)],
              darkcolor=[("pressed", down), ("active", hover)],
              foreground=[("active", TEXT if name == "Nav.TButton" else fg)])
    s.configure("TEntry", fieldbackground=CARD, foreground=TEXT, bordercolor="#3A3A3A",
                lightcolor=CARD, darkcolor=CARD, padding=4)
    s.configure("TCombobox", fieldbackground=CARD, background=CARD, foreground=TEXT,
                bordercolor="#3A3A3A", lightcolor=CARD, darkcolor=CARD)
    s.map("TCombobox", fieldbackground=[("readonly", CARD)], foreground=[("readonly", TEXT)],
          selectbackground=[("readonly", CARD)], selectforeground=[("readonly", TEXT)])
    for opt, v in (("background", CARD), ("foreground", TEXT), ("selectBackground", TINT),
                   ("selectForeground", ACCENT)):
        root.option_add("*TCombobox*Listbox." + opt, v)
    s.configure("Horizontal.TProgressbar", background=ACCENT, troughcolor=EDGE,
                bordercolor=EDGE, lightcolor=ACCENT, darkcolor=ACCENT)
    root.configure(background=BG)


def card(parent, accent=False):
    """A flat card: 1 px rim (orange for the one thing to act on)."""
    import tkinter as tk
    rim = ACCENT if accent else EDGE
    return tk.Frame(parent, background=CARD, highlightbackground=rim, highlightcolor=rim,
                    highlightthickness=1, padx=14, pady=10)


def draw_clawd(cv, x, y, s, col):
    """Clawd (MASCOT, 12 x 7 cells of s px) on a Tk canvas."""
    for row, cells in enumerate(MASCOT):
        for c, ch in enumerate(cells):
            if ch == "#":
                cv.create_rectangle(x + c * s, y + row * s, x + c * s + s - 1, y + row * s + s - 1,
                                    fill=col, outline=col)


# ---- the settings window (tkinter, on the main thread) ------------------------
class Settings:
    PAGES = (("board", "Placa"), ("account", "Conta"), ("link", "Conexão"),
             ("behavior", "Comportamento"))

    def __init__(self, root, app):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk = tk, ttk
        self.app, self.results = app, queue.Queue()
        self.account = claude_account()
        cfg = load_cfg()
        w = self.win = tk.Toplevel(root, background=BG, class_=WM_CLASS)
        w.title("Claude CYD")
        w.resizable(False, False)
        w.protocol("WM_DELETE_WINDOW", self.close)
        side = ttk.Frame(w, style="Side.TFrame", padding=(8, 14))
        side.grid(row=0, column=0, sticky="ns")
        brand = ttk.Frame(side, style="Side.TFrame")
        brand.grid(row=0, column=0, sticky="w", padx=8, pady=(0, 16))
        cv = tk.Canvas(brand, width=36, height=21, background=SIDE, highlightthickness=0)
        draw_clawd(cv, 0, 0, 3, ACCENT)
        cv.grid(row=0, column=0)
        ttk.Label(brand, text="Claude CYD", style="Side.TLabel",
                  font=semi(11)).grid(row=0, column=1, padx=(8, 0))
        self.nav = {}
        for i, (key, label) in enumerate(self.PAGES):
            self.nav[key] = ttk.Button(side, text=label, style="Nav.TButton", width=16,
                                       command=lambda k=key: self.show(k))
            self.nav[key].grid(row=i + 1, column=0, sticky="ew", pady=1)
        ttk.Button(side, text="+  Nova CYD", style="Nav.TButton", width=16,
                   command=lambda: app.commands.put("install")).grid(
            row=len(self.PAGES) + 1, column=0, sticky="ew", pady=(14, 0))

        main = ttk.Frame(w, padding=(20, 16, 20, 14))
        main.grid(row=0, column=1, sticky="nsew")
        main.columnconfigure(0, weight=1)
        self.pages = {}
        for key, label in self.PAGES:  # stacked in one cell: it fits the tallest
            p = self.pages[key] = ttk.Frame(main)
            p.grid(row=0, column=0, sticky="nsew")
            p.columnconfigure(0, weight=1)
            getattr(self, "page_" + key)(p, cfg)
        foot = ttk.Frame(main)
        foot.grid(row=1, column=0, sticky="ew", pady=(12, 0))
        foot.columnconfigure(0, weight=1)
        self.saved = tk.StringVar()
        ttk.Label(foot, textvariable=self.saved, style="Muted.TLabel").grid(
            row=0, column=0, sticky="e", padx=(0, 10))
        ttk.Button(foot, text="Salvar", command=self.save).grid(row=0, column=1)
        ttk.Button(foot, text="Fechar", command=self.close).grid(row=0, column=2, padx=(6, 0))
        self.show("board")
        self.tick()
        w.lift()
        w.focus_force()

    def show(self, key):
        self.pages[key].tkraise()
        for k, b in self.nav.items():
            b.configure(style="NavOn.TButton" if k == key else "Nav.TButton")

    def title(self, p, text, row=0):
        self.ttk.Label(p, text=text, style="Title.TLabel").grid(row=row, column=0, sticky="w",
                                                                pady=(0, 10))

    def radios(self, parent, row, label, var, options, apply):
        ttk = self.ttk
        ttk.Label(parent, text=label, style="Card.Muted.TLabel").grid(row=row, column=0,
                                                                      sticky="nw", pady=(2, 6))
        f = ttk.Frame(parent, style="Card.TFrame")
        f.grid(row=row, column=1, sticky="w", padx=(10, 0), pady=(0, 6))
        for i, (v, text) in enumerate(options):
            ttk.Radiobutton(f, text=text, value=v, variable=var,
                            style="Card.TRadiobutton").grid(row=i, column=0, sticky="w")
        ttk.Button(parent, text="Aplicar", command=apply).grid(row=row, column=2, sticky="ne",
                                                              padx=(10, 0))

    # -- pages --
    def page_board(self, p, cfg):
        tk, ttk = self.tk, self.ttk
        head = ttk.Frame(p)
        head.grid(row=0, column=0, sticky="ew", pady=(0, 10))
        head.columnconfigure(0, weight=1)
        ttk.Label(head, text="Placa conectada", style="Title.TLabel").grid(row=0, column=0,
                                                                         sticky="w")
        self.chip = ttk.Label(head, style="ChipOff.TLabel")
        self.chip.grid(row=0, column=1, sticky="e")
        # the update offer: shown while the board is older than this PC's images
        up = self.up_card = card(p, accent=True)
        up.columnconfigure(0, weight=1)
        self.up_title, self.up_sub = tk.StringVar(), tk.StringVar()
        ttk.Label(up, textvariable=self.up_title, style="Card.TLabel", font=BOLD).grid(
            row=0, column=0, sticky="w")
        ttk.Label(up, textvariable=self.up_sub, style="Card.Muted.TLabel").grid(
            row=1, column=0, sticky="w")
        ub = ttk.Frame(up, style="Card.TFrame")
        ub.grid(row=0, column=1, rowspan=2, sticky="e", padx=(10, 0))
        self.up_cable = ttk.Button(ub, text="Pelo cabo",
                                   command=lambda: self.app.commands.put("update:cable"))
        self.up_cable.grid(row=0, column=0)
        self.up_wifi = ttk.Button(ub, text="Atualizar pelo WiFi", style="Accent.TButton",
                                  command=lambda: self.app.commands.put("update:wifi"))
        self.up_wifi.grid(row=0, column=1, padx=(6, 0))
        facts = card(p)
        facts.grid(row=2, column=0, sticky="ew", pady=(0, 10))
        self.facts = []
        for i in range(8):
            cell = ttk.Frame(facts, style="Card.TFrame")
            cell.grid(row=i // 4, column=i % 4, sticky="w", pady=(0 if i < 4 else 8, 0))
            lv, vv = tk.StringVar(), tk.StringVar()
            ttk.Label(cell, textvariable=lv, style="Card.Muted.TLabel").grid(sticky="w")
            ttk.Label(cell, textvariable=vv, style="Card.TLabel").grid(sticky="w")
            self.facts.append((lv, vv))
        for c in range(4):
            facts.columnconfigure(c, minsize=128)
        self.account_card(p, 3)
        adj = card(p)
        adj.grid(row=4, column=0, sticky="ew")
        adj.columnconfigure(1, weight=1)
        self.rot, self.rot_known = tk.IntVar(value=1), False
        self.batt, self.batt_known = tk.IntVar(value=0), False
        self.radios(adj, 0, "Tela", self.rot, ROTATIONS, self.apply_rot)
        self.radios(adj, 1, "Bateria", self.batt, BATTERY, self.apply_batt)
        self.board_msg = tk.StringVar()
        ttk.Label(adj, textvariable=self.board_msg, style="Card.Muted.TLabel",
                  wraplength=440).grid(row=2, column=0, columnspan=3, sticky="w")
        ttk.Button(p, text="Resetar e reinstalar...",
                   command=lambda: self.app.commands.put("reinstall")).grid(
            row=5, column=0, sticky="w", pady=(10, 0))

    def account_card(self, p, row):
        tk, ttk, a = self.tk, self.ttk, self.account
        c = card(p)
        c.grid(row=row, column=0, sticky="ew", pady=(0, 10))
        c.columnconfigure(1, weight=1)
        av = tk.Canvas(c, width=36, height=36, background=CARD, highlightthickness=0)
        av.create_oval(1, 1, 35, 35, fill=TINT, outline=TINT)
        av.create_text(18, 18, text=initials(a), fill=ACCENT, font=BOLD)
        av.grid(row=0, column=0, rowspan=2, padx=(0, 12))
        top, sub = account_text(a)
        ttk.Label(c, text=top, style="Card.TLabel", font=BOLD).grid(row=0, column=1, sticky="w")
        ttk.Label(c, text=sub, style="Card.Muted.TLabel").grid(row=1, column=1, sticky="w")

    def page_account(self, p, cfg):
        ttk = self.ttk
        self.title(p, "Conta do Claude")
        self.account_card(p, 1)
        ttk.Label(p, text="Os limites de uso que a CYD mostra (5 horas e semana) são desta "
                  "conta: o bridge pergunta ao Claude Code deste PC. A CYD não guarda conta "
                  "nenhuma, só mostra o que o PC manda. Para trocar de conta, rode "
                  "claude auth login num terminal.", style="Muted.TLabel", wraplength=500,
                  justify="left").grid(row=2, column=0, sticky="w", pady=(0, 14))
        tok = str(cfg.get("token", ""))
        self.token_shown = False
        self.token = self.tk.StringVar(value="•" * len(tok))
        t = card(p)
        t.grid(row=3, column=0, sticky="ew")
        t.columnconfigure(1, weight=1)
        ttk.Label(t, text="Token do PC", style="Card.Muted.TLabel").grid(row=0, column=0,
                                                                         sticky="w")
        ttk.Label(t, textvariable=self.token, style="Card.TLabel",
                  font=(MONO, 10)).grid(row=0, column=1, sticky="w", padx=(10, 10))
        ttk.Button(t, text="Mostrar", command=lambda: self.toggle_token(tok)).grid(
            row=0, column=2)
        ttk.Label(t, text="As placas instaladas por este PC usam este token.",
                  style="Card.Muted.TLabel").grid(row=1, column=0, columnspan=3, sticky="w",
                                                  pady=(6, 0))

    def page_link(self, p, cfg):
        tk, ttk = self.tk, self.ttk
        self.title(p, "Conexão com a CYD")
        con = card(p)
        con.grid(row=1, column=0, sticky="ew", pady=(0, 10))
        self.transport = tk.StringVar(value=str(cfg.get("transport", "auto")).lower())
        for i, (key, label) in enumerate(TRANSPORTS):
            ttk.Radiobutton(con, text=label, value=key, variable=self.transport,
                            style="Card.TRadiobutton").grid(row=i, column=0, columnspan=2,
                                                            sticky="w")
        ttk.Label(con, text="Endereço na rede (opcional)", style="Card.Muted.TLabel").grid(
            row=3, column=0, sticky="w", pady=(10, 0))
        self.device = tk.StringVar(value=str(cfg.get("device", "")))
        ttk.Entry(con, textvariable=self.device, width=26).grid(row=3, column=1, sticky="w",
                                                                pady=(10, 0), padx=(10, 0))
        wifi = card(p)
        wifi.grid(row=2, column=0, sticky="ew")
        ttk.Label(wifi, text="WiFi da CYD (vai pelo cabo USB)", style="Card.TLabel",
                  font=BOLD).grid(row=0, column=0, columnspan=2, sticky="w", pady=(0, 8))
        self.ssid, self.pw = tk.StringVar(), tk.StringVar()
        for r, (label, var, show) in enumerate((("Rede", self.ssid, ""),
                                                ("Senha", self.pw, "•")), start=1):
            ttk.Label(wifi, text=label, style="Card.Muted.TLabel").grid(row=r, column=0,
                                                                        sticky="w", pady=2)
            ttk.Entry(wifi, textvariable=var, width=26, show=show).grid(
                row=r, column=1, sticky="w", padx=(10, 0), pady=2)
        bw = ttk.Frame(wifi, style="Card.TFrame")
        bw.grid(row=3, column=0, columnspan=2, sticky="w", pady=(10, 0))
        ttk.Button(bw, text="Enviar para a CYD", command=self.send_wifi).grid(row=0, column=0)
        ttk.Button(bw, text="Desligar o WiFi", command=lambda: self.send_wifi(off=True)).grid(
            row=0, column=1, padx=(6, 0))
        self.wifi_msg = tk.StringVar()
        ttk.Label(wifi, textvariable=self.wifi_msg, style="Card.Muted.TLabel",
                  wraplength=440).grid(row=4, column=0, columnspan=2, sticky="w", pady=(8, 0))

    def page_behavior(self, p, cfg):
        tk, ttk = self.tk, self.ttk
        self.title(p, "Comportamento")
        beh = card(p)
        beh.grid(row=1, column=0, sticky="ew")
        self.open_sessions = tk.BooleanVar(value=cfg.get("open_sessions", True) is not False)
        self.usage = tk.BooleanVar(value=cfg.get("usage", True) is not False)
        self.tray = tk.BooleanVar(value=cfg.get("tray", True) is not False)
        self.login = tk.BooleanVar(value=run_at_login())
        self.auto_update = tk.BooleanVar(value=cfg.get("auto_update", True) is not False)
        for i, (var, label) in enumerate((
                (self.open_sessions, "Abrir no PC (na placa) abre a sessão no app do Claude"),
                (self.usage, "Mostrar os limites de uso do plano na CYD"),
                (self.tray, "Abrir este app sozinho quando o Claude for usado"),
                (self.login, LOGIN_LABEL),
                (self.auto_update, "Atualizar sozinho pelo GitLab (confere a cada 6 h)"))):
            ttk.Checkbutton(beh, text=label, variable=var, style="Card.TCheckbutton").grid(
                row=i, column=0, sticky="w", pady=2)

    def toggle_token(self, tok):
        self.token_shown = not self.token_shown
        self.token.set(tok if self.token_shown else "•" * len(tok))

    def tick(self):
        st = self.app.last
        state, text = status_text(st)
        self.chip.configure(text=text, style="Chip.TLabel" if state == "up" else "ChipOff.TLabel")
        dev = board_info(st)
        upd = self.app.update
        if upd:
            ip = wifi_target(dev)
            self.up_title.set("Nova versão %s" % upd[1])
            self.up_sub.set("a placa está na %s · o token e o WiFi ficam" % upd[0])
            self.up_wifi.configure(text="Atualizar pelo WiFi" if ip else "Atualizar pelo cabo",
                                   command=lambda: self.app.commands.put(
                                       "update:wifi" if ip else "update:cable"))
            (self.up_cable.grid if ip else self.up_cable.grid_remove)()
            self.up_card.grid(row=1, column=0, sticky="ew", pady=(0, 10))
        else:
            self.up_card.grid_remove()
        for (lv, vv), (label, value) in zip(self.facts, board_facts(dev)):
            lv.set(label)
            vv.set(value)
        if dev and "rot" in dev and not self.rot_known:  # the board's, once
            self.rot.set(dev["rot"])
            self.rot_known = True
        if dev and "batt" in dev and not self.batt_known:
            self.batt.set(dev["batt"])
            self.batt_known = True
        while not self.results.empty():
            target, msg = self.results.get()
            (self.board_msg if target == "board" else self.wifi_msg).set(msg)
        self.win.after(1000, self.tick)

    def apply_rot(self):
        rot = self.rot.get()
        self.apply_board("rot", rot, "/orient", "1.1.0",
                         "A CYD está reiniciando %s." % ROT_NAME[rot], "A tela já está assim.")

    def apply_batt(self):
        import buddy_setup as bs
        on = self.batt.get()
        dev = board_info(self.app.last)
        if on in BATT_SINCE and dev and bs.is_older(dev.get("ver"), BATT_SINCE[on]):
            # an older board drops a 2 / 3 without a word
            self.board_msg.set("Esta placa ainda não tem essa opção: atualize a CYD "
                               "primeiro (versão %s ou mais nova)." % BATT_SINCE[on])
            return
        self.apply_board("batt", on, "/battery", "1.2.0",
                         "Pronto: a CYD %s." % ("mede a carga da bateria" if on == 3 else
                                                "mostra carregando na tomada" if on == 2 else
                                                "conta a carga longe do cabo" if on else
                                                "mostra USB no topo"),
                         "A CYD já está assim.")

    def apply_board(self, key, value, path, since, done, same):
        """Sends one board setting (NVS on the device) through the bridge."""
        dev = board_info(self.app.last)
        if not dev:
            self.board_msg.set("A CYD não está conectada.")
        elif key not in dev:
            self.board_msg.set("Esta placa ainda não tem essa opção: atualize a CYD "
                               "primeiro (versão %s ou mais nova)." % since)
        elif dev[key] == value:
            self.board_msg.set(same)
        else:
            self.board_msg.set("Enviando...")

            def go():
                r = bridge_call("POST", path, {key: value})
                self.results.put(("board", done if r and r[0] == 200 else
                                  "Não deu: a CYD não respondeu (%s)." % (r[0] if r else "sem ponte")))

            threading.Thread(target=go, daemon=True).start()

    def save(self):
        save_cfg({"transport": self.transport.get(),
                  "device": self.device.get().strip() or None,
                  "open_sessions": bool(self.open_sessions.get()),
                  "usage": bool(self.usage.get()),
                  "tray": bool(self.tray.get()),
                  "auto_update": bool(self.auto_update.get())})
        try:
            if bool(self.login.get()) != run_at_login():
                set_run_at_login(bool(self.login.get()))
        except OSError as e:
            log("run key: %r" % e)
        threading.Thread(target=restart_bridge, daemon=True).start()
        self.saved.set("Salvo. Reconectando...")
        self.win.after(4000, lambda: self.saved.set(""))

    def send_wifi(self, off=False):
        body = {"off": True} if off else {"ssid": self.ssid.get(), "pass": self.pw.get()}
        self.wifi_msg.set("Enviando..." if not off else "Desligando...")

        def go():
            r = bridge_call("POST", "/wifi", body, timeout=40)
            if r is None:
                msg = "A ponte com o PC não respondeu."
            elif r[0] == 200 and off:
                msg = "WiFi da CYD desligado."
            elif r[0] == 200:
                ok = r[1].get("wifi") == "up"
                msg = ("A CYD entrou na rede (IP %s)." % r[1].get("ip") if ok else
                       "Senha salva, mas a CYD ainda não entrou: confira a rede e a senha.")
            elif r[0] == 409:
                msg = "Ligue a CYD pelo cabo USB para mandar a senha."
            elif r[0] == 502:
                msg = "A CYD não está conectada."
            else:
                msg = "Erro: %s" % (r[1].get("error") or r[0])
            self.results.put(("wifi", msg))

        threading.Thread(target=go, daemon=True).start()

    def close(self):
        self.app.settings = None
        self.win.destroy()


class Wizard:
    """Installs the system on a new CYD (buddy_setup): find the board, confirm
    it and the token, write it with progress, check it boots. With update=True
    it brings an older board to this PC's version instead, keeping its token
    and WiFi."""

    def __init__(self, root, app, update=False, reinstall=False, via=None):
        import tkinter as tk
        from tkinter import ttk
        import buddy_setup as bs
        self.tk, self.ttk, self.bs, self.app = tk, ttk, bs, app
        self.update_mode, self.reinstall = update, reinstall
        self.q = queue.Queue()  # (kind, payload) from the worker threads
        self.hold = None        # bs.UsbHold while the board's port is ours
        self.busy = False
        w = self.win = tk.Toplevel(root, background=BG, class_=WM_CLASS)
        w.title("Atualizar a CYD" if update else
                "Resetar e reinstalar a CYD" if reinstall else "Instalar numa CYD nova")
        w.resizable(False, False)
        w.protocol("WM_DELETE_WINDOW", self.close)
        self.body = ttk.Frame(w, padding=18)
        self.body.grid(sticky="nsew")
        ip = wifi_target(board_info(app.last)) if via == "wifi" else None
        if ip:  # "Atualizar pelo WiFi" was the click: straight to it
            self.page_wifi(ip)
        else:
            self.page_find(cable=via == "cable")
        self.poll()
        w.lift()
        w.focus_force()

    # -- small layout helpers --
    def clear(self, title):
        for c in self.body.winfo_children():
            c.destroy()
        self.ttk.Label(self.body, text=title, style="Title.TLabel").grid(
            row=0, column=0, sticky="w", pady=(0, 10))
        self.row = 1

    def para(self, text, **kw):
        lbl = self.ttk.Label(self.body, text=text, wraplength=420, justify="left", **kw)
        lbl.grid(row=self.row, column=0, sticky="w", pady=(0, 8))
        self.row += 1
        return lbl

    def logbox_here(self):
        self.logbox = self.tk.Text(self.body, width=58, height=7, font=(MONO, 9),
                                   relief="flat", background=CARD, foreground=MUTED,
                                   insertbackground=TEXT, highlightthickness=1,
                                   highlightbackground=EDGE, padx=8, pady=6)
        self.logbox.grid(row=self.row, column=0, sticky="w", pady=(10, 0))
        self.row += 1

    def buttons(self, *specs):
        """A row of buttons on the right; the last one is the step's main action."""
        bar = self.ttk.Frame(self.body)
        bar.grid(row=self.row, column=0, sticky="e", pady=(10, 0))
        out = []
        for i, (text, cmd) in enumerate(specs):
            b = self.ttk.Button(bar, text=text, command=cmd,
                                style="Accent.TButton" if i == len(specs) - 1 else "TButton")
            b.grid(row=0, column=i, padx=(6 if i else 0, 0))
            out.append(b)
        self.row += 1
        return out

    # -- pages --
    def page_find(self, cable=False):
        self.release()
        if self.update_mode:
            dev = board_info(getattr(self.app, "last", None))
            upd = getattr(self.app, "update", None)
            old = upd[0] if upd else (dev.get("ver") or "?")
            new = self.bs.bundled_version() or "?"
            self.clear("Atualizar a CYD")
            self.para("A placa está na versão %s e este PC tem a %s. A atualização troca "
                      "o firmware e o personagem (só o que mudou) e mantém o token, o WiFi "
                      "e as estatísticas." % (old, new))
            ip = None if cable else wifi_target(dev)
            if ip:
                self.para("Ela está no WiFi (%s): a atualização vai pela rede, sem cabo."
                          % ip)
                self.buttons(("Cancelar", self.close),
                             ("Usar o cabo", lambda: self.page_find(cable=True)),
                             ("Atualizar pelo WiFi", lambda: self.page_wifi(ip)))
                return
            self.para("Ela precisa do cabo USB: ligue a CYD nele. (Pelo WiFi só a partir "
                      "da versão 1.3.0, com o WiFi dela ligado.)", foreground=MUTED)
        elif self.reinstall:
            self.clear("Resetar e reinstalar a CYD")
            self.para("Apaga tudo na placa (WiFi, estatísticas e calibração do toque) e grava "
                      "o sistema de novo, do zero, com o token deste PC. Serve para uma placa "
                      "com problema ou para começar limpo. Ela precisa estar no cabo USB.")
            self.para("Depois, o WiFi dela precisa ser configurado de novo.",
                      foreground=RED)
        else:
            self.clear("Instalar numa CYD nova")
            self.para("Ligue a CYD nova no USB deste PC, com um cabo que passe dados. "
                      "O assistente grava o sistema completo nela (firmware, personagem e "
                      "o token deste PC) e ela já sai conversando com este computador.")
            self.para("Isso apaga tudo o que estiver na placa.", foreground=RED)
        self.port = self.tk.StringVar()
        self.combo = self.ttk.Combobox(self.body, textvariable=self.port, state="readonly",
                                       width=46)
        self.combo.grid(row=self.row, column=0, sticky="w")
        self.row += 1
        self.found = self.para("procurando...")
        gone = self.bs.missing_images()
        if gone:
            self.para("Faltam as imagens do firmware (%s) em %s. Rode o "
                      "tools\\install_pc.py de novo." % (", ".join(gone), self.bs.FW_DIR),
                      foreground=RED)
        _, self.next_btn = self.buttons(("Cancelar", self.close),
                                        ("Avançar", self.page_confirm))
        self.next_btn.state(["disabled"])
        self.scan(bool(gone))

    def scan(self, blocked):
        if not self.win.winfo_exists() or not hasattr(self, "combo") \
                or not self.combo.winfo_exists():
            return
        boards = self.bs.find_boards()
        self.ports = {"%s  ·  %s" % b: b[0] for b in boards}
        self.combo["values"] = list(self.ports)
        if self.port.get() not in self.ports:
            self.port.set(next(iter(self.ports), ""))
        self.found.configure(text=("%d placa(s) no USB" % len(boards)) if boards else
                             "Nenhuma CYD no USB: confira o cabo (de dados) e a porta.")
        self.next_btn.state(["!disabled"] if boards and not blocked else ["disabled"])
        self.win.after(2000, lambda: self.scan(blocked))

    def page_confirm(self):
        port = self.ports.get(self.port.get())
        if not port:
            return
        self.clear("Confirmar a placa")
        self.info = self.para("Lendo a placa em %s..." % port)
        self.token_mode = self.tk.StringVar(value="pc")
        dev = board_info(getattr(self.app, "last", None))
        self.rot = self.tk.IntVar(value=dev.get("rot", 1) if dev.get("rot") in ROT_NAME else 1)
        if not self.update_mode:  # an update keeps the board's token and orientation
            self.ttk.Label(self.body, text="Como a tela vai ficar?",
                           font=(SANS, 9, "bold")).grid(row=self.row, column=0,
                                                              sticky="w", pady=(4, 0))
            self.row += 1
            for v, label in ROTATIONS:
                self.ttk.Radiobutton(self.body, text=label, value=v,
                                     variable=self.rot).grid(row=self.row, column=0, sticky="w")
                self.row += 1
            self.ttk.Label(self.body, text="Token", font=(SANS, 9, "bold")).grid(
                row=self.row, column=0, sticky="w", pady=(8, 0))
            self.row += 1
            self.ttk.Radiobutton(self.body, text="Usar o token deste PC (recomendado)",
                                 value="pc", variable=self.token_mode).grid(
                row=self.row, column=0, sticky="w")
            self.ttk.Radiobutton(self.body, text="Criar um token novo para esta placa "
                                 "(este PC passa a falar só com ela)", value="new",
                                 variable=self.token_mode).grid(row=self.row + 1, column=0,
                                                                sticky="w")
            self.row += 2
        _, self.go_btn = self.buttons(("Voltar", self.page_find),
                                      ("Atualizar" if self.update_mode else "Instalar",
                                       self.page_flash))
        self.go_btn.state(["disabled"])
        self.port_now, self.mac = port, None

        def read():
            try:
                if not self.hold:  # the bridge lets go of the port first
                    self.hold = self.bs.UsbHold().__enter__()
                self.q.put(("mac", self.bs.read_mac(port)))
            except Exception as e:
                self.q.put(("mac", (None, str(e))))

        threading.Thread(target=read, daemon=True).start()

    def page_flash(self):
        tok = (self.bs.new_token() if self.token_mode.get() == "new"
               else load_cfg().get("token") or self.bs.new_token())
        self.clear("Atualizando" if self.update_mode else "Instalando")
        self.step = self.para("preparando...")
        self.bar = self.ttk.Progressbar(self.body, length=400, maximum=100)
        self.bar.grid(row=self.row, column=0, sticky="w")
        self.row += 1
        self.logbox_here()
        self.para("Leva uns 5 minutos. Não tire o cabo.", foreground=MUTED)
        self.busy = True
        port, mac, rot = self.port_now, self.mac, self.rot.get()

        def go():
            prog = lambda i, n, label, pct: self.q.put(("prog", (i, n, label, pct)))
            say = lambda s: self.q.put(("log", s))
            try:
                if self.update_mode:
                    self.bs.update(port, mac, prog, say)
                else:
                    self.bs.install(port, tok, mac, prog, say, rot=rot)
                    if load_cfg().get("token") != tok:  # before the bridge comes back
                        save_cfg({"token": tok})
                self.q.put(("done", None))
            except Exception as e:
                self.q.put(("fail", str(e)))
            finally:
                self.release()

        threading.Thread(target=go, daemon=True).start()

    def page_wifi(self, ip):
        self.clear("Atualizando pelo WiFi")
        self.step = self.para("preparando...")
        self.bar = self.ttk.Progressbar(self.body, length=400, maximum=100)
        self.bar.grid(row=self.row, column=0, sticky="w")
        self.row += 1
        self.logbox_here()
        self.para("Leva 1 ou 2 minutos. Deixe a CYD ligada e no WiFi.", foreground=MUTED)
        self.busy = True
        tok, new = load_cfg().get("token", ""), self.bs.bundled_version()

        def go():
            say = lambda s: self.q.put(("log", s))
            try:
                if self.bs.wifi_update(ip, tok, lambda *p: self.q.put(("prog", p)), say):
                    say("esperando a CYD reiniciar e voltar...")
                    end = time.monotonic() + 90
                    while board_info(self.app.last).get("ver") != new:
                        if time.monotonic() > end:
                            raise self.bs.SetupError("a CYD não voltou em 90 s: veja se a "
                                                     "tela acendeu")
                        time.sleep(2)
                else:
                    say("a CYD já tinha estas imagens")
                self.q.put(("done", None))
            except Exception as e:
                self.q.put(("fail", str(e)))

        threading.Thread(target=go, daemon=True).start()

    def page_done(self, error):
        self.busy = False
        if error is None and self.update_mode:
            self.clear("Pronto!")
            self.para("A CYD foi atualizada para a versão %s e já voltou a conversar com "
                      "este PC." % (self.bs.bundled_version() or "nova"))
            self.buttons(("Concluir", self.close))
        elif error is None:
            self.clear("Pronto!")
            self.para("A CYD está instalada, com a tela %s, e já conversa com este PC pelo "
                      "cabo. Para usar sem cabo, configure o WiFi dela."
                      % ROT_NAME[self.rot.get()])
            self.buttons(("Configurar o WiFi...", lambda: (self.app.commands.put("settings"),
                                                           self.close())),
                         ("Concluir", self.close))
        else:
            self.clear("Não deu certo")
            self.para(error)
            self.para("A placa não estraga com isso: dá para tentar de novo.",
                      foreground=MUTED)
            self.buttons(("Fechar", self.close), ("Tentar de novo", self.page_find))

    def poll(self):
        if not self.win.winfo_exists():
            return
        while not self.q.empty():
            kind, v = self.q.get()
            if kind == "mac":
                mac, size = v
                if mac:
                    self.mac = mac
                    self.info.configure(text="Placa ESP32 em %s · MAC %s · memória %s"
                                        % (self.port_now, mac, size))
                    self.go_btn.state(["!disabled"])
                else:
                    self.info.configure(text="Não consegui falar com a placa. Tire e ligue o "
                                        "cabo; se não der, segure o botão BOOT ao ligar.",
                                        foreground=RED)
            elif kind == "prog":
                i, n, label, pct = v
                self.bar["value"] = min(100, (i * 100 + pct) / n)
                self.step.configure(text="%d de %d · %s · %d%%" % (min(i + 1, n), n, label, pct)
                                    if i < n else "conferindo se a placa liga...")
            elif kind == "log":
                self.logbox.insert("end", v + "\n")
                self.logbox.see("end")
            elif kind == "done":
                self.page_done(None)
            elif kind == "fail":
                self.page_done(v)
        self.win.after(150, self.poll)

    def release(self):
        h, self.hold = self.hold, None
        if h:
            h.__exit__(None, None, None)

    def close(self):
        if self.busy:
            return  # mid-write: the board would be left half written
        threading.Thread(target=self.release, daemon=True).start()
        self.app.wizard = None
        self.win.destroy()


class App:
    def __init__(self):
        self.commands = queue.Queue()
        self.last = None
        self.settings = None
        self.wizard = None
        self.update = None    # (board version, bundled version) while one is due
        self.notified = None  # (mac, version) the balloon was shown for
        self.updated = False  # started by an auto-update: say so once
        self.tray = Tray(self.commands)
        self.sup = Supervisor(self.on_status)
        self.updater = Updater(lambda: self.settings is not None or self.wizard is not None)

    def on_status(self, st):
        """Icon + tooltip, and the update offer: a board reporting an older
        version than the images this PC carries (or none: firmware from before
        versions) gets a balloon once, and a menu item until it is updated."""
        import buddy_setup as bs
        self.last = st
        state, tip = status_text(st)
        dev = (st[1].get("device") or {}) if state == "up" else {}
        new = bs.bundled_version()
        self.update = ((dev.get("ver") or "sem versão", new)
                       if dev and bs.is_older(dev.get("ver"), new) else None)
        self.tray.update_label = ("Atualizar a CYD para a versão %s..." % new
                                  if self.update else None)
        if self.update:
            tip += " · nova versão %s" % new
            key = (dev.get("mac"), dev.get("ver"))
            if key != self.notified:
                self.notified = key
                self.tray.balloon("Nova versão para a CYD",
                                  "A placa está na versão %s e a %s já está neste PC. "
                                  "Clique aqui para atualizar%s (o token e o WiFi ficam)."
                                  % (self.update + (" pelo WiFi, sem cabo"
                                                    if wifi_target(dev) else "",)))
        self.tray.set_status(state, tip)

    def run(self):
        import tkinter as tk
        import buddy_setup as bs
        try:  # the CYD only hears from Claude through these
            added = ensure_hooks()
            if added:
                log("hooks added to settings.json: " + ", ".join(added))
        except Exception as e:
            log("hooks: %r" % e)
        self.tray.start()
        self.tray.ready.wait(5)
        if self.updated:  # a board on an older firmware gets its own balloon next
            self.tray.balloon("Claude CYD atualizado",
                              "A nova versão veio do GitLab (firmware %s neste PC)."
                              % (bs.bundled_version() or "?"), click="settings")
        self.sup.start()
        self.updater.start()
        root = tk.Tk(className=WM_CLASS.lower())  # Tk capitalizes it back
        root.withdraw()
        apply_theme(root)
        try:  # every window of the app: Clawd
            if sys.platform == "win32":
                if not os.path.isfile(ICON):
                    write_icon(ICON)
                root.iconbitmap(default=ICON)
            else:
                if not os.path.isfile(ICON_PNG):
                    write_png(ICON_PNG)
                root._icon = tk.PhotoImage(file=ICON_PNG)  # kept: Tk drops unreferenced images
                root.iconphoto(True, root._icon)
        except Exception as e:
            log("icon: %r" % e)

        def pump():
            while not self.commands.empty():
                cmd = self.commands.get()
                if cmd == "settings":
                    if self.settings:
                        self.settings.win.deiconify()
                        self.settings.win.lift()
                    else:
                        self.settings = Settings(root, self)
                elif cmd in ("install", "reinstall") or cmd.startswith("update"):
                    if self.wizard:
                        self.wizard.win.lift()
                    else:  # "update:wifi" / "update:cable": the board card's buttons
                        self.wizard = Wizard(root, self, update=cmd.startswith("update"),
                                             reinstall=cmd == "reinstall",
                                             via=cmd.partition(":")[2] or None)
                elif cmd == "quit":
                    self.sup.stopped.set()
                    restart_bridge()  # "Sair" stops the bridge too (frees the USB port)
                    self.tray.close()
                    root.after(300, root.destroy)
                    return
            root.after(200, pump)

        root.after(200, pump)
        root.mainloop()


def main(argv=None):
    """`buddy_tray.py [--settings | --install]`: opens the settings window or
    the new-CYD wizard (in the copy already running, if there is one)."""
    argv = sys.argv[1:] if argv is None else argv
    srv = None
    if sys.platform == "win32":
        kernel32.CreateMutexW(None, False, "Local\\ClaudeCydTray")
        if ctypes.get_last_error() == 183:  # ERROR_ALREADY_EXISTS: one is running
            hwnd = user32.FindWindowW("ClaudeCydTray", None)
            if hwnd and ("--settings" in argv or "--install" in argv):
                user32.PostMessageW(hwnd, WM_OPEN, 1 if "--install" in argv else 0, 0)
            return 0
        try:
            ctypes.windll.shcore.SetProcessDpiAwareness(1)  # crisp settings window
        except Exception:
            pass
    elif sys.platform.startswith("linux"):
        srv = one_instance(argv)
        if srv is None:
            return 0
    else:
        print("buddy_tray: Windows and Linux only")
        return 1
    try:
        app = App()
        if srv:
            threading.Thread(target=serve_commands, args=(srv, app.commands),
                             daemon=True).start()
        app.updated = "--updated" in argv
        if "--settings" in argv:
            app.commands.put("settings")
        if "--install" in argv:
            app.commands.put("install")
        app.run()
    except Exception:
        log(traceback.format_exc())
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
