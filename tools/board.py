#!/usr/bin/env python3
"""The scoreboard's development tool: the board over USB, builds and tests (Linux).

The board (Arduino firmware or CircuitPython, over its USB serial port):
  board.py status                the board's `status` reply
  board.py cmd LINE...           any serial console command, e.g. `cmd api GET /api/state`, `cmd press single`
  board.py listen [SECS]         print what the board sends
  board.py snap-png FILE         the LEDs as they are now, as a picture
  board.py flash-arduino UF2     restart the board into its bootloader and copy a firmware file to it
  board.py backup                copy the board's files (CircuitPython) next to the repo

The Arduino firmware and its tests (on this computer):
  board.py gen                   everything generated: fonts.h, www.h, the patched panel driver
  board.py fw-build              build the firmware (arduino/scoreboard/build/scoreboard.ino.uf2); makes the
                                 Bluetooth library for 4 clickers first if it's missing (arduino/btlib)
  board.py bt-pools              remake that Bluetooth library (after updating the Arduino core)
  board.py host-build            build the C++ app for this computer (arduino/hosttest/hostapp)
  board.py difftest [N] [SEED]   the C++ app against the Python app, N rounds of random requests
  board.py render                draw the board's screens and check them (pictures in arduino/hosttest/out)
  board.py clicker-test          the clicker's setup steps, instant presses and undo, on the C++ app
  board.py fw-deploy             embed the web app, build the firmware (one retry) and flash it if it built
  board.py host-run FILE         feed a file of request lines to the C++ app
  board.py web-check             the web app's script through node --check
  board.py web-shot NAME [H] [JS]  the web app in headless Firefox with the board's real state (tools/out)
  board.py unittest              the Python tests
  board.py git ARGS...           git in the repo

CircuitPython only: errors, deploy [FILES], apitest, qrtest, uf2, flash, devmode, normal, mp-run, mp-put.

Serial at 115200 (you need to be in the uucp group). The board is found by its USB serial number
(SCOREBOARD_UID, default below). The CircuitPython drive is mounted with udisksctl.
"""

import json
import os
import select
import subprocess
import sys
import termios
import time

# The scoreboard's own serial port, by its USB serial number: /dev/ttyACM0 can be another device (an
# e-paper display was once there while the scoreboard came up as ttyACM1).
# the scoreboard Pico's USB serial number (any firmware); another board: set SCOREBOARD_UID
UID = os.environ.get("SCOREBOARD_UID", "397019023d1a0958").lower()


def _find_port():
    d = "/dev/serial/by-id"
    try:
        for name in sorted(os.listdir(d)):
            if UID in name.lower():
                return os.path.join(d, name)
    except OSError:
        pass
    return "/dev/serial/by-id/usb-Raspberry_Pi_Pico_2_W_%s-if00" % UID.upper()


PORT = _find_port()
DEV = "/dev/disk/by-label/CIRCUITPY"
TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)  # this file is tools/board.py in the repo
OUT = os.path.join(TOOLS, "out")  # pictures and scratch files (git-ignored)
CODE = ("anim.py", "boot.py", "code.py", "colors.py", "httpfix.py", "icons.py", "panel.py", "qr.py",
        "scoreapp.py", "sports.py", "www/index.html", "www/manifest.json", "www/icon-192.png",
        "www/icon-512.png", "www/apple-touch-icon.png")


# ---------------------------------------------------------------- serial

class Serial:
    def __init__(self, port=PORT):
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        a = termios.tcgetattr(self.fd)
        a[0] = a[1] = a[3] = 0
        a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        a[4] = a[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, a)

    def read(self, quiet=0.4, limit=8.0):
        out, last, end = b"", time.time(), time.time() + limit
        while time.time() < end and time.time() - last < quiet:
            if select.select([self.fd], [], [], 0.05)[0]:
                try:
                    out += os.read(self.fd, 65536)
                    last = time.time()
                except (BlockingIOError, OSError):
                    break
        return out.decode(errors="replace")

    def cmd(self, line, quiet=0.5):
        self.read(0.1, 0.3)
        os.write(self.fd, (line + "\r").encode())
        if not line.startswith("api "):
            return self.read(quiet)
        out, end = "", time.time() + 15
        while time.time() < end:  # until the reply line ("NNN ...") has fully arrived
            out += self.read(0.3, 2.0)
            lines = out.replace("\r", "").split("\n")
            if any(l[:3].isdigit() and l[3:4] == " " for l in lines[:-1]):
                return out + self.read(0.15, 0.5)
        return out

    def close(self):
        os.close(self.fd)


