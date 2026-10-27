"""Installs the Claude CYD system on a CYD board over USB: finds the board,
writes the bootloader, partition table, an NVS holding this PC's token, the
firmware and the character pack (LittleFS) through the ESP32 ROM loader, then
checks the board boots with that token. update() instead brings an older
board to the bundled version and keeps its NVS (token, WiFi). The tray app's
wizard drives both; it is also a command line:
  python buddy_setup.py [COM14] [--new-token] [--em-pe] | [--update]

The images come from buddy_firmware/ beside this file. esptool is the one
PlatformIO ships (~/.platformio/packages/tool-esptoolpy) unless it is
installed. Writes go through the ROM loader at 115200 baud, region by region
with retries: these boards' serial link drops a long write now and then, and
their stub loader fails to start.
"""
import json
import os
import re
import secrets
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
FW_DIR = os.path.join(HERE, "buddy_firmware")
CFG = os.path.join(os.path.expanduser("~"), ".claude", "buddy.json")
PIO_ESPTOOL = os.path.join(os.path.expanduser("~"), ".platformio", "packages",
                           "tool-esptoolpy")
USB_VIDS = {0x1A86, 0x10C4, 0x0403, 0x303A}  # CH340/CH9102, CP210x, FTDI, Espressif
NVS = "nvs"  # REGIONS entry built here, not read from FW_DIR
REGIONS = (("bootloader.bin", 0x1000, "carregador"),
           ("partitions.bin", 0x8000, "partições"),
           (NVS, 0x9000, "token"),
           ("firmware.bin", 0x10000, "firmware"),
           ("littlefs.bin", 0x2B0000, "personagem"))
# an update keeps the NVS (token, WiFi, stats): only these, and only if changed
UPDATE_REGIONS = REGIONS[3:]
MANIFEST = os.path.join(FW_DIR, "manifest.json")  # {"version": "1.0.0"}
TRIES = 5


class SetupError(Exception):
    pass


def load_cfg():
    try:
        with open(CFG, "r", encoding="utf-8") as f:
            c = json.load(f)
        return c if isinstance(c, dict) else {}
    except Exception:
        return {}


def write_cfg(changes):
    cfg = load_cfg()
    for k, v in changes.items():
        if v is None:
            cfg.pop(k, None)
        else:
            cfg[k] = v
    tmp = "%s.%d.tmp" % (CFG, os.getpid())
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CFG)


def find_boards():
    """[(port, description)] of the USB-serial chips a CYD carries."""
    from serial.tools import list_ports
    return [(p.device, p.description or p.device)
            for p in sorted(list_ports.comports(), key=lambda p: p.device)
            if p.vid in USB_VIDS]


def missing_images():
    return [n for n, _, _ in REGIONS
            if n != NVS and not os.path.isfile(os.path.join(FW_DIR, n))]


def bundled_version():
    """The firmware version this PC carries (manifest.json), or None."""
    try:
        with open(MANIFEST, "r", encoding="utf-8") as f:
            v = json.load(f).get("version")
        return v if isinstance(v, str) and v else None
    except Exception:
        return None


def version_tuple(v):
    """"1.2.10" -> (1, 2, 10); a board without a version (older firmware) is 0."""
    try:
        return tuple(int(p) for p in str(v).split("."))
    except (TypeError, ValueError):
        return (0,)


def is_older(board_ver, bundled):
    return bundled is not None and version_tuple(board_ver or "0") < version_tuple(bundled)


# ---- the NVS partition: Preferences "buddy" / blob "token" ------------------
def _crc(b):
    return zlib.crc32(bytes(b), 0xFFFFFFFF) & 0xFFFFFFFF


LANDSCAPE, PORTRAIT = 1, 0  # NVS "rot": deitada (320x240) / em pé (240x320)


