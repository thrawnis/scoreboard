# Scoreboard: the Arduino version

The same scoreboard as the CircuitPython version in the repository root (the same web app, API, layouts and
saved-file formats), rewritten in C++ for the Arduino core for the Pico 2 W, which adds what CircuitPython
can't do on this board: a **Bluetooth clicker**, and much more RAM (about 355 KB free while running,
against about 115 KB).

The hardware (parts list, wiring, power) is in the main [README](../README.md#hardware).

## What's where

| File | What it does | Ported from |
| --- | --- | --- |
| `scoreboard/scoreboard.ino` | Start-up, Wi-Fi, web server, serial console, main loop | `code.py` |
| `scoreboard/sports.cpp` | The rules and scoring for every sport | `sports.py` |
| `scoreboard/app.cpp` | Match state, saving, the HTTP API | `scoreapp.py`, `colors.py` |
| `scoreboard/display.cpp` | All LED layouts and animations | `panel.py`, `anim.py`, `icons.py` |
| `scoreboard/qr.cpp` | The start screen's QR codes | `qr.py` |
| `scoreboard/clicker.cpp` | The Bluetooth clickers (up to 4) | (new) |
| `scoreboard/gfx.h` | Drawing: text placed as CircuitPython's display_text placed it | |
| `scoreboard/lfs_fs.h` | Files on the Pico's flash (LittleFS) | |

Generated (don't edit; re-run the tool): `fonts.h` (`tools/bdf2h.py`, from `fonts/*.bdf`), `www.h`
(`tools/embed_www.py`, the web app built into the firmware), `src/protomatter/` (`tools/vendor_protomatter.py`:
the panel driver with its refresh in RAM and a slower data clock) and `btlib/liblwip-bt.a`
(`tools/btstack_pools.py`: the core's Bluetooth library with room for 4 clickers, see below).

## Building and flashing

`tools/board.py` (in the repo root) does all of the below in one command each, on Linux: `board.py gen`,
`board.py fw-build`, `board.py flash-arduino arduino/scoreboard/build/scoreboard.ino.uf2`, plus the tests
(`difftest`, `render`, `unittest`) and the board's serial console (`status`, `cmd ...`). `board.py help`
lists everything. By hand:

Needs `arduino-cli` with the `rp2040:rp2040` core (Earle Philhower's, 6.4 or later) and the libraries
Adafruit Protomatter, Adafruit GFX Library and ArduinoJson (7.x).

```
python3 arduino/tools/bdf2h.py && python3 arduino/tools/embed_www.py && python3 arduino/tools/vendor_protomatter.py
arduino-cli compile -b rp2040:rp2040:rpipico2w:ipbtstack=ipv4btcble,flash=4194304_1048576,freq=150 \
    --build-property build.libpicow=<path to arduino/btlib/liblwip-bt.a, relative to the core's lib/rp2350> \
    --output-dir arduino/scoreboard/build arduino/scoreboard
```

The core ships BTstack prebuilt with room for one Bluetooth device. `tools/btstack_pools.py` recompiles the
one file that holds BTstack's fixed tables (`btstack_memory.c`) with room for 4 clickers into a copy of
the library, `btlib/liblwip-bt.a`, and the build links that copy (`build.libpicow`); the core's own files
aren't changed. Re-run it after updating the core (it takes the compiler flags from a sketch build's
`compile_commands.json`).

Copy `build/scoreboard.ino.uf2` to the board's `RP2350` drive: hold BOOTSEL while plugging it in, or send
`bootloader` on the serial console (or open the serial port at 1200 baud). The board keeps its saved games
across updates (LittleFS, the last 1 MB of flash). Going back to CircuitPython means flashing its UF2 and
copying the files over again; its saved games don't carry over.

The panels' refresh interrupt runs on the second core, so Wi-Fi and Bluetooth can't hold it up (on one core
they made it flicker). A watchdog restarts the board if the main loop ever stops for 8 seconds; the match
is saved and resumes.

## The Bluetooth clickers

Switch a Bluetooth LE clicker on near the board (a camera remote such as the "AB Shutter3", or any small
Bluetooth keyboard). With none paired, the board pairs with the first one it hears that advertises the
keyboard (HID) service. Up to 4 can be connected at once, all doing the same: Settings > **Add a clicker**
(or `pair` on the serial console) listens for another one for a minute. The board remembers them
(`/data/clicker.json`) and hands the list to the Bluetooth chip, which reconnects each as soon as it wakes
up and advertises, also after the board restarts. A dim blue dot in the bottom-right corner shows for
each connected clicker. Settings lists the paired clickers with **Remove** for each (`forget` on the
serial console forgets them all).

The clicker code talks to BTstack directly (`clicker.cpp`): the core's HID library handles one device.

The AB Shutter3's two buttons send the same key, so presses are told apart by pattern: **one press**, a
**double press** (two within 0.4 s) and a **long press** (held 0.7 s). They do the same on every clicker,
and can't be changed: a press is a point for the **serving** team, a double press a point for the
**receiving** team, and holding the button undoes. (Timed games have no serve: there the press scores for
the remote's team from Settings, the double press for the other.) A single press is applied 0.4 s after
the release, once it's clear it wasn't a double press.
Once a game is over, the next press (other than undo) starts the next game; once the match is over (the
board cycles MATCH, OVER, the winner's name and WINS), a rematch with the same sport, settings and
players. To change the players, start a new match in the web app. The board says what a press did when
the score alone doesn't: UNDO, REMATCH, GAME 2, or NO MATCH. While the clicker is connected, a dim blue
dot shows in the bottom-right corner.

## Dimming when idle

After 10 minutes with nothing happening (no score, setting or clicker press, and no game clock running),
the board dims to a quarter of its brightness (at least 5%). The next change or clicker press brightens
it again (and the press still counts).

## A page when a phone joins (captive portal)

On the board's own Wi-Fi network, the board answers every name a phone looks up with its own address and
answers requests for other sites with a short welcome page. A phone checks for internet as it joins, gets
that page and takes the network for a sign-in page: an iPhone shows it straight away in its pop-up
sign-in window, most Android phones from a "Sign in to network" notification. The page gives the
scoreboard's address (with Copy), an "Open in your browser" link on Android (an iPhone's sign-in window
can't open Safari, so iPhones don't get it), a **Continue** button and a link to use it in the window
anyway. Continue marks the phone (by its address, until the board restarts) so its internet checks are
answered "online": the sign-in window offers Done and closes, the phone stays on the network without a "no
internet" warning, and you open the address in your browser. The app itself isn't shown in that window: it's a small browser of its own that forgets settings,
closes when you switch apps, and on iPhone kept scrolling to text boxes. Turn it off in Settings; it does
nothing when the board has joined another network.

## Serial console (115200)

`help`, `status` (also uptime, free RAM and why the board last restarted), `a` / `b`, `point` / `loss`,
`u`, `press single|double|long` (as a clicker press), `api METHOD PATH [JSON]`, `snap`, `fill RRGGBB [secs]`, `pair`, `forget`, `reboot`, `bootloader`.

## Tests on the computer

The C++ app, rules and display also build on the computer (`hosttest/host_main.cpp`):

- `hosttest/difftest.py` runs the C++ app and the Python app side by side through the same random request
  sequences (every sport, undo, corrections, clocks, settings, history, watch endpoints, malformed
  requests, restarts) and compares every reply. Tens of thousands of requests agree.
- `hosttest/render.py` draws the screens and checks them: nothing lit on the case's covered edge, and the
  start screen's QR codes decode (needs `zbarimg` and Pillow). Pictures go to `hosttest/out/`.

Build the host program with `g++ -std=c++17 -I <ArduinoJson>/src hosttest/host_main.cpp scoreboard/app.cpp
scoreboard/sports.cpp scoreboard/display.cpp scoreboard/qr.cpp -o hosttest/hostapp` (from `arduino/`).
