# Scoreboard

A Wi-Fi scoreboard for pickleball and other sports, running on a Raspberry Pi Pico 2 W with
CircuitPython. It drives a 64x64 LED board (two 64x32 HUB75 panels stacked) and serves a phone-friendly
web app for scoring and settings. It makes its own Wi-Fi network, or joins yours.

> **Two versions:** the board runs the **Arduino version** in [`arduino/`](arduino/README.md), the one
> to use and develop: the same web app and API, rewritten in C++, with Bluetooth clickers, the clicker's
> setup steps, the L/R player layout for court sports and much more free RAM. The original **CircuitPython
> version** this README describes (the files in this folder) is **legacy**: it still works and its app is
> still the reference for the API (`board.py difftest` checks the C++ app answers every request the same
> way), but the board's newer features (the clicker, its setup, the new layouts and animations) are only
> in the Arduino version, and the two are expected to drift apart.

> This repository is public. Never commit Wi-Fi passwords or other secrets: `settings.toml` and
> `wifi.json` are git-ignored on purpose.

## Hardware

### Inventory

| Item | Qty | Details | What it's for |
| --- | --- | --- | --- |
| Raspberry Pi Pico 2 W | 1 | RP2350 (two Cortex-M33 cores, run at 150 MHz), 520 KB RAM, 4 MB flash, Infineon CYW43439 radio (2.4 GHz Wi-Fi, Bluetooth 5.2 LE), Micro-USB. With pin headers, to plug into the adapter. | The scoreboard's computer: runs the Arduino firmware (`arduino/`) or CircuitPython 9.2.4 (this folder), the Wi-Fi network, the web app and the Bluetooth clickers. |
| Seengreat RGB Matrix Adapter Board for Raspberry Pi Pico | 1 | Revision V3.9 or later (V3.8's pinout is in `code.py` too). The Pico plugs into it; a 16-pin HUB75 socket for the panels' ribbon cable. | Connects the Pico's pins to the LED panels' HUB75 input. |
| Adafruit 64x32 RGB LED matrix panel, 4 mm pitch | 2 | Adafruit product 2278: 64x32 LEDs, 256 x 128 mm, HUB75, 1/16 scan, 5 V. Each comes with a HUB75 ribbon cable and a power lead. | Stacked one above the other into a 64x64 board, 256 x 256 mm, and chained together. |
| HUB75 ribbon cables (16-pin IDC) | 2 | Supplied with the panels. | Adapter to the bottom panel's input; the bottom panel's output to the top panel's input. |
| Panel power leads | 2 | Supplied with the panels (5 V to each panel's power socket). | Power to each panel. |
| USB power bank | 1 | Any USB power bank with a 5 V output; one with a 3 A port and 10,000 mAh or more gives headroom. Generic, no particular model. | Powers everything: the Pico and both panels. Adafruit rates a panel at up to about 4 A at full white, but the scoreboard lights only a small part of the LEDs, at the brightness set in Settings, and dims itself after 10 idle minutes. |
| USB cables | as needed | Generic. A **data** cable (Micro-USB to the Pico) for flashing; charge-only cables don't carry data. | Power from the bank; flashing firmware and the serial console from a computer. |
| Custom 3D-printed case | 1 | Made for this build. Its frame covers the outermost row of LEDs all round, so the layouts leave that edge dark (see "Case edge" below). | Holds the panels, the Pico and the adapter. |
| Bluetooth LE clickers: "AB Shutter3" camera remote | 2 (up to 4) | Generic two-button Bluetooth LE remote (shows as "AB Shutter3"), sold as a phone-camera shutter remote; runs on a coin cell (usually a CR2032). Both buttons send the same key. Any small Bluetooth LE keyboard or remote that advertises the HID service also works. | Scoring from the court with the Arduino firmware: press for the serving team, double press for the receiving team, hold to undo (see `arduino/README.md`). CircuitPython can't use the Pico's Bluetooth, so the clickers need the Arduino firmware. |
| A phone or tablet | 1 or more | Any with a web browser and Wi-Fi. | Starting matches, scoring, settings and history, through the web app. |

### Software used

| What | Version | Used for |
| --- | --- | --- |
| Arduino core for RP2040/RP2350 (Earle Philhower), with `arduino-cli` | 6.4.0 | Building the Arduino firmware. It's built for the Pico 2 W at 150 MHz with "IPv4 + Bluetooth" (see `arduino/README.md`); don't overclock, as 200 MHz garbled the panels. |
| Adafruit Protomatter (the panel driver), Adafruit GFX Library, ArduinoJson 7 | latest at the time of writing | Arduino libraries the firmware uses. Protomatter is copied into the sketch and patched (`arduino/tools/vendor_protomatter.py`). |
| BTstack (in the Arduino core) | the core's | Bluetooth LE; rebuilt with room for 4 clickers (`arduino/tools/btstack_pools.py`). |
| CircuitPython | 9.2.4 | The original version in this folder (optional). |

### Wiring

The Pico plugs into the Seengreat adapter, so there's nothing to wire by hand. The adapter connects these
Pico pins to the panels (V3.9 and later):

| Signal | Pico pins |
| --- | --- |
| Colour data (R1, G1, B1, R2, G2, B2) | GP2-GP7 |
| Row address (A, B, C, D) | GP8-GP11 |
| Clock | GP13 |
| Latch | GP14 |
| Output enable | GP15 |

The Pico's ribbon cable goes to the **bottom** screen, so the frame buffer's first 32 rows (team A) show
on the bottom screen and the next 32 (team B) on the top. The layouts are drawn for that. If you rewire or
swap the panels, the layouts need to change with them. The second panel in the chain is mounted upside-down
(the "serpentine" setting; toggle it in Settings or with `flip` if the lower half looks flipped).

## What is on the board

Top to bottom as you see it: the score call, team B's court (blue), team A's court (red), then the idle timer.

- **Court view (pickleball, badminton):** a bird's-eye view with the net where the two courts meet (white
  line). Each team's court has a line down the middle in the team's colour. The server and the receiver
  (the player on the diagonal court) stand at the outer edge of their court, a ball marks the server, and
  the other players stand toward the net. The call is `serving score - receiving score - server number`,
  with the digits in the team colours. Left/right can be set in Settings.
- Other sports use the standard stacked layout or the timed-game layout.
- Scoring animations (the same for every sport; they can be turned off in Settings): an ordinary point
  doesn't take over the board. The new score shows at once and the scorer's court (in the court view) or
  name and score (other layouts) glows in the team colour and fades back in about half a second. Winning a
  game, set or match plays a bigger animation on the winner's half while the other half shows the new
  score: a frame in the team's colour grows from the middle, then the caption ("GAME", "SET", "MATCH"),
  flashing for a set or match. Player names are 1-5 characters.
- **Case edge:** the board's case covers the outermost row of LEDs all round, so nothing is drawn there
  (`EDGE` in `panel.py`). As wired, that's columns 0 and 63 and frame-buffer rows 31 and 32; rows 0 and 63
  are where the screens meet in the middle and are still used.
- **Start screen** (no match running, or a finished match left alone for 3 minutes): it takes turns
  showing a QR code that a phone camera reads as "join this Wi-Fi" (the board's own network only: a home
  network's password is never shown), a QR code that opens the app, and the details as text (the Wi-Fi
  name, the password masked after its first character, and the IP address, in the 4x6 font). The QR
  codes are made on the board (`qr.py`) and cross the middle of the board, where the screens meet.
- **GP / SP / MP / BP** (game, set, match or break point) replace the idle timer, in the colour of the
  team that has it. After a rally that only moves the serve, **SIDE OUT** or **SERVER 2** shows there for
  2 seconds in the serving team's colour (S/OUT, SRV 2 in the standard layout).

Sports: pickleball, tennis, badminton, ping pong, volleyball, racquetball, foosball, air hockey, shuffleboard,
and timed games (basketball, soccer, hockey, football, custom). Every sport is two teams.

## Files

| File | What it does |
| --- | --- |
| `code.py` | Starts the display, Wi-Fi and web server; main loop; serial console |
| `panel.py` | All LED layouts (court view, standard, timed) |
| `anim.py`, `icons.py` | The scoring animation and the 8x8 sport icons (start-of-match splash) |
| `sports.py` | The rules and scoring for every sport |
| `scoreapp.py` | Match state, saving, and the HTTP API |
| `www/index.html` | The web app |
| `boot.py` | Chooses whether the drive is writable over USB (see below) |
| `fonts/` | 4x6 (public domain X11 font, ASCII only), 5x7, 6x10, 7x14 bold and the large score digits |

Needed CircuitPython libraries (in `lib/`): `adafruit_bitmap_font`, `adafruit_display_text`,
`adafruit_httpserver`, `adafruit_ticks`.

## Wi-Fi

It joins the network saved from the web app, or `SCOREBOARD_WIFI_SSID` / `SCOREBOARD_WIFI_PASSWORD` in
`settings.toml`. Otherwise it starts its own network (`SCOREBOARD_AP_SSID` / `SCOREBOARD_AP_PASSWORD`,
default name and password both "scoreboard"; set your own password in `settings.toml`; the Arduino
version uses the same defaults). The board is at `192.168.4.1` on its
own network, or `scoreboard.local`.

## Deploying changes

In normal mode CircuitPython owns the flash so games can be saved, and the drive is read-only from the
computer. To copy files over:

1. Type `devmode` in the serial console (the board restarts with the drive writable; games are not saved).
2. Copy the files to the CIRCUITPY drive. The board reloads on every save.
3. Delete `/devmode` from the drive and reset the board (button or replug) to go back to normal mode.

## Serial console (`/dev/ttyACM0`, 115200)

`help`, `status`, `a` / `b` (team A / B won the rally), `point` / `loss` (the remote's team / the other
team), `u` (undo), `api METHOD PATH [JSON]`, `snap` (dump the frame buffer), `flip`,
`fill COLOR [secs]` (solid colour on both screens, for checking brightness), `errors`, `devmode`, `reboot`.

Errors the board recovers from are also saved to `data/errors.txt` (with the free RAM at the time), so a
problem during play can be looked at afterwards: `errors` prints the log. If the board keeps running out of
RAM (3 times in 30 seconds), it saves and restarts itself, and the match carries on from where it was.
On Linux you need to be in the `uucp` group to open the port.

## HTTP API

The web app uses `/api/state`, `/api/match`, `/api/rally` and friends. For remotes, shortcuts and buttons
there are plain-text endpoints:

- `POST /api/w/a`, `/api/w/b`: team A / B won the rally
- `/api/w/point`, `/api/w/loss` (POST or GET): a rally for the remote's team / for the other team. Pick the
  remote's team in Settings.
- `POST /api/w/undo`, `/api/w/clock`

## History

The board keeps the last 20 finished or abandoned games (sets, in tennis and volleyball), each with its
full change log, in `data/games/` (`g<id>.json`), next to a short summary for the history list
(`s<id>.json`). Older ones are deleted. Only the game numbers are kept in RAM: the summaries are read from
flash one at a time when the history is asked for. (They used to be held in RAM, about 2.5 KB each.)

## RAM

The Pico 2 W has about 115 KB free while running, and it gets fragmented, so a single block of a few KB
can be missing even with plenty free. So nothing big is built in one piece: every API reply is sent in
pieces of about 512 bytes (`iter_json` in `scoreapp.py`, chunked HTTP), save files are written the same
way, and a phone that already has the latest state gets a few bytes (`{"same": true}`) instead of the whole
state every second. The start screen's font is unloaded during a match.

## The web app

- After each point you tap, a message says what happened, with an **Undo** button for a mis-tap.
- If the phone can't reach the board (phones often leave a Wi-Fi network without internet for mobile
  data), a red banner says so: scores tapped then don't count.