def build_nvs(token, rot=None, pages=5):
    """A 20 KB NVS partition (format v2, as ESP-IDF's nvs_partition_gen writes
    it) holding only namespace "buddy" with blob "token" -- the firmware's
    loadOrCreateToken() reads it and keeps it -- and, when given, int "rot",
    the screen orientation (Preferences putInt / getInt: an I32)."""
    tok = token.encode("ascii")
    if len(tok) != 16:
        raise ValueError("token must be 16 characters")
    if rot not in (None, LANDSCAPE, PORTRAIT):
        raise ValueError("rot must be 1 (deitada) or 0 (em pé)")

    def entry(ns, typ, span, chunk, key, data8):
        e = bytearray(b"\xff" * 32)
        e[0:4] = bytes([ns, typ, span, chunk])
        e[8:24] = key.encode().ljust(16, b"\0")
        e[24:32] = data8
        e[4:8] = struct.pack("<I", _crc(e[0:4] + e[8:32]))
        return e

    entries = [
        entry(0, 0x01, 1, 0xFF, "buddy", b"\x01" + b"\xff" * 7),  # namespace -> index 1
        entry(1, 0x42, 2, 0, "token", struct.pack("<HH", len(tok), 0xFFFF)
              + struct.pack("<I", _crc(tok))),                       # blob data header
        bytearray(tok.ljust(32, b"\xff")),                           # its one data entry
        entry(1, 0x48, 1, 0xFF, "token", struct.pack("<IBB", len(tok), 1, 0) + b"\xff\xff"),
    ]
    if rot is not None:
        entries.append(entry(1, 0x14, 1, 0xFF, "rot", struct.pack("<i", rot) + b"\xff" * 4))
    page = bytearray(b"\xff" * 4096)
    page[0:4] = struct.pack("<I", 0xFFFFFFFE)  # active
    page[4:8] = struct.pack("<I", 0)           # sequence number
    page[8] = 0xFE                             # format version 2
    page[28:32] = struct.pack("<I", _crc(page[4:28]))
    for i in range(len(entries)):              # entry state 0b10 = written
        page[32 + i // 4] &= ~(1 << ((i % 4) * 2)) & 0xFF
    for i, e in enumerate(entries):
        page[64 + i * 32:96 + i * 32] = e
    return bytes(page) + b"\xff" * (4096 * (pages - 1))


# ---- esptool ----------------------------------------------------------------
def _python():
    return os.path.join(os.path.dirname(sys.executable), "python.exe") \
        if sys.platform == "win32" and os.path.basename(sys.executable).lower() == "pythonw.exe" \
        else sys.executable


def run_esptool(port, args, on_line=None, timeout=900, after="no_reset"):
    """Runs esptool through the ROM loader; returns (exit code, output text).
    Each output line also goes to on_line (progress: "Writing at ... (37 %)").
    after="no_reset" leaves the board in the loader for the next command;
    "hard_reset" sends it back to its app."""
    env = dict(os.environ)
    try:
        import esptool  # noqa: F401  (installed: use it)
    except ImportError:
        env["PYTHONPATH"] = PIO_ESPTOOL + os.pathsep + env.get("PYTHONPATH", "")
    cmd = [_python(), "-u", "-m", "esptool", "--chip", "esp32", "--port", port,
           "--baud", "115200", "--no-stub", "--after", after] + list(args)
    kw = {"creationflags": 0x08000000} if sys.platform == "win32" else {}  # no window
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         stdin=subprocess.DEVNULL, env=env, **kw)
    out, t0 = [], time.monotonic()
    for raw in iter(p.stdout.readline, b""):
        line = raw.decode("utf-8", "replace").rstrip()
        out.append(line)
        if on_line:
            on_line(line)
        if time.monotonic() - t0 > timeout:
            p.kill()
            break
    p.wait()
    return p.returncode, "\n".join(out)


def _mac(text):
    m = re.search(r"MAC: ([0-9a-f:]{17})", text)
    return m.group(1) if m else None


