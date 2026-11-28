# Pickleball scoreboard: Raspberry Pi Pico 2 W + Seengreat adapter + 2x 64x32 HUB75.
#
# Phone/watch control over Wi-Fi (web app in /www, API in scoreapp.py).
# Serial console on /dev/ttyACM0: type `help`.
#
# Wi-Fi: joins the network saved from the web app (/data/wifi.json) or
# SCOREBOARD_WIFI_SSID/PASSWORD in settings.toml; otherwise it starts its own
# network, SCOREBOARD_AP_SSID / SCOREBOARD_AP_PASSWORD (default Scoreboard / pickleball).

import json
import os
import sys
import time

import board
import displayio
import framebufferio
import microcontroller
import rgbmatrix
import rtc
import supervisor

import httpfix  # noqa: F401  (a stalled web client must not freeze the board)
from panel import make_panel

# ---------------------------------------------------------------- display

PINOUTS = {
    # Seengreat RGB Matrix Adapter Board, revision V3.9 and later
    "seengreat_v39": dict(
        rgb_pins=[board.GP2, board.GP3, board.GP4, board.GP5, board.GP6, board.GP7],
        addr_pins=[board.GP8, board.GP9, board.GP10, board.GP11],
        clock_pin=board.GP13,
        latch_pin=board.GP14,
        output_enable_pin=board.GP15,
    ),
    # Seengreat V3.8 and earlier; also Adafruit's "RGB Matrix on Pico" wiring
    "seengreat_v38": dict(
        rgb_pins=[board.GP2, board.GP3, board.GP4, board.GP5, board.GP8, board.GP9],
        addr_pins=[board.GP10, board.GP16, board.GP18, board.GP20],
        clock_pin=board.GP11,
        latch_pin=board.GP12,
        output_enable_pin=board.GP13,
    ),
}
PINOUT = "seengreat_v39"


def _meta():
    try:
        with open("/data/meta.json") as f:
            return json.loads(f.read())
    except (OSError, ValueError):
        return {}


# Two chained 64x32 panels stacked into one 64x64 board. The Pico's cable goes to the bottom
# screen, so the frame buffer's first half shows there: see panel.py for how the layouts allow for that.
# Serpentine: the second panel in the chain is mounted upside-down (short cable between the panels).
# Turn off if both panels are upright (Settings, or serial `flip`).
SERPENTINE = _meta().get("serpentine", True)
WIDTH = HEIGHT = 64

displayio.release_displays()
# Don't pass framebuffer= here: on CircuitPython 9.2.4 / RP2350 it hard-faults
# into safe mode. The matrix's own buffer is readable via memoryview instead.
matrix = rgbmatrix.RGBMatrix(width=WIDTH, height=HEIGHT, tile=2, serpentine=SERPENTINE, bit_depth=5,
                             doublebuffer=True, **PINOUTS[PINOUT])
framebuffer = memoryview(matrix)
# A new display shows CircuitPython's own console (with its Blinka logo) at full brightness, and it stayed
# up while the fonts loaded. So it's made without refreshing, blanked, and only then left to refresh.
display = framebufferio.FramebufferDisplay(matrix, auto_refresh=False)
display.root_group = displayio.Group()
display.refresh()
display.auto_refresh = True
try:
    supervisor.status_bar.console = False
    supervisor.status_bar.display = False
except AttributeError:
    pass


def _brightness():
    try:
        return max(5, min(100, int(_meta().get("brightness", 100))))
    except (TypeError, ValueError):
        return 100


panel = make_panel(display, _brightness())  # the saved brightness from the first thing shown
panel.message("STARTING", small="WI-FI...", top_color=0xFFFFFF)

# ---------------------------------------------------------------- storage

DEV_MODE = False
try:
    os.stat("/devmode")
    DEV_MODE = True  # boot.py left the drive writable over USB; we can't save
except OSError:
    pass

# ---------------------------------------------------------------- network