def serial_cmd(line, quiet=0.5):
    for _ in range(20):  # the port comes and goes while the board restarts
        try:
            s = Serial()
            break
        except OSError:
            time.sleep(1)
    else:
        sys.exit("no serial port %s (is the board plugged in?)" % PORT)
    try:
        return s.cmd(line, quiet)
    finally:
        s.close()


def reply(text):
    """The console's answer without the echoed command."""
    lines = [l for l in text.replace("\r", "").split("\n")]
    return "\n".join(lines[1:]).strip()


def wait_status(want, timeout=60):
    end = time.time() + timeout
    while time.time() < end:
        try:
            out = reply(serial_cmd("status", 1.0))
        except SystemExit:
            out = ""
        if want in out:
            return out
        time.sleep(2)
    sys.exit("the board didn't report %r within %d s" % (want, timeout))


# ---------------------------------------------------------------- drive

def mountpoint():
    r = subprocess.run(["findmnt", "-rn", "-o", "TARGET", DEV], capture_output=True, text=True)
    return r.stdout.strip() or None


def mount(timeout=40):
    end = time.time() + timeout
    while time.time() < end:
        m = mountpoint()
        if m:
            return m
        if os.path.exists(DEV):
            subprocess.run(["udisksctl", "mount", "-b", DEV], capture_output=True)
        time.sleep(1)
    sys.exit("couldn't mount the CIRCUITPY drive")


def unmount():
    if mountpoint():
        subprocess.run(["sync"])
        subprocess.run(["udisksctl", "unmount", "-b", DEV], capture_output=True)


def writable(m):
    r = subprocess.run(["findmnt", "-rn", "-o", "OPTIONS", DEV], capture_output=True, text=True)
    return r.stdout.split(",")[0] == "rw" and os.path.exists(os.path.join(m, "devmode"))


# ---------------------------------------------------------------- modes

def devmode():
    m = mountpoint()
    if m and writable(m):
        return m
    unmount()
    serial_cmd("devmode", 1.0)
    time.sleep(3)
    end = time.time() + 40
    while time.time() < end:
        m = mount()
        if writable(m):
            return m
        unmount()
        time.sleep(2)
    sys.exit("the board didn't come back in dev mode")


def normal():
    m = mount()
    path = os.path.join(m, "devmode")
    if os.path.exists(path):
        os.remove(path)
        subprocess.run(["sync"])
    unmount()
    time.sleep(5)  # deleting a file makes CircuitPython reload; let that settle, then a real reset
    serial_cmd("reboot", 1.0)
    out = wait_status("storage=ok")
    m = mount()
    left = os.path.exists(os.path.join(m, "devmode"))
    unmount()
    if left:
        sys.exit("devmode file still on the board")
    return out


# ---------------------------------------------------------------- commands

def deploy(files):
    files = files or CODE
    backup = os.path.join(os.path.dirname(REPO), "scoreboard-board-backup-" + time.strftime("%Y-%m-%d-%H%M"))
    m = mount()
    subprocess.run(["cp", "-a", m + "/.", backup], check=True)  # the board as it was, data included
    print("backup:", backup)
    m = devmode()
    for f in files:
        subprocess.run(["cp", os.path.join(REPO, f), os.path.join(m, f)], check=True)
    subprocess.run(["sync"])
    bad = [f for f in files if subprocess.run(["cmp", "-s", os.path.join(REPO, f), os.path.join(m, f)]).returncode]
    if bad:
        sys.exit("copy didn't match: %s (the board is left in dev mode)" % ", ".join(bad))
    print("copied and verified:", " ".join(files))
    print(normal())
    print("errors:", reply(serial_cmd("errors", 1.0)))