- Saving Wi-Fi settings with the password box empty keeps the saved password; tick "No password" for an
  open network.
- **Add to Home Screen** gives it an icon (`www/manifest.json`, icons drawn by `tools/make_icons.py`). On
  an iPhone it then opens full screen; Android adds a shortcut that opens in the browser (installing as an
  app needs https, which the board doesn't have).

## Remembered players

The board keeps a list of up to 30 player names (`data/roster.json`), most recently used first. Starting a
match adds its players, and on first use the list is seeded from the current match and the history. In
the web app's new-match form they appear as chips: tap one to put it in the next empty player spot (or in
the spot you last tapped), tap its **×** to forget it. The list is shared by every phone.
`GET /api/roster` returns `{"names": [...]}`; `POST /api/roster` with `{"add": "NAME"}` and/or
`{"remove": "NAME"}` changes it.

## Remote control

The Pico 2 W's own Bluetooth is not available in CircuitPython, so a Bluetooth remote cannot connect
directly. A Wi-Fi button or a small second board that calls `/api/w/point` and `/api/w/loss` works.

## Tests

The scoring rules, the app, the API and the storage are plain Python, so they're tested on the computer:

```
python3 -m unittest discover -s tests
```

`tests/test_display.py` also runs the real display code (`panel.py`, `anim.py`) against stand-in display
libraries in `tests/fakes/`, through the start screen, the court view, an animation, switching ends and the
other layouts. That catches crashes and wrong text, not what the LEDs look like (use `snap` on the board).
`tests/test_webapp.py` syntax-checks the web app's JavaScript if the `quickjs` package is installed
(`python3 -m pip install quickjs`, in a virtual environment); otherwise it is skipped.
`tests/` isn't copied to the Pico.

## Troubleshooting

- **Safe mode / blank display:** a soft reboot does not leave safe mode; use a hard reset or replug.
- **Text on the wrong screen or upside-down:** see the Hardware section (screen order, "flip").
- **Brightness looks different between screens:** run `fill white` to compare the screens at one colour.