net = {"mode": "off", "ip": "", "host": "", "ssid": "", "ap_ssid": "", "ap_password": ""}
server = None


def _wifi_config():
    try:
        with open("/data/wifi.json") as f:
            cfg = json.loads(f.read())
            if cfg.get("ssid"):
                return cfg["ssid"], cfg.get("password", "")
    except (OSError, ValueError):
        pass
    ssid = os.getenv("SCOREBOARD_WIFI_SSID")
    return (ssid, os.getenv("SCOREBOARD_WIFI_PASSWORD") or "") if ssid else (None, None)


def start_network():
    import wifi

    ssid, password = _wifi_config()
    if ssid:
        try:
            print("joining Wi-Fi %r" % ssid)
            wifi.radio.connect(ssid, password or None, timeout=15)
            net.update(mode="station", ssid=ssid, ip=str(wifi.radio.ipv4_address))
        except (ConnectionError, OSError) as err:
            print("couldn't join %r: %s" % (ssid, err))
    if net["mode"] == "off":
        ap_ssid = os.getenv("SCOREBOARD_AP_SSID") or "Scoreboard"
        ap_password = os.getenv("SCOREBOARD_AP_PASSWORD") or "pickleball"
        try:
            wifi.radio.stop_station()
        except (AttributeError, OSError):
            pass
        wifi.radio.start_ap(ap_ssid, ap_password)
        net.update(mode="ap", ap_ssid=ap_ssid, ap_password=ap_password, ip=str(wifi.radio.ipv4_address_ap))
    try:
        import mdns

        mdns_server = mdns.Server(wifi.radio)
        mdns_server.hostname = "scoreboard"
        mdns_server.advertise_service(service_type="_http", protocol="_tcp", port=80)
        net["host"] = "scoreboard.local"
        net["_mdns"] = mdns_server  # keep a reference
    except (ImportError, RuntimeError, OSError) as err:
        print("mDNS unavailable:", err)
    print("network:", net["mode"], net["ip"])
    return wifi


def net_info():
    return {k: v for k, v in net.items() if not k.startswith("_")}


# ---------------------------------------------------------------- app

import gc  # noqa: E402

# RAM is tight: free what the display set-up left behind before compiling the large scoring modules
# (this import is where start-up once ran out of memory).
gc.collect()
from scoreapp import App  # noqa: E402  (after the start-up screen is up)


def set_clock(t):
    rtc.RTC().datetime = time.localtime(int(t))


app = App("/data", clock=time.time, set_clock=set_clock, net_info=net_info, reboot=microcontroller.reset)
if DEV_MODE:
    app.writable = False

class _Pieces:
    """A reply body for ChunkedResponse, which calls its body like a generator function (Adafruit's
    examples pass one); iterating it works too."""

    def __init__(self, body):
        self.body = body

    def __call__(self):
        return iter(self.body)

    def __iter__(self):
        return iter(self.body)


try:
    wifi = start_network()
    import socketpool
    from adafruit_httpserver import DELETE, GET, POST, ChunkedResponse, Server

    pool = socketpool.SocketPool(wifi.radio)
    server = Server(pool, "/www", debug=False)
    server.request_buffer_size = 4096

    @server.route("/api/....", [GET, POST, DELETE])
    def api(request):
        # Sent in pieces of at most about 512 bytes: a reply built whole (the state, the history) needs one
        # free block of several KB, which the Pico's fragmented RAM often doesn't have.
        code, ctype, body = app.handle_stream(request.method, request.path, request.query_params,
                                              request.body.decode())
        return ChunkedResponse(request, _Pieces(body), status=(code, "OK" if code == 200 else "Error"),
                               content_type=ctype, headers={"Cache-Control": "no-store"})

    server.start("0.0.0.0", 80)
except Exception as err:  # keep the scoreboard usable over serial without Wi-Fi
    print("network failed:", err)
    net["mode"] = "off"
    server = None

# ---------------------------------------------------------------- serial console