def apitest():
    devmode()
    s = Serial()
    fails, calls = [], 0

    def api(method, path, body=None, expect=200, text=False):
        nonlocal calls
        calls += 1
        out = s.cmd("api %s %s%s" % (method, path, " " + json.dumps(body, separators=(",", ":")) if body is not None else ""))
        lines = [l for l in out.replace("\r", "").split("\n") if l.strip()]
        rep = next((l for l in lines if l[:3].isdigit() and l[3:4] == " "), None)
        # a plain-text reply (the watch endpoints) has more lines; anything else is the board complaining
        other = [l for l in lines if l is not rep and not l.startswith("api ") and (not text or "rror" in l)]
        code = int(rep[:3]) if rep else None
        if code != expect or other:
            fails.append("%s %s -> %s %s" % (method, path, code, (other or [rep or out])[0][:140]))
        try:
            return json.loads(rep[4:]) if rep else None
        except ValueError:
            return None

    t1 = [{"name": "A", "players": ["AL"]}, {"name": "B", "players": ["CY"]}]
    t2 = [{"name": "A", "players": ["AL", "BO"]}, {"name": "B", "players": ["CY", "DI"]}]
    t0 = [{"name": "A", "players": []}, {"name": "B", "players": []}]
    matches = [
        ({"sport": "pickleball", "mode": "doubles", "games": 1}, t2),
        ({"sport": "pickleball", "mode": "singles", "scoring": "rally", "games": 3}, t1),
        ({"sport": "tennis", "mode": "singles", "games": 1, "set_games": 4}, t1),
        ({"sport": "tennis", "mode": "doubles", "games": 3, "final_tb": True, "set_games": 4}, t2),
        ({"sport": "badminton", "mode": "doubles", "games": 1, "points": 11}, t2),
        ({"sport": "pingpong", "mode": "singles", "games": 1}, t1),
        ({"sport": "volleyball", "variant": "beach", "games": 1}, t2),
        ({"sport": "volleyball", "variant": "indoor", "games": 1}, t0),
        ({"sport": "racquetball", "mode": "doubles", "games": 1}, t2),
        ({"sport": "foosball", "mode": "singles", "games": 1}, t1),
        ({"sport": "airhockey", "mode": "singles", "games": 1}, t1),
        ({"sport": "shuffleboard", "mode": "singles", "games": 1}, t1),
        ({"sport": "timed", "preset": "basketball"}, t0),
    ]
    print(reply(s.cmd("status", 1.0)).splitlines()[-1])
    api("POST", "/api/end_match")
    for cfg, teams in matches:
        name = cfg["sport"] + "/" + cfg.get("mode", cfg.get("variant", cfg.get("preset", "")))
        st = api("POST", "/api/match", {"cfg": cfg, "teams": teams})
        rallies = 0
        while st and st.get("match") and rallies < 300:
            m = st["match"]
            if m["over"]:
                break
            if m["game"]["over"]:
                st = api("POST", "/api/next_game") or st
                continue
            if cfg["sport"] == "timed":
                api("POST", "/api/rally", {"team": 0, "n": 3})
                api("POST", "/api/undo")
                api("POST", "/api/rally", {"team": 1, "n": 2})
                api("POST", "/api/clock", {"action": "start"})
                api("POST", "/api/clock", {"action": "stop"})
                st = api("POST", "/api/clock", {"action": "end"}) or st
                rallies += 1
                continue
            body = {"team": 0 if rallies % 3 else 1}
            if m["game"]["buttons"]:
                body["n"] = m["game"]["buttons"][-1]
            st = api("POST", "/api/rally", body) or st
            rallies += 1
            if rallies == 3:
                st = api("POST", "/api/undo") or st
            if rallies % 10 == 0:
                api("GET", "/api/state")
        final = api("GET", "/api/state")
        g = final and final.get("match") and final["match"]["game"]
        print("%-22s %3d rallies  over=%s  callsub=%r" % (name, rallies, bool(g and final["match"]["over"]), g and g["callsub"]))
        api("GET", "/api/history")
        api("GET", "/api/roster")
        api("GET", "/api/info")
        api("POST", "/api/w/score", text=True)
        api("POST", "/api/end_match")
    api("POST", "/api/rally", {"team": 0}, expect=400)
    api("POST", "/api/settings", {"brightness": None}, expect=400)
    print(reply(s.cmd("status", 1.0)).splitlines()[-1])
    s.close()
    print("\n%d API calls on the board, %d problems" % (calls, len(fails)))
    for f in fails[:25]:
        print("  ", f)
    print(normal())


