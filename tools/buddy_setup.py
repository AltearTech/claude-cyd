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
NVS, OTADATA = "nvs", "otadata"  # REGIONS entries built here, not read from FW_DIR
REGIONS = (("bootloader.bin", 0x1000, "carregador"),
           ("partitions.bin", 0x8000, "partições"),
           (NVS, 0x9000, "token"),
           (OTADATA, 0xE000, "início"),  # blank: boot app0 (a WiFi update may have moved it)
           ("firmware.bin", 0x10000, "firmware"),
           ("littlefs.bin", 0x2F0000, "personagem"))  # 0x2B0000 before 1.5.0 (partitions.csv)
# an update keeps the NVS (token, WiFi, stats): the rest, each only if changed
# (the partition table moved to two app slots in 1.3.0)
UPDATE_REGIONS = REGIONS[1:2] + REGIONS[3:]
GENERATED = (NVS, OTADATA)
MANIFEST = os.path.join(FW_DIR, "manifest.json")  # {"version": "1.0.0"}
TRIES = 5
OTA_PORT = 8789  # the board's WiFi update server (src/net/ota.h)
OTA_PARTS = (("fs", "littlefs.bin", "personagem"), ("app", "firmware.bin", "firmware"))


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


def missing_images(regions=REGIONS):
    return [n for n, _, _ in regions
            if n not in GENERATED and not os.path.isfile(os.path.join(FW_DIR, n))]


def _region_files(token=None, rot=None):
    """{region name: path}: the images in FW_DIR plus a temp file for each
    generated region (NVS only with a token). Delete the temp ones after."""
    files = {n: os.path.join(FW_DIR, n) for n, _, _ in REGIONS if n not in GENERATED}
    for name, data in ((OTADATA, b"\xff" * 0x2000),
                       (NVS, build_nvs(token, rot) if token else None)):
        if data is not None:
            fd, files[name] = tempfile.mkstemp(suffix="-%s.bin" % name)
            with os.fdopen(fd, "wb") as f:
                f.write(data)
    return files


def bundled_version():
    """The firmware version this PC carries (manifest.json), or None."""
    try:
        with open(MANIFEST, "r", encoding="utf-8") as f:
            v = json.load(f).get("version")
        return v if isinstance(v, str) and v else None
    except Exception:
        return None


def bundled_layout():
    """The partition table this PC's images expect: the first 8 hex digits of
    the MD5 of partitions.bin, as a 1.5.0+ board reports its own ("pt" in its
    info). A board on another table updates over the cable only (the
    character pack moves), never over WiFi or the internet. None if unknown."""
    import hashlib
    try:
        with open(os.path.join(FW_DIR, "partitions.bin"), "rb") as f:
            return hashlib.md5(f.read()).hexdigest()[:8]
    except OSError:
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
ROTS = (0, 1, 2, 3)         # ... and 3 / 2: the same upside down (TFT rotation)


def build_nvs(token, rot=None, pages=5):
    """A 20 KB NVS partition (format v2, as ESP-IDF's nvs_partition_gen writes
    it) holding only namespace "buddy" with blob "token" -- the firmware's
    loadOrCreateToken() reads it and keeps it -- and, when given, int "rot",
    the screen orientation (Preferences putInt / getInt: an I32)."""
    tok = token.encode("ascii")
    if len(tok) != 16:
        raise ValueError("token must be 16 characters")
    if rot is not None and rot not in ROTS:
        raise ValueError("rot must be 0..3 (1 deitada, 0 em pé, 3 / 2 de ponta-cabeça)")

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
    WiFi, stats): partition table, a blank otadata, firmware and character
    pack, each only if the chip's own MD5 of it differs, then a boot check.
    Returns the token the board booted with."""
    gone = missing_images(UPDATE_REGIONS)
    if gone:
        raise SetupError("faltam as imagens do firmware: %s" % ", ".join(gone))
    n, files = len(UPDATE_REGIONS), _region_files()
    try:
        for i, (name, addr, label) in enumerate(UPDATE_REGIONS):
            path = files[name]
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
    finally:
        for name in GENERATED:
            if name in files:
                os.remove(files[name])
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
    files = _region_files(token, rot)
    try:
        try:
            for i, (name, addr, label) in enumerate(REGIONS):
                _write(port, addr, files[name], label, i, len(REGIONS), expect_mac,
                       progress, log)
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
        for name in GENERATED:
            os.remove(files[name])


def wifi_update(ip, token, progress=lambda i, n, label, pct: None, log=lambda s: None,
                timeout=30):
    """Sends the bundled character pack and firmware to a board on WiFi
    (src/net/ota.h): each part the board doesn't already hold, then it
    restarts into them. Returns how many parts were written (0: it was
    already up to date, no restart). Raises SetupError with a pt-BR reason."""
    import hashlib
    import socket
    gone = [f for _, f, _ in OTA_PARTS if not os.path.isfile(os.path.join(FW_DIR, f))]
    if gone:
        raise SetupError("faltam as imagens do firmware: %s" % ", ".join(gone))
    try:
        s = socket.create_connection((ip, OTA_PORT), timeout=timeout)
    except OSError as e:
        raise SetupError("a CYD não atendeu pelo WiFi em %s (%s)" % (ip, e))
    rx = s.makefile("rb")

    def answer():
        line = rx.readline().decode("utf-8", "replace").strip()
        if not line or line.startswith("err"):
            raise SetupError("a CYD recusou a atualização: %s"
                             % (line[4:] or "fechou a conexão"))
        return line

    wrote, n = 0, len(OTA_PARTS)
    try:
        for i, (part, name, label) in enumerate(OTA_PARTS):
            with open(os.path.join(FW_DIR, name), "rb") as f:
                data = f.read()
            progress(i, n, label, 0)
            head = {"tok": token, "part": part, "size": len(data),
                    "md5": hashlib.md5(data).hexdigest()}
            s.sendall((json.dumps(head) + "\n").encode())
            if answer() == "same":
                log("%s já está igual" % label)
                continue
            for at in range(0, len(data), 4096):
                s.sendall(data[at:at + 4096])
                progress(i, n, label, (at + 4096) * 100 // len(data) if at + 4096 < len(data)
                         else 100)
            answer()  # "ok": written and its MD5 checked by the board
            log("%s gravado pelo WiFi" % label)
            wrote += 1
    except OSError as e:
        raise SetupError("a conexão com a CYD caiu no meio (%s): tente de novo (a parte "
                         "que não chegou inteira não é usada)" % e)
    finally:
        rx.close()
        s.close()
    progress(n, n, "reiniciando", 100)
    return wrote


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
