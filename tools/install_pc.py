"""Installs / updates the Claude CYD system on this Windows or Linux PC.

  python tools/install_pc.py [--build DIR] [--pio PATH] [--no-open]
  python tools/install_pc.py --publish [--build DIR]   (before a release commit)
  python3 tools/install_pc.py --server [--host cyd.example.com] [--token T]
      (the dedicated Ubuntu server: no tray; the bridge as a systemd user
      service, boards dial in over the internet through a Cloudflare Tunnel)

Copies the hook, bridge, tray app and board installer into ~/.claude (where
the registered hooks run them), the firmware images for the board wizard into
~/.claude/buddy_firmware (with manifest.json: version, and the commit they came
from), draws the Clawd icon, adds two Start menu shortcuts (Claude CYD /
Instalar numa CYD nova; on Linux the same two entries in the app menu, and
what apt packages are still missing), closes the tray app already running,
stops the bridge and opens the new tray app. On a PC without ~/.claude/buddy.json it also
creates the token and points "python" at this interpreter; "repo" (this
checkout's origin) is where the tray app looks for updates.

Run it with the Python that has pyserial (the bridge and the tray use it).
The firmware images come from <repo>/firmware (committed with each release by
--publish, so no PC has to compile), or from a PlatformIO build: --build, else
$PLATFORMIO_BUILD_DIR/cyd, else <repo>/.pio/build/cyd; a missing LittleFS image
(a full rebuild wipes it) is built with `pio run -t buildfs`.
This script never touches ~/.claude/settings.json: the tray app it opens
adds the CYD hooks that are missing there (buddy_tray.ensure_hooks).
"""
import argparse
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import time
import urllib.parse

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
CLAUDE = os.path.join(os.path.expanduser("~"), ".claude")
FW = os.path.join(CLAUDE, "buddy_firmware")
RELEASE = os.path.join(REPO, "firmware")  # the committed images (--publish)
IMAGES = ("bootloader.bin", "partitions.bin", "firmware.bin", "littlefs.bin")


def windowless(exe):
    w = os.path.join(os.path.dirname(exe), "pythonw.exe")
    return w if os.path.basename(exe).lower() == "python.exe" and os.path.isfile(w) else exe


def firmware_version():
    with open(os.path.join(REPO, "src", "version.h"), encoding="utf-8") as f:
        return re.search(r'#define FW_VERSION "([^"]+)"', f.read()).group(1)


def git(*args):
    """git's output in this checkout, or None (no git, or not a checkout)."""
    try:
        return subprocess.run(("git", "-C", REPO) + args, capture_output=True, text=True,
                              check=True).stdout.strip() or None
    except (OSError, subprocess.CalledProcessError):
        return None


def repo_url():
    """origin without any user:password@ (buddy.json keeps no secret), or None."""
    url = git("remote", "get-url", "origin")
    p = urllib.parse.urlsplit(url or "")
    if p.scheme in ("http", "https") and p.hostname:
        return p._replace(netloc=p.hostname + (":%d" % p.port if p.port else "")).geturl()
    return url


def stamp():
    """{"commit", "time"} of this checkout: the tray's update check compares
    them with GitLab's main (and never installs an older commit)."""
    out = (git("log", "-1", "--format=%H %ct") or "").split()
    return {"commit": out[0], "time": int(out[1])} if len(out) == 2 else {}


def ensure_cfg(token=None):
    """buddy.json: keep what is there; a new PC gets a token and this Python
    (or `token`: the boards' own, so they accept this PC); "repo" follows this
    checkout's origin."""
    path = os.path.join(CLAUDE, "buddy.json")
    try:
        with open(path, encoding="utf-8") as f:
            cfg = json.load(f)
    except (OSError, ValueError):
        cfg = {}
    changed = False
    url = repo_url()
    if url and cfg.get("repo") != url:
        cfg["repo"] = url
        changed = True
        print("atualizações de:", url)
    if token and cfg.get("token") != token:
        cfg["token"] = token
        changed = True
        print("token das placas gravado")
    if not cfg.get("token"):
        cfg["token"] = secrets.token_hex(8)
        changed = True
        print("token novo criado (as placas instaladas por este PC usam ele)")
    if not cfg.get("python"):
        cfg["python"] = sys.executable
        changed = True
        print("python do bridge:", sys.executable)
    if changed:
        with open(path, "w", encoding="utf-8") as f:
            json.dump(cfg, f, indent=2)
    return cfg