HELP = """Commands:
  status               score and network
  a | b                team A / B won the rally
  point | loss         the remote's team / the other team won the rally
  color TEAM NAME      team colour from the palette, e.g. `color a orange`; `color reset` for red/blue
  u                    undo
  api METHOD PATH [JSON]   call the web API, e.g. api GET /api/state
  snap                 dump the frame buffer (RGB565 hex rows)
  fill COLOR [secs]    solid colour on both screens (white|red|green|blue|yellow|RRGGBB), default 15 s
  flip                 toggle the bottom panel's mounting: upside-down / upright (restarts)
  devmode             restart with CIRCUITPY writable over USB (history not saved)
  errors               the error log saved on the board (errors while nobody was watching)
  reboot               restart"""


def serial_command(line):
    parts = line.strip().split(None, 1)
    if not parts:
        return None
    cmd, arg = parts[0].lower(), (parts[1] if len(parts) > 1 else "")
    if cmd == "color":  # color TEAM NAME (e.g. color a red / color b cyan), or `color reset`
        import colors
        bits = arg.lower().split()
        if bits == ["reset"]:
            body = '{"colors": null}'
        elif len(bits) == 2 and bits[0] in ("a", "b"):
            pick = {n.lower(): h for n, h in colors.PALETTE}.get(bits[1])
            slot = "ab".index(bits[0])
            if pick is None:
                return "colours: " + ", ".join(n.lower() for n, _ in colors.PALETTE)
            now = colors.effective(app.meta.get("colors"))
            now[slot] = pick
            body = '{"colors": ["%s"]}' % '","'.join(now)
        else:
            return "usage: color a|b NAME   or   color reset   (" + ", ".join(n.lower() for n, _ in colors.PALETTE) + ")"
        code, _, reply = app.handle("POST", "/api/settings", {}, body)
        return "OK" if code == 200 else reply
    if cmd in ("point", "loss"):  # what a one-/two-button remote sends (see the remote team in Settings)
        return app.handle("POST", "/api/w/" + cmd, {}, "")[2]
    if cmd in ("a", "b", "u"):
        path = "/api/w/undo" if cmd == "u" else "/api/w/" + cmd
        return app.handle("POST", path, {}, "")[2]
    if cmd == "status":
        gc.collect()
        return "%s\nnet %s %s %s  storage=%s  free RAM %d" % (app.watch_text(), net["mode"], net["ip"], net["host"],
                                                             "ok" if app.writable else "read-only", gc.mem_free())
    if cmd == "errors":
        out = []
        for path in ("/data/errors.old.txt", ERROR_LOG):
            try:
                with open(path) as f:
                    out.append(f.read().rstrip())
            except OSError:
                pass
        return "\n".join(t for t in out if t) or "no errors logged"
    if cmd == "api":
        bits = arg.split(None, 2)
        if len(bits) < 2:
            return "usage: api METHOD PATH [JSON]"
        code, _, body = app.handle_stream(bits[0].upper(), bits[1], {}, bits[2] if len(bits) > 2 else "")
        sys.stdout.write("%d " % code)
        for piece in body:  # in pieces, as the web server sends it: never the whole reply at once
            sys.stdout.write(piece)
        sys.stdout.write("\r\n")
        return None
    if cmd == "snap":
        print("SNAP %d %d" % (WIDTH, HEIGHT))
        for y in range(HEIGHT):
            print(bytes(framebuffer[y * WIDTH : (y + 1) * WIDTH]).hex())
        return "END"
    if cmd == "flip":
        code, _, body = app.handle("POST", "/api/settings", {}, '{"serpentine": %s}' % ("false" if SERPENTINE else "true"))
        return "OK bottom panel %s, restarting" % ("upright" if SERPENTINE else "upside-down") if code == 200 else body
    if cmd == "devmode":
        app.flush()
        with open("/devmode", "w") as f:
            f.write("CIRCUITPY is writable over USB while this file exists. Delete it and restart for normal use.\n")
        microcontroller.reset()
    if cmd == "fill":  # troubleshooting: solid colour on every pixel, e.g. to compare the two screens
        names = {"white": 0xFFFFFF, "red": 0xFF0000, "green": 0x00FF00, "blue": 0x0000FF, "yellow": 0xFFFF00}
        bits = arg.split()
        try:
            color = names.get(bits[0].lower()) if bits and bits[0].lower() in names else int(bits[0], 16)
            panel.test_fill(color, float(bits[1]) if len(bits) > 1 else 15)
        except (IndexError, ValueError):
            return "usage: fill white|red|green|blue|yellow|RRGGBB [seconds]"
        return "OK showing the colour; the scoreboard returns afterwards"
    if cmd == "reboot":
        app.flush()
        microcontroller.reset()
    if cmd in ("help", "?"):
        return HELP
    return "ERR unknown command (try help)"