def read_mac(port, log=None):
    """(MAC, flash size) of the board on `port`, or (None, None)."""
    for _ in range(4):
        # back to its app afterwards: the user may stop here (wrong board, Voltar)
        rc, out = run_esptool(port, ["flash_id"], after="hard_reset")
        mac = _mac(out)
        if rc == 0 and mac:
            size = re.search(r"Detected flash size: (\S+)", out)
            return mac, size.group(1) if size else "?"
        if log:
            log("leitura falhou, tentando de novo")
        time.sleep(2)
    return None, None


def reset_to_app(port):
    """A write that failed leaves the board in its ROM loader: start its app
    again (whatever it holds) so the PC can still reach it."""
    import serial
    try:
        with serial.Serial(port, 115200, timeout=0.2, dsrdtr=False, rtscts=False) as s:
            s.dtr = False
            s.rts = True
            time.sleep(0.15)
            s.rts = False
    except Exception:
        pass


def boot_token(port, timeout=15):
    """Restarts the board into its app (RTS pulse, GPIO0 high) and returns
    the token it prints at boot ("[hub] token=..."), or None."""
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.2
    s.dtr = s.rts = False
    for _ in range(40):
        try:
            s.open()
            break
        except serial.SerialException:
            time.sleep(0.1)
    else:
        return None
    try:
        s.rts = True   # EN low
        time.sleep(0.15)
        s.rts = False  # EN high: boot
        end = time.time() + timeout
        while time.time() < end:
            m = re.search(r"\[hub\] token=(\S+)", s.readline().decode("utf-8", "replace"))
            if m:
                return m.group(1)
    finally:
        s.close()
    return None


# ---- keeping the bridge off the port while we write -------------------------
class UsbHold:
    """Pins buddy.json to WiFi and stops the bridge, so neither it nor one a
    hook or the tray starts meanwhile opens the board's port; puts the
    transport back on exit (the tray / next hook event restarts the bridge)."""

    def __enter__(self):
        self.had = "transport" in load_cfg()
        self.was = load_cfg().get("transport")
        write_cfg({"transport": "wifi"})
        self._quit()
        time.sleep(1.5)
        return self

    def __exit__(self, *exc):
        write_cfg({"transport": self.was if self.had else None})
        self._quit()  # restarts on the real transport

    @staticmethod
    def _quit():
        cfg = load_cfg()
        try:
            req = urllib.request.Request(
                "http://127.0.0.1:%d/quit" % int(cfg.get("port", 8787) or 8787),
                data=b"{}", method="POST",
                headers={"X-Buddy-Token": cfg.get("token", ""),
                         "Content-Type": "application/json"})
            urllib.request.urlopen(req, timeout=3).read()
        except Exception:
            pass  # no bridge running


# ---- install / update ---------------------------------------------------------
_FLASH_ARGS = ["--flash_mode", "dio", "--flash_freq", "40m", "--flash_size", "4MB"]


def _check_mac(out, expect_mac):
    mac = _mac(out)
    if mac and expect_mac and mac != expect_mac:
        raise SetupError("outra placa entrou no lugar (MAC %s): parei" % mac)


def _write(port, addr, path, label, i, n, expect_mac, progress, log):
    """One region, with retries; progress(i, n, label, percent)."""
    progress(i, n, label, 0)

    def on_line(line):
        m = re.search(r"\((\d+) ?%\)", line)
        if m:
            progress(i, n, label, int(m.group(1)))

    for t in range(1, TRIES + 1):
        rc, out = run_esptool(port, ["write_flash"] + _FLASH_ARGS + ["0x%X" % addr, path],
                              on_line)
        _check_mac(out, expect_mac)
        if rc == 0 and "Hash of data verified" in out:
            log("%s gravado" % label)
            return
        log("%s: tentativa %d falhou" % (label, t))
        time.sleep(3)
    raise SetupError("não consegui gravar %s depois de %d tentativas: troque o cabo "
                     "ou a porta USB" % (label, TRIES))