def copy_firmware(src, dst, pio, extra=None):
    """The images from `src` (firmware/ or a PlatformIO build) into `dst`
    with manifest.json; the version only moves when every image came along."""
    os.makedirs(dst, exist_ok=True)
    if not os.path.isfile(os.path.join(src, "littlefs.bin")) and pio:
        print("gerando a imagem do personagem (littlefs.bin)...")
        subprocess.run([pio, "run", "-e", "cyd", "-t", "buildfs", "-d", REPO],
                       env=dict(os.environ, PLATFORMIO_BUILD_DIR=os.path.dirname(src)),
                       stdout=subprocess.DEVNULL, check=False)
    missing = [n for n in IMAGES if not os.path.isfile(os.path.join(src, n))]
    if missing:
        print("FALTA em %s: %s (compile com `pio run -e cyd`); versão mantida"
              % (src, ", ".join(missing)))
        return False
    for name in IMAGES:
        shutil.copy2(os.path.join(src, name), os.path.join(dst, name))
        print("firmware:", name)
    try:  # firmware/ says which version its images are; a build is src/version.h
        with open(os.path.join(src, "manifest.json"), encoding="utf-8") as f:
            ver = json.load(f)["version"]
    except (OSError, ValueError, KeyError):
        ver = firmware_version()
    with open(os.path.join(dst, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(dict({"version": ver}, **(extra or {})), f)
    print("versão do firmware:", ver)
    return True


def close_tray():
    """An older copy of the tray app holds its one-instance lock, so the new
    one would exit at once: drop its icon, then end its process."""
    if sys.platform != "win32":  # its socket and icon go with the process
        subprocess.run(["pkill", "-f", "buddy_tray.py"], check=False)
        time.sleep(1)
        return
    import ctypes
    u32 = ctypes.windll.user32
    u32.FindWindowW.restype = ctypes.c_void_p
    h = u32.FindWindowW("ClaudeCydTray", None)
    if h:
        u32.PostMessageW(ctypes.c_void_p(h), 0x0010, 0, 0)  # WM_CLOSE
        time.sleep(1)
    subprocess.run(["powershell", "-NoProfile", "-Command",
                    "Get-CimInstance Win32_Process -Filter \"Name='pythonw.exe'\" | "
                    "Where-Object { $_.CommandLine -like '*buddy_tray.py*' } | "
                    "ForEach-Object { Stop-Process -Id $_.ProcessId -Force }"], check=False)


def shortcuts(py, icon):
    if sys.platform != "win32":
        import buddy_tray
        apps = os.path.join(os.environ.get("XDG_DATA_HOME") or os.path.join(
            os.path.expanduser("~"), ".local", "share"), "applications")
        for name, label, arg in (("claude-cyd.desktop", "Claude CYD", "--settings"),
                                 ("claude-cyd-install.desktop", "Instalar numa CYD nova",
                                  "--install")):
            buddy_tray.write_desktop(os.path.join(apps, name), label, arg)
            print("atalho no menu de aplicativos:", label)
        return
    menu = os.path.join(os.environ["APPDATA"], r"Microsoft\Windows\Start Menu\Programs")
    tray = os.path.join(CLAUDE, "buddy_tray.py")
    for lnk, arg in (("Claude CYD.lnk", "--settings"),
                     ("Instalar numa CYD nova.lnk", "--install")):
        ps = ("$s = (New-Object -ComObject WScript.Shell).CreateShortcut('{lnk}'); "
              "$s.TargetPath = '{py}'; $s.Arguments = '\"{tray}\" {arg}'; "
              "$s.IconLocation = '{icon}'; $s.WorkingDirectory = '{cwd}'; $s.Save()").format(
            lnk=os.path.join(menu, lnk), py=py, tray=tray, arg=arg, icon=icon, cwd=CLAUDE)
        subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=False)
        print("atalho no menu Iniciar:", lnk[:-4])


def linux_check():
    """Report what this Linux still lacks (only reported: the hooks and the
    bridge work without the tray app)."""
    need = []
    try:
        import tkinter  # noqa: F401
    except ImportError:
        need.append("python3-tk")
    try:
        import gi
        gi.require_version("AyatanaAppIndicator3", "0.1")
        from gi.repository import AyatanaAppIndicator3  # noqa: F401
    except (ImportError, ValueError):
        need.append("gir1.2-ayatanaappindicator3-0.1")
    try:
        import esptool  # noqa: F401
    except ImportError:
        if not os.path.isdir(os.path.join(os.path.expanduser("~"), ".platformio", "packages",
                                          "tool-esptoolpy")):
            need.append("esptool")
    if need:
        print("FALTA neste Linux (o app da bandeja / gravar placas): sudo apt install "
              + " ".join(need))
    try:
        import grp
        if grp.getgrnam("dialout").gr_gid not in os.getgroups():
            print("a porta USB da CYD pede o grupo dialout: sudo usermod -aG dialout $USER "
                  "(e saia e entre de novo na sessão)")
    except KeyError:
        pass


UNIT = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.join(
    os.path.expanduser("~"), ".config"), "systemd", "user", "claude-cyd-bridge.service")