print("\r\nPickleball scoreboard ready. Type 'help'.")
print("network: %s %s %s" % (net["mode"], net["ip"], net["host"]))
if DEV_MODE:
    print("DEV MODE: CIRCUITPY is writable over USB; games are not saved.")

line = ""
last_error = 0.0
memory_errors = []  # when recent MemoryErrors happened
ERROR_LOG = "/data/errors.txt"  # kept on the board, so a problem during play can be read afterwards
ERROR_LOG_MAX = 4096  # bytes; then the log starts again (the old one is kept as errors.old.txt)


def log_error(text):
    """Add a line to the error log on the board's flash. Never raises: it is used while things go wrong."""
    try:
        try:
            if os.stat(ERROR_LOG)[6] > ERROR_LOG_MAX:
                try:
                    os.remove("/data/errors.old.txt")
                except OSError:
                    pass
                os.rename(ERROR_LOG, "/data/errors.old.txt")
        except OSError:
            pass
        with open(ERROR_LOG, "a") as f:
            f.write("%d %s\n" % (int(time.time()), text))
    except Exception:  # read-only (dev mode), full flash, or no memory left
        pass


def report(where, err):
    """Log an error from the main loop, at most every 5 seconds (it may repeat on every pass). Running out
    of RAM gets a clean-up; if that doesn't help, the board saves and restarts, and the match resumes."""
    global last_error, memory_errors
    now = time.monotonic()
    if isinstance(err, MemoryError):
        gc.collect()
        memory_errors = [t for t in memory_errors if now - t < 30] + [now]
        if len(memory_errors) >= 3:
            log_error("%s: MemoryError 3 times in 30 s (free %d): restarting" % (where, gc.mem_free()))
            try:
                app.flush()
            except Exception:
                pass
            microcontroller.reset()
    if now - last_error > 5:
        last_error = now
        text = "%s error: %s %s (free RAM %d)" % (where, type(err).__name__, err, gc.mem_free())
        print(text)
        log_error(text)


while True:
    # Nothing that goes wrong in one pass may stop the loop: the scoreboard would freeze until reset.
    # (Ctrl-C is a KeyboardInterrupt, not an Exception, so it still stops the program.)
    if server is not None:
        try:
            server.poll()
        except Exception as err:
            report("http", err)

    n = supervisor.runtime.serial_bytes_available
    if n:
        for ch in sys.stdin.read(n):
            if ch in "\r\n":
                if line:
                    sys.stdout.write("\r\n")
                    try:
                        reply = serial_command(line)
                    except Exception as err:  # never let a typo stop the scoreboard
                        reply = "ERR %s" % err
                    if reply:
                        print(reply)
                    line = ""
            elif ch in "\x08\x7f":
                if line:
                    line = line[:-1]
                    sys.stdout.write("\x08 \x08")
            elif " " <= ch <= "~" and len(line) < 200:
                line += ch
                sys.stdout.write(ch)

    try:
        app.tick()
        panel.update(app, net)
    except Exception as err:
        report("display", err)
