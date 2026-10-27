"""Installs / updates the Claude CYD system on this Windows PC.

  python tools/install_pc.py [--build DIR] [--pio PATH] [--no-open]

Copies the hook, bridge, tray app and board installer into ~/.claude (where
the registered hooks run them), the firmware images for the board wizard into
~/.claude/buddy_firmware (with manifest.json: the version from src/version.h),
draws the Clawd icon, adds two Start menu shortcuts (Claude CYD / Instalar numa
CYD nova), closes the tray app already running, stops the bridge and opens the
new tray app. On a PC without ~/.claude/buddy.json it also creates the token
and points "python" at this interpreter.

Run it with the Python that has pyserial (the bridge and the tray use it).
The firmware images come from the PlatformIO build folder: --build, else
$PLATFORMIO_BUILD_DIR/cyd, else <repo>/.pio/build/cyd; a missing LittleFS image
(a full rebuild wipes it) is built with `pio run -t buildfs`.
~/.claude/settings.json is never touched: hooks are registered by hand
(docs/INSTALACAO.md).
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

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
CLAUDE = os.path.join(os.path.expanduser("~"), ".claude")
FW = os.path.join(CLAUDE, "buddy_firmware")
IMAGES = ("bootloader.bin", "partitions.bin", "firmware.bin", "littlefs.bin")


def windowless(exe):
    w = os.path.join(os.path.dirname(exe), "pythonw.exe")
    return w if os.path.basename(exe).lower() == "python.exe" and os.path.isfile(w) else exe


def firmware_version():
    with open(os.path.join(REPO, "src", "version.h"), encoding="utf-8") as f:
        return re.search(r'#define FW_VERSION "([^"]+)"', f.read()).group(1)


def ensure_cfg():
    """buddy.json: keep what is there; a new PC gets a token and this Python."""
    path = os.path.join(CLAUDE, "buddy.json")
    try:
        with open(path, encoding="utf-8") as f:
            cfg = json.load(f)
    except (OSError, ValueError):
        cfg = {}
    changed = False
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


def copy_firmware(build, pio):
    os.makedirs(FW, exist_ok=True)
    if not os.path.isfile(os.path.join(build, "littlefs.bin")) and pio:
        print("gerando a imagem do personagem (littlefs.bin)...")
        subprocess.run([pio, "run", "-e", "cyd", "-t", "buildfs", "-d", REPO],
                       env=dict(os.environ, PLATFORMIO_BUILD_DIR=os.path.dirname(build)),
                       stdout=subprocess.DEVNULL, check=False)
    for name in IMAGES:
        src = os.path.join(build, name)
        if os.path.isfile(src):
            shutil.copy2(src, os.path.join(FW, name))
            print("firmware:", name)
        else:
            print("FALTA no build:", name, "(compile com `pio run -e cyd`; o assistente avisa)")
    ver = firmware_version()
    with open(os.path.join(FW, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump({"version": ver}, f)
    print("versão do firmware:", ver)


def close_tray():
    """An older copy of the tray app holds its one-instance lock, so the new
    one would exit at once: drop its icon, then end its process."""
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


def main(argv=None):
    ap = argparse.ArgumentParser(description="Instala o Claude CYD neste PC")
    env_build = os.environ.get("PLATFORMIO_BUILD_DIR")
    ap.add_argument("--build", default=os.path.join(env_build, "cyd") if env_build else
                    os.path.join(REPO, ".pio", "build", "cyd"),
                    help="pasta do build do PlatformIO (com firmware.bin)")
    ap.add_argument("--pio", default=os.environ.get("PIO") or shutil.which("pio")
                    or os.path.join(os.path.dirname(sys.executable), "pio.exe"),
                    help="o executável do PlatformIO (para gerar o littlefs.bin)")
    ap.add_argument("--no-open", action="store_true", help="não abrir o app no fim")
    a = ap.parse_args(argv)
    if sys.platform != "win32":
        sys.exit("este instalador é para Windows (o app da bandeja usa a API dele)")
    try:
        import serial  # noqa: F401
    except ImportError:
        sys.exit("este Python não tem pyserial: pip install pyserial (ou use o venv do PlatformIO)")
    os.makedirs(CLAUDE, exist_ok=True)
    cfg = ensure_cfg()
    for name in ("buddy_hook.py", "buddy_bridge.py", "buddy_tray.py", "buddy_setup.py"):
        shutil.copy2(os.path.join(TOOLS, name), os.path.join(CLAUDE, name))
        print("copiado:", name)
    copy_firmware(a.build, a.pio if a.pio and os.path.isfile(a.pio) else None)

    sys.path.insert(0, CLAUDE)
    import buddy_tray  # noqa: E402  (the copy just installed)
    icon = os.path.join(CLAUDE, "claude_cyd.ico")
    buddy_tray.write_icon(icon)
    print("ícone:", icon)

    close_tray()
    subprocess.run([sys.executable, os.path.join(CLAUDE, "buddy_bridge.py"), "stop"],
                   check=False)
    py = windowless(cfg.get("python") if os.path.isfile(str(cfg.get("python"))) else sys.executable)
    shortcuts(py, icon)
    if not a.no_open:
        subprocess.Popen([py, os.path.join(CLAUDE, "buddy_tray.py"), "--settings"],
                         creationflags=0x00000008 | 0x00000200, close_fds=True)
        print("app da bandeja aberto (ícone do Clawd perto do relógio)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
