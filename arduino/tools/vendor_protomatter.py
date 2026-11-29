"""Copy Adafruit Protomatter (the HUB75 panel driver) into the sketch (arduino/scoreboard/src/protomatter)
with its refresh interrupt in RAM.

Protomatter marks its interrupt-time code with IRAM_ATTR so a port can put it in RAM, but on the RP2040/
RP2350 under Arduino that is defined to nothing, so the refresh runs from flash. With the other core busy
(Wi-Fi, the web server, drawing) the two cores contend for flash, the interrupt waits for its own code,
and the refresh timing wobbles: flicker. (CircuitPython builds the same code into RAM.) Here IRAM_ATTR
puts it in the .time_critical section, which the Pico's start-up copies to RAM, and the RP2040 port's
interrupt handlers and timer functions get it too.

    python3 arduino/tools/vendor_protomatter.py
"""

import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.expanduser("~/Arduino/libraries/Adafruit_Protomatter/src")
DEST = os.path.join(HERE, "..", "scoreboard", "src", "protomatter")


def patch(path, edits):
    s = open(path).read()
    for old, new in edits:
        if old not in s:
            sys.exit("%s: %r not found: the library changed, update vendor_protomatter.py" % (path, old))
        s = s.replace(old, new)
    open(path, "w").write(s)


def main():
    if not os.path.isdir(SRC):
        sys.exit("Adafruit Protomatter isn't installed (arduino-cli lib install \"Adafruit Protomatter\")")
    if os.path.isdir(DEST):
        shutil.rmtree(DEST)
    shutil.copytree(SRC, DEST)
    note = "// Copied from Adafruit Protomatter by arduino/tools/vendor_protomatter.py (interrupt code in RAM)\n"
    attr = ('#if (defined(ARDUINO_ARCH_RP2040) || defined(PICO_RP2350)) && !defined(IRAM_ATTR)\n'
            '#define IRAM_ATTR __attribute__((section(".time_critical.protomatter")))  // in RAM\n'
            '#endif\n')
    patch(os.path.join(DEST, "arch", "arch.h"), [
        ("#if !defined(IRAM_ATTR)", attr + "#if !defined(IRAM_ATTR)"),
        # The row handler's delays: delayMicroseconds() is in flash. A busy wait on the hardware timer,
        # inlined, stays in RAM with the handler (the panels' core must not touch flash: see the sketch).
        ("#define _PM_delayMicroseconds(us) delayMicroseconds(us)",
         "#if defined(ARDUINO_ARCH_RP2040)\n#include <hardware/timer.h>\n"
         "static inline __attribute__((always_inline)) void _PM_ram_delay_us(uint32_t us) {\n"
         "  uint32_t t0 = timer_hw->timerawl;\n  while (timer_hw->timerawl - t0 < us) {\n  }\n}\n"
         "#define _PM_delayMicroseconds(us) _PM_ram_delay_us(us)\n#else\n"
         "#define _PM_delayMicroseconds(us) delayMicroseconds(us)\n#endif"),
    ])
    s = open(os.path.join(DEST, "arch", "arch.h")).read()
    open(os.path.join(DEST, "arch", "arch.h"), "w").write(note + attr + s)  # before the per-chip headers
    patch(os.path.join(DEST, "arch", "rp2040.h"), [
        ("static void _PM_PWM_ISR(void) {", "IRAM_ATTR static void _PM_PWM_ISR(void) {"),
        ("static void _PM_timerISR(void) {", "IRAM_ATTR static void _PM_timerISR(void) {"),
        ("inline void _PM_timerStart(Protomatter_core *core, uint32_t period) {",
         "IRAM_ATTR inline void _PM_timerStart(Protomatter_core *core, uint32_t period) {"),
        ("inline uint32_t _PM_timerGetCount(Protomatter_core *core) {",
         "IRAM_ATTR inline uint32_t _PM_timerGetCount(Protomatter_core *core) {"),
        ("uint32_t _PM_timerStop(Protomatter_core *core) {", "IRAM_ATTR uint32_t _PM_timerStop(Protomatter_core *core) {"),
        # A slower data clock to the panels (at 150 MHz: was 3 + 1 NOPs). The signal is marginal on this
        # wiring: at 200 MHz the panels showed static, and at 150 MHz they still did now and then.
        ("#elif (F_CPU >= 125000000)\n#define _PM_clockHoldLow asm(\"nop; nop; nop;\");\n"
         "#define _PM_clockHoldHigh asm(\"nop;\");",
         "#elif (F_CPU >= 125000000)\n#define _PM_clockHoldLow asm(\"nop; nop; nop; nop; nop; nop;\");\n"
         "#define _PM_clockHoldHigh asm(\"nop; nop; nop; nop; nop;\");"),
    ])
    print("vendored", SRC, "->", os.path.normpath(DEST))


if __name__ == "__main__":
    main()