def update(port, expect_mac, progress=lambda i, n, label, pct: None, log=lambda s: None):
    """Brings a board to the bundled firmware without touching its NVS (token,
    WiFi, stats): firmware and character pack, each only if the chip's own MD5
    of it differs, then a boot check. Returns the token the board booted with."""
    gone = [n for n, _, _ in UPDATE_REGIONS if not os.path.isfile(os.path.join(FW_DIR, n))]
    if gone:
        raise SetupError("faltam as imagens do firmware: %s" % ", ".join(gone))
    n = len(UPDATE_REGIONS)
    try:
        for i, (name, addr, label) in enumerate(UPDATE_REGIONS):
            path = os.path.join(FW_DIR, name)
            progress(i, n, "comparando " + label, 0)
            rc, out = run_esptool(port, ["verify_flash"] + _FLASH_ARGS + ["0x%X" % addr, path])
            _check_mac(out, expect_mac)
            if rc == 0 and "verify OK" in out:
                log("%s já está igual" % label)
                continue
            _write(port, addr, path, label, i, n, expect_mac, progress, log)
    except Exception:
        reset_to_app(port)
        raise
    progress(n, n, "conferindo", 100)
    seen = boot_token(port)
    if seen is None:
        raise SetupError("a placa não ligou depois da atualização: tire e ligue o cabo")
    log("placa ligou na versão nova")
    return seen


def install(port, token, expect_mac, progress=lambda i, n, label, pct: None,
            log=lambda s: None, rot=LANDSCAPE):
    """Writes every region to the board on `port` (the screen set to `rot`)
    and checks it boots with `token`. progress(region index, region count,
    label, percent). Raises SetupError with a pt-BR reason."""
    gone = missing_images()
    if gone:
        raise SetupError("faltam as imagens do firmware: %s" % ", ".join(gone))
    fd, nvs_path = tempfile.mkstemp(suffix="-nvs.bin")
    with os.fdopen(fd, "wb") as f:
        f.write(build_nvs(token, rot))
    try:
        try:
            for i, (name, addr, label) in enumerate(REGIONS):
                path = nvs_path if name == NVS else os.path.join(FW_DIR, name)
                _write(port, addr, path, label, i, len(REGIONS), expect_mac, progress, log)
        except Exception:
            reset_to_app(port)
            raise
        progress(len(REGIONS), len(REGIONS), "conferindo", 100)
        seen = boot_token(port)
        if seen is None:
            raise SetupError("a placa não mostrou o token no boot: tire e ligue o cabo "
                             "e veja se a tela acende")
        if seen != token:
            raise SetupError("a placa subiu com outro token (a configuração não pegou)")
        log("placa ligou com o token certo")
    finally:
        os.remove(nvs_path)


def new_token():
    return secrets.token_hex(8)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    boards = find_boards()
    port = next((a for a in argv if a.upper().startswith("COM") or a.startswith("/dev/")),
                boards[0][0] if boards else None)
    if not port:
        print("nenhuma CYD no USB")
        return 1
    with UsbHold():
        mac, size = read_mac(port)
        if not mac:
            print("não consegui falar com a placa em %s" % port)
            return 1
        print("placa %s em %s (flash %s)" % (mac, port, size))
        prog = lambda i, n, label, pct: print("\r%d/%d %s %3d%%" % (min(i + 1, n), n, label, pct),
                                             end="", flush=True)
        if "--update" in argv:  # keeps the board's token and WiFi
            update(port, mac, prog, lambda s: print("\n" + s))
        else:
            tok = new_token() if "--new-token" in argv else load_cfg().get("token") or new_token()
            install(port, tok, mac, prog, lambda s: print("\n" + s),
                    PORTRAIT if "--em-pe" in argv else LANDSCAPE)
            if load_cfg().get("token") != tok:  # before the bridge comes back
                write_cfg({"token": tok})
    print("\npronto")
    return 0


if __name__ == "__main__":
    sys.exit(main())