def bridge_unit(py, bridge):
    """The systemd user service that keeps the bridge up on a server: --serve
    never exits when Claude goes quiet, so remote boards stay connected."""
    return ("[Unit]\nDescription=Claude CYD bridge (hooks -> boards: USB, WiFi, internet)\n"
            "After=network-online.target\nWants=network-online.target\n\n"
            "[Service]\nExecStart=\"%s\" \"%s\" --serve\nRestart=always\nRestartSec=5\n\n"
            "[Install]\nWantedBy=default.target\n" % (py, bridge))


def tunnel_config(host, home):
    """cloudflared's config.yml: only /device (the boards' WebSocket) and
    /fw/ (their updates, token-gated) reach the bridge; everything else on
    the host answers 404."""
    return ("tunnel: claude-cyd\n"
            "credentials-file: %s/.cloudflared/<ID-DO-TUNEL>.json\n"
            "ingress:\n"
            "  - hostname: %s\n"
            "    path: ^/(device|fw/.+)$\n"
            "    service: http://127.0.0.1:8790\n"
            "  - service: http_status:404\n" % (home, host))


def server_install(host):
    """The bridge as a systemd user service (enabled and started now), and
    what is left to do by hand: linger, the named tunnel, the boards' URL."""
    bridge = os.path.join(CLAUDE, "buddy_bridge.py")
    subprocess.run([sys.executable, bridge, "stop"], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.makedirs(os.path.dirname(UNIT), exist_ok=True)
    with open(UNIT, "w", encoding="utf-8") as f:
        f.write(bridge_unit(sys.executable, bridge))
    print("serviço:", UNIT)
    if shutil.which("systemctl"):
        for args in (["daemon-reload"], ["enable", "claude-cyd-bridge"],
                     ["restart", "claude-cyd-bridge"]):
            r = subprocess.run(["systemctl", "--user"] + args, capture_output=True,
                               text=True)
            if r.returncode:
                print("systemctl --user %s: %s" % (" ".join(args), r.stderr.strip()))
    host = host or "cyd.<seu-dominio>"
    home = os.path.expanduser("~")
    print("""
Falta, uma vez neste servidor:
  1. O serviço rodar sem ninguém logado:
       sudo loginctl enable-linger $USER
  2. O túnel com nome no seu domínio (Cloudflare):
       cloudflared tunnel login
       cloudflared tunnel create claude-cyd
       cloudflared tunnel route dns claude-cyd %(host)s
     e ~/.cloudflared/config.yml (troque <ID-DO-TUNEL> pelo id que o create mostrou):
%(cfg)s
       cloudflared service install        (ou: cloudflared tunnel run claude-cyd)
  3. Cada placa, ligada a um PC por USB ou WiFi com o mesmo token:
       python3 ~/.claude/buddy_bridge.py remote wss://%(host)s/device
  4. O Claude Code logado aqui (os limites do plano): claude auth login
""" % {"host": host, "cfg": "".join("       " + ln + "\n"
                                    for ln in tunnel_config(host, home).splitlines())})


def main(argv=None):
    ap = argparse.ArgumentParser(description="Instala o Claude CYD neste PC")
    env_build = os.environ.get("PLATFORMIO_BUILD_DIR")
    build = os.path.join(env_build, "cyd") if env_build else os.path.join(REPO, ".pio", "build", "cyd")
    ap.add_argument("--build", help="pasta do build do PlatformIO (padrão: as imagens de "
                    "firmware/ do repositório, se houver, senão o build)")
    ap.add_argument("--pio", default=os.environ.get("PIO") or shutil.which("pio")
                    or os.path.join(os.path.dirname(sys.executable), "pio.exe"),
                    help="o executável do PlatformIO (para gerar o littlefs.bin)")
    ap.add_argument("--no-open", action="store_true", help="não abrir o app no fim")
    ap.add_argument("--publish", action="store_true",
                    help="só copiar o build para firmware/ (antes do commit de uma versão)")
    ap.add_argument("--updated", action="store_true", help=argparse.SUPPRESS)  # the tray's auto-update
    ap.add_argument("--server", action="store_true",
                    help="servidor remoto (Ubuntu): sem bandeja; a ponte como serviço "
                         "do systemd para as placas que ligam pela internet")
    ap.add_argument("--host", help="com --server: o endereço público (ex.: cyd.exemplo.com.br)")
    ap.add_argument("--token", help="o token das placas (o do buddy.json do PC que as "
                                    "gravou), para elas aceitarem este servidor")
    a = ap.parse_args(argv)
    pio = a.pio if a.pio and os.path.isfile(a.pio) else None
    if a.publish:
        return 0 if copy_firmware(a.build or build, RELEASE, pio) else 1
    if sys.platform != "win32" and not sys.platform.startswith("linux"):
        sys.exit("este instalador é para Windows ou Linux (o app da bandeja usa a API deles)")
    if a.server and not sys.platform.startswith("linux"):
        sys.exit("--server é para o servidor Ubuntu (systemd)")
    if a.token and not re.fullmatch(r"[0-9A-Za-z]{8,64}", a.token):
        sys.exit("--token: 8 a 64 letras ou dígitos")
    if not a.server:  # a server has no board on a cable
        try:
            import serial  # noqa: F401
        except ImportError:
            sys.exit("este Python não tem pyserial: pip install pyserial (ou use o venv do PlatformIO)")
    os.makedirs(CLAUDE, exist_ok=True)
    cfg = ensure_cfg(a.token)
    for name in ("buddy_hook.py", "buddy_bridge.py", "buddy_tray.py", "buddy_setup.py"):
        shutil.copy2(os.path.join(TOOLS, name), os.path.join(CLAUDE, name))
        print("copiado:", name)
    src = a.build or (RELEASE if os.path.isfile(os.path.join(RELEASE, "firmware.bin")) else build)
    copy_firmware(src, FW, pio, stamp())

    sys.path.insert(0, CLAUDE)
    import buddy_tray  # noqa: E402  (the copy just installed)
    if a.server:  # no tray to register the hooks on its start: do it here
        added = buddy_tray.ensure_hooks()
        print("hooks no settings.json:", ", ".join(added) if added else "já estavam")
        server_install(a.host)
        return 0
    if sys.platform == "win32":
        icon = os.path.join(CLAUDE, "claude_cyd.ico")
        buddy_tray.write_icon(icon)
    else:
        icon = buddy_tray.ICON_PNG
        buddy_tray.write_png(icon)
        linux_check()
    print("ícone:", icon)

    close_tray()
    subprocess.run([sys.executable, os.path.join(CLAUDE, "buddy_bridge.py"), "stop"],
                   check=False)
    py = windowless(cfg.get("python") if os.path.isfile(str(cfg.get("python"))) else sys.executable)
    shortcuts(py, icon)
    if not a.no_open:
        subprocess.Popen([py, os.path.join(CLAUDE, "buddy_tray.py"),
                          "--updated" if a.updated else "--settings"],
                         close_fds=True, **({"creationflags": 0x00000008 | 0x00000200}
                                            if sys.platform == "win32" else
                                            # not our stdout: a pipe on it would wait for the app
                                            {"start_new_session": True,
                                             "stdin": subprocess.DEVNULL,
                                             "stdout": subprocess.DEVNULL,
                                             "stderr": subprocess.DEVNULL}))
        print("app da bandeja aberto (ícone do Clawd perto do relógio)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