def snap(s):
    """The LEDs as the board shows them: 64x64 RGB rows, from the serial `snap` dump (RGB565, the frame
    buffer's halves swapped back as wired: its first 32 rows are on the bottom screen)."""
    out = s.cmd("snap", 1.5)
    rows = [l.strip() for l in out.replace("\r", "").split("\n")]
    rows = [l for l in rows if len(l) == 256 and all(c in "0123456789abcdef" for c in l)]
    if len(rows) != 64:
        return None
    img = []
    for hexrow in rows:
        b = bytes.fromhex(hexrow)
        px = []
        for i in range(0, 128, 2):
            v = b[i] | (b[i + 1] << 8)
            px.append((((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
        img.append(px)
    return img[32:] + img[:32]


def qrtest():
    """Show the start screen (dev mode: nothing is saved), capture the LEDs and decode the QR codes."""
    import shutil
    import tempfile
    from PIL import Image
    devmode()
    s = Serial()
    s.cmd("api POST /api/end_match")
    found, d = {}, tempfile.mkdtemp()
    end = time.time() + 60
    while time.time() < end and len(found) < 2:
        img = snap(s)
        if not img:
            continue
        lit_edge = sum(1 for y in range(64) for x in range(64) if (x in (0, 63) or y in (0, 63)) and any(img[y][x]))
        im = Image.new("RGB", (64 * 8, 64 * 8))
        for y, row in enumerate(img):
            for x, c in enumerate(row):
                im.paste(c, (x * 8, y * 8, x * 8 + 8, y * 8 + 8))
        path = os.path.join(d, "snap%d.png" % len(found))
        im.save(path)
        text = subprocess.run(["zbarimg", "-q", "--raw", path], capture_output=True, text=True).stdout.strip()
        if text and text not in found:
            found[text] = lit_edge
            os.makedirs(OUT, exist_ok=True)
            keep = os.path.join(OUT, "qr-snap-%d.png" % len(found))
            shutil.copy(path, keep)
            print("decoded from the LEDs: %r  (lit pixels on the covered edge: %d)  saved %s" % (text, lit_edge, keep))
        time.sleep(1)
    print(reply(s.cmd("status", 1.0)).splitlines()[-1])
    s.close()
    shutil.rmtree(d, ignore_errors=True)
    print(normal())
    if len(found) < 2:
        sys.exit("decoded %d of the 2 codes" % len(found))


def backup():
    """A full copy of the CIRCUITPY drive (code, data, settings) next to the repo."""
    path = os.path.join(os.path.dirname(REPO), "scoreboard-board-backup-" + time.strftime("%Y-%m-%d-%H%M"))
    m = mount()
    subprocess.run(["cp", "-a", m + "/.", path], check=True)
    unmount()
    return path


def uf2_mode():
    """Restart the board into its UF2 bootloader (the RP2350's firmware-update drive), from CircuitPython's
    REPL, so nobody has to hold the BOOTSEL button."""
    unmount()
    s = Serial()
    os.write(s.fd, b"\x03\x03")  # stop code.py
    s.read(0.5, 2.0)
    os.write(s.fd, b"\r\n")
    s.read(0.5, 2.0)
    os.write(s.fd, b"import microcontroller\r\n")
    s.read(0.3, 1.0)
    os.write(s.fd, b"microcontroller.on_next_reset(microcontroller.RunMode.UF2)\r\n")
    s.read(0.3, 1.0)
    os.write(s.fd, b"microcontroller.reset()\r\n")
    s.close()
    return wait_uf2()


def uf2_touch():
    """Arduino firmware: opening the USB serial port at 1200 baud restarts the board into UF2 mode."""
    import fcntl
    import struct
    fd = os.open(_find_port(), os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[2] |= termios.HUPCL | termios.CLOCAL
    a[4] = a[5] = termios.B1200
    termios.tcsetattr(fd, termios.TCSANOW, a)
    bits = struct.pack("I", termios.TIOCM_DTR | termios.TIOCM_RTS)
    fcntl.ioctl(fd, termios.TIOCMBIS, bits)  # DTR up at 1200 baud...
    time.sleep(0.2)
    fcntl.ioctl(fd, termios.TIOCMBIC, bits)  # ...then down: the core restarts into its bootloader
    time.sleep(0.3)
    os.close(fd)
    return wait_uf2()


def wait_uf2(timeout=30):
    end = time.time() + timeout
    while time.time() < end:
        dev = "/dev/disk/by-label/RP2350"
        if os.path.exists(dev):
            r = subprocess.run(["findmnt", "-rn", "-o", "TARGET", dev], capture_output=True, text=True)
            if not r.stdout.strip():
                subprocess.run(["udisksctl", "mount", "-b", dev], capture_output=True)
            r = subprocess.run(["findmnt", "-rn", "-o", "TARGET", dev], capture_output=True, text=True)
            if r.stdout.strip():
                return r.stdout.strip()
        time.sleep(1)
    sys.exit("the board's update drive (RP2350) didn't appear")


def flash(uf2):
    """Copy a firmware file to the board in UF2 mode; the board writes it and restarts by itself."""
    m = wait_uf2()
    print(open(os.path.join(m, "INFO_UF2.TXT")).read().strip())
    subprocess.run(["cp", uf2, m + "/"], check=True)
    subprocess.run(["sync"])
    print("flashed", os.path.basename(uf2))


# ---------------------------------------------------------------- MicroPython (raw REPL)

def mp_open():
    global PORT
    for _ in range(20):
        PORT = _find_port()
        try:
            return Serial(PORT)
        except OSError:
            time.sleep(1)
    sys.exit("no MicroPython serial port")


def mp_raw(s):
    os.write(s.fd, b"\r\x03\x03")  # stop whatever runs
    time.sleep(0.2)
    s.read(0.3, 2.0)
    os.write(s.fd, b"\x01")  # raw REPL
    out = s.read(0.3, 3.0)
    if "raw REPL" not in out:
        os.write(s.fd, b"\x02\r\x03\x01")
        out = s.read(0.5, 3.0)
        if "raw REPL" not in out:
            sys.exit("no raw REPL: %r" % out[-200:])


def mp_exec(s, code, timeout=30, live=False):
    """Run code in MicroPython's raw REPL; returns (stdout, stderr). `live` prints output as it comes."""
    data = code.encode()
    for i in range(0, len(data), 256):
        os.write(s.fd, data[i:i + 256])
        time.sleep(0.01)
    os.write(s.fd, b"\x04")
    buf, end = b"", time.time() + timeout
    shown = 0
    while time.time() < end:
        if select.select([s.fd], [], [], 0.1)[0]:
            try:
                buf += os.read(s.fd, 65536)
            except (BlockingIOError, OSError):
                pass
            if live:
                text = buf.decode(errors="replace")
                start = text.find("OK")
                if start >= 0:
                    body = text[start + 2:].split("\x04")[0]
                    sys.stdout.write(body[shown:])
                    sys.stdout.flush()
                    shown = len(body)
            if buf.count(b"\x04") >= 2 and buf.endswith(b">"):
                break
    text = buf.decode(errors="replace")
    i = text.find("OK")
    parts = text[i + 2:].split("\x04") if i >= 0 else [text, ""]
    return parts[0], (parts[1] if len(parts) > 1 else "")


def mp_run(path, timeout=120):
    s = mp_open()
    mp_raw(s)
    out, err = mp_exec(s, open(path).read(), timeout=timeout, live=True)
    os.write(s.fd, b"\x02")
    s.close()
    if err.strip():
        print("\nERROR:\n" + err.strip())


def mp_put(local, remote):
    """Copy a file to MicroPython's flash, in pieces."""
    s = mp_open()
    mp_raw(s)
    data = open(local, "rb").read()
    out, err = mp_exec(s, "f = open(%r, 'wb')" % remote)
    for i in range(0, len(data), 512):
        out, err = mp_exec(s, "f.write(%r)" % data[i:i + 512])
        if err.strip():
            sys.exit("write failed: " + err)
    out, err = mp_exec(s, "f.close()\nimport os\nprint(os.stat(%r)[6])" % remote)
    os.write(s.fd, b"\x02")
    s.close()
    if out.strip() != str(len(data)):
        sys.exit("copy of %s didn't match (%s bytes vs %d)" % (local, out.strip(), len(data)))
    print("copied", local, "->", remote, len(data), "bytes")


# ---------------------------------------------------------------- development: builds and tests
# (here so that one allowed command covers them: python3 -I .../board.py <command>)

ARDUINO = os.path.join(REPO, "arduino")
HOSTAPP = os.path.join(ARDUINO, "hosttest", "hostapp")
JSONLIB = os.path.expanduser("~/Arduino/libraries/ArduinoJson/src")


def run(cmd, cwd=None, timeout=900):
    print("$", " ".join(cmd) if len(" ".join(cmd)) < 200 else " ".join(cmd)[:200] + " ...")
    r = subprocess.run(cmd, cwd=cwd, timeout=timeout)
    return r.returncode


def host_build():
    src = [os.path.join(ARDUINO, "hosttest", "host_main.cpp")] + [
        os.path.join(ARDUINO, "scoreboard", f) for f in ("app.cpp", "sports.cpp", "display.cpp", "qr.cpp")]
    # -O0: the system g++ crashes ("internal compiler error: Illegal instruction") at -O1 on this PC
    return run(["g++", "-std=c++17", "-O0", "-w", "-I", JSONLIB] + src + ["-o", HOSTAPP])


def fw_build(sketch):
    """Build the Arduino firmware (arduino-cli, from ~/.local/bin too); 0 if it built."""
    env_path = os.path.expanduser("~/.local/bin")
    if env_path not in os.environ.get("PATH", "").split(os.pathsep):
        os.environ["PATH"] = env_path + os.pathsep + os.environ.get("PATH", "")
    # The Bluetooth library with room for 4 clickers (arduino/tools/btstack_pools.py): the link line
    # takes build.libpicow relative to the core's lib/rp2350 folder.
    btlib = os.path.join(ARDUINO, "btlib", "liblwip-bt.a")
    core_lib = os.path.expanduser("~/.arduino15/packages/rp2040/hardware/rp2040/6.4.0/lib/rp2350")

    def compile_fw():
        props = ["--build-property", "build.libpicow=" + os.path.relpath(btlib, core_lib)] if os.path.exists(btlib) else []
        return run(["arduino-cli", "compile", "-b",
                    "rp2040:rp2040:rpipico2w:ipbtstack=ipv4btcble,flash=4194304_1048576,freq=150"] + props +
                   ["--output-dir", os.path.join(sketch, "build"), sketch])
    if not os.path.exists(btlib):
        # The tool takes its compiler flags from a sketch build: build once (with the core's own
        # library, which fails at most on the clickers), then make the library and build again.
        compile_fw()
        if run([sys.executable, "-I", os.path.join(ARDUINO, "tools", "btstack_pools.py")], cwd=REPO):
            return 1
    return compile_fw()


WEB = os.path.join(REPO, "www", "index.html")
SHOTS = OUT


def web_check():
    """The web app's script through node's syntax check."""
    import re
    s = open(WEB).read()
    os.makedirs(SHOTS, exist_ok=True)
    js = os.path.join(SHOTS, "webapp-check.js")
    open(js, "w").write(re.search(r"<script>(.*)</script>", s, re.S).group(1))
    return run(["node", "--check", js])


def board_json(path):
    out = serial_cmd("api GET " + path)
    for line in out.replace("\r", "").split("\n"):
        if line[:3].isdigit() and line[3:4] == " ":
            return json.loads(line[4:])
    sys.exit("no reply to %s: %r" % (path, out[-200:]))


def web_shot(name, height, js):
    """The web app in headless Firefox at phone width, fed the board's real state (fetch is replaced),
    with `js` run once the first state has arrived. Writes shots/NAME.png."""
    state, info, hist = board_json("/api/state"), board_json("/api/info"), board_json("/api/history")
    page = open(WEB).read()
    mock = ("<script>\nconst MOCK = %s;\n"
            "window.fetch = async (u, o) => { const p = new URL(u, location.href).pathname;"
            " return new Response(JSON.stringify(MOCK[p] ?? MOCK['/api/state']),"
            " {status: 200, headers: {'Content-Type': 'application/json'}}); };\n"
            "addEventListener('DOMContentLoaded', () => { const first = setState; setState = st => {"
            " first(st); if (!window.__shot) { window.__shot = 1; try { %s } catch (e) { document.title = e; } } }; });\n"
            "</script>") % (json.dumps({"/api/state": state, "/api/info": info, "/api/history": hist}), js)
    os.makedirs(SHOTS, exist_ok=True)
    html = os.path.join(SHOTS, name + ".html")
    png = os.path.join(SHOTS, name + ".png")
    open(html, "w").write(page.replace("<script>", mock + "<script>", 1))
    rc = run(["firefox", "--headless", "--window-size=390,%d" % height, "--screenshot", png, "file://" + html],
             timeout=90)
    print(png)
    return rc


def main(argv):
    if not argv or argv[0] in ("-h", "--help", "help"):
        print(__doc__)
        return
    what, rest = argv[0], argv[1:]
    if what == "status":
        print(reply(serial_cmd("status", 1.0)))
    elif what == "errors":
        print(reply(serial_cmd("errors", 1.5)))
    elif what == "cmd":
        print(reply(serial_cmd(" ".join(rest), 1.5)))
    elif what == "deploy":
        deploy(rest)
    elif what == "apitest":
        apitest()
    elif what == "qrtest":
        qrtest()
    elif what == "backup":
        print("backup:", backup())
    elif what == "uf2":
        print("update drive:", uf2_mode())
    elif what == "flash":
        flash(rest[0])
    elif what == "flash-arduino":  # Arduino firmware running: restart it into UF2 mode, then flash
        uf2_touch()
        flash(rest[0])
    elif what == "listen":  # print whatever the board logs on serial for a while
        secs = float(rest[0]) if rest else 60
        s = mp_open()
        end = time.time() + secs
        while time.time() < end:
            t = s.read(0.5, 1.0)
            if t:
                sys.stdout.write(t)
                sys.stdout.flush()
        s.close()
    elif what == "snap-png":  # the LEDs as they are now, as a picture: snap-png FILE
        from PIL import Image
        s = Serial()
        img = snap(s)
        s.close()
        if not img:
            sys.exit("no snapshot")
        im = Image.new("RGB", (64 * 8, 64 * 8))
        for y, row in enumerate(img):
            for x, c in enumerate(row):
                im.paste(c, (x * 8, y * 8, x * 8 + 8, y * 8 + 8))
        im.save(rest[0])
        lit = sum(1 for y in range(64) for x in range(64) if (x in (0, 63) or y in (0, 63)) and any(img[y][x]))
        print("saved", rest[0], "- lit pixels on the covered edge:", lit)
    elif what == "host-build":  # the C++ app on this PC, for the tests
        sys.exit(host_build())
    elif what == "difftest":  # the C++ app against the Python one: difftest [rounds] [seed]
        if host_build():
            sys.exit("build failed")
        sys.exit(run([sys.executable, "-I", os.path.join(ARDUINO, "hosttest", "difftest.py")] + rest, cwd=REPO))
    elif what == "host-run":  # feed a file of request lines to the C++ app: host-run FILE
        with open(rest[0]) as f:
            r = subprocess.run([HOSTAPP], stdin=f, capture_output=True, text=True, timeout=120)
        print(r.stdout[-4000:])
        print("stderr:", r.stderr[-2000:])
        print("exit status:", r.returncode)
    elif what == "host-debug":  # host-run under gdb, printing where it crashed: host-debug FILE
        sys.exit(run(["gdb", "-q", "-batch", "-ex", "run < " + rest[0], "-ex", "bt 25", HOSTAPP]))
    elif what == "web-check":  # the web app's script through node --check
        sys.exit(web_check())
    elif what == "web-shot":  # the web app in Firefox with the board's state: web-shot NAME [HEIGHT] [JS]
        sys.exit(web_shot(rest[0], int(rest[1]) if len(rest) > 1 else 900, rest[2] if len(rest) > 2 else ""))
    elif what == "render":  # draw the Arduino version's screens on this PC and check them
        if host_build():
            sys.exit("build failed")
        sys.exit(run([sys.executable, "-I", os.path.join(ARDUINO, "hosttest", "render.py")], cwd=REPO))
    elif what == "gen":  # everything generated: fonts.h, the web app files, the patched HID library
        for script in ("bdf2h.py", "embed_www.py", "vendor_protomatter.py"):
            if run([sys.executable, "-I", os.path.join(ARDUINO, "tools", script)], cwd=REPO):
                sys.exit("%s failed" % script)
    elif what == "gen-fonts":  # fonts/*.bdf -> arduino/scoreboard/fonts.h
        sys.exit(run([sys.executable, "-I", os.path.join(ARDUINO, "tools", "bdf2h.py")], cwd=REPO))
    elif what == "unittest":  # the Python tests
        sys.exit(run([sys.executable, "-I", "-m", "unittest", "discover", "-s", "tests"] + rest, cwd=REPO))
    elif what == "fw-build":  # the Arduino firmware: fw-build [sketch dir]
        sys.exit(fw_build(rest[0] if rest else os.path.join(ARDUINO, "scoreboard")))
    elif what == "fw-deploy":  # the web app embedded, the firmware built (one retry), flashed only if it built
        if run([sys.executable, "-I", os.path.join(ARDUINO, "tools", "embed_www.py")], cwd=REPO):
            sys.exit("embed_www.py failed")
        sketch = os.path.join(ARDUINO, "scoreboard")
        uf2 = os.path.join(sketch, "build", "scoreboard.ino.uf2")
        rc = fw_build(sketch)
        if rc:  # the compiler on this PC sometimes crashes (internal compiler error): once more
            print("build failed; trying once more")
            rc = fw_build(sketch)
        if rc:
            sys.exit("build failed: nothing flashed")
        uf2_touch()
        flash(uf2)
    elif what == "clicker-test":  # the clicker's setup, instant presses and undo, on the C++ app
        if host_build():
            sys.exit("build failed")
        sys.exit(run([sys.executable, "-I", os.path.join(ARDUINO, "hosttest", "clicker_test.py")], cwd=REPO))
    elif what == "bt-pools":  # the Bluetooth library with room for 4 clickers (arduino/btlib)
        sys.exit(run([sys.executable, "-I", os.path.join(ARDUINO, "tools", "btstack_pools.py")], cwd=REPO))
    elif what == "git":  # git in the repo: git <args...>
        sys.exit(run(["git"] + rest, cwd=REPO))
    elif what == "mp-run":
        mp_run(rest[0], float(rest[1]) if len(rest) > 1 else 120)
    elif what == "mp-put":
        mp_put(rest[0], rest[1])
    elif what == "devmode":
        print("dev mode:", devmode())
    elif what == "normal":
        print(normal())
    else:
        sys.exit("unknown command %r (try help)" % what)


if __name__ == "__main__":
    main(sys.argv[1:])
