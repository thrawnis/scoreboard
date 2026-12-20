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
`board.py fw-build`, `board.py flash-arduino arduino/scoreboard/build/scoreboard.ino.uf2`, or all at once
`board.py fw-deploy` (embeds the web app, builds with one retry, as the compiler sometimes crashes, and
flashes only a firmware that built), plus the tests (`difftest`, `render`, `clicker-test`, `unittest`) and the board's serial console (`status`, `cmd ...`). `board.py help`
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
**receiving** team, and holding the button undoes. (Timed games have no serve: there a press scores for
Team A, a double press for Team B.) A single press acts at once, on its
release; if a second press follows within 0.4 s, the board takes the single press back (the point, or the
setup step it made) and does the double press instead, so the serving team's points show without waiting
(`redouble` in `clicker.cpp` and `App::clickerPress`). A side-out or the second server's turn blinks the new
serving team's box; an undo stops whatever animation was playing.

BTstack's auto connection stops after every connection and doesn't restart after a disconnection, so after
each one the board starts it again for every saved clicker that isn't linked: that's what lets a second
clicker connect while the first is, and a clicker reconnect after it slept. If a pairing or re-encryption
fails, or a clicker links but its HID service doesn't come up within 10 s, the board drops it (forgetting
keys that no longer match) and tries again. Bluetooth events are logged on serial as `bt: ...` lines, and
`status` lists each paired clicker's address and state.

While a paired clicker isn't connected (asleep, say), the board listens for it 60 ms of every 300 ms (it was
30 ms; listening non-stop made the panels flicker). If the panels flicker while a clicker is away, set it
back in `clicker.cpp` (`gap_set_connection_parameters`).
**The court sports on the board** (pickleball, badminton): no drawn court, so the board reads the same
from either end. The call is at the top (the serving team's score first, then the server number). Each team
has a box in its colour on its own screen (A's red at the bottom, B's blue at the top) listing **L** and the
player in the left court, then **R** and the one on the right (singles: the one player, on the side the score
gives), with the ball to the left of the server's letter. The idle timer or a status (SIDE OUT, GP...) is at
the bottom, with each team's games won as dots. A point flashes a ring inside the scorer's box, sends a white streak round its border and flashes the
scorer's number white, twice (1 s each); at the end of
a game the winner's score and box blink. (Settings' "Court view on the board" no longer applies, so the web
app hides it; the CircuitPython version still draws the court.)

**Setting up a court game with the clicker** (pickleball and badminton): before a game's first rally the
board is in setup, in two steps. Instead of the court and the score, each team's screen (A's at the bottom,
B's at the top) lists **L** and the player starting in the left court, then **R** and the one on the right,
in the team's colour, with the ball to the left of the first server's letter: it reads the same whichever way the board
faces. The step's name is at the top and SETUP blinks at the bottom.

1. **PLAYERS**: a press shows the next option for the players' places, holding the button the one before.
   Before the match's first game the options include who plays with whom and at which end (doubles: the 3
   pairings at both ends, each with the 4 ways to start in the right courts, 24 in all; singles: both
   ends); later games keep the teams (4 options in doubles). Team names and colours stay with the ends: A's
   red half at the bottom, B's blue half at the top. A double press goes on to step 2.
2. **SERVE**: a press swaps the serving team (the player in its right court serves first). A double press
   starts play (the board says PLAY); holding the button goes back to step 1.

Holding the button before the first rally once play has started goes back to step 2, keeping the
arrangement. When the clicker started this game (the next game, or a rematch) and nothing in its setup
has been pressed yet, holding the button instead goes back to the finished game with its final point undone
(the board says UNDO), so a stray press after the last point doesn't lock the result in. Setup starts over with every new game, rematch and new match (`App::setupStage`); the web
app's own setup panel still works alongside it.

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

`help`, `status` (also uptime, free RAM, why the board last restarted, and how many flash saves there have
been with the last and slowest one's time: a save slow enough would stall the board into a watchdog
restart), `a` / `b`, `point` / `loss`,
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
