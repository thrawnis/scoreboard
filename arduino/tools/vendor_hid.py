"""Copy the Arduino core's BluetoothHIDMaster into the sketch (arduino/scoreboard/src/hidm) with one
addition: onRaw(), a callback with every field of every report the clicker sends.

The library only passes on a "consumer" key (what the AB Shutter3 sends) when it is pressed, never when
it is released, and a long press needs both. Re-run this after updating the core:

    python3 arduino/tools/vendor_hid.py
"""

import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEST = os.path.join(HERE, "..", "scoreboard", "src", "hidm")


def main():
    cores = sorted(glob.glob(os.path.expanduser(
        "~/.arduino15/packages/rp2040/hardware/rp2040/*/libraries/BluetoothHIDMaster/src")))
    if not cores:
        sys.exit("the rp2040 Arduino core isn't installed")
    src = cores[-1]
    h = open(os.path.join(src, "BluetoothHIDMaster.h")).read()
    c = open(os.path.join(src, "BluetoothHIDMaster.cpp")).read()

    anchor = "    void onConsumerKeyUp(void (*)(void *, int), void *cbData = nullptr);"
    assert anchor in h, "the library changed: update vendor_hid.py"
    h = h.replace(anchor, anchor + "\n    // (scoreboard) every field of every report: usage page, usage, value\n"
                  "    void onRaw(void (*cb)(void *, uint16_t, uint16_t, int32_t), void *cbData = nullptr) {\n"
                  "        _rawCB = cb;\n        _rawData = cbData;\n    }\n"
                  "    void (*_rawCB)(void *, uint16_t, uint16_t, int32_t) = nullptr;\n"
                  "    void *_rawData = nullptr;")
    anchor = "        btstack_hid_parser_get_field(parser, &usage_page, &usage, &value);"
    assert anchor in c, "the library changed: update vendor_hid.py"
    c = c.replace(anchor, anchor + "\n        if (_rawCB) {\n            _rawCB(_rawData, usage_page, usage, value);  // (scoreboard)\n        }")
    os.makedirs(DEST, exist_ok=True)
    note = "// Copied from %s by arduino/tools/vendor_hid.py, with onRaw() added: don't edit by hand.\n" % src
    open(os.path.join(DEST, "BluetoothHIDMaster.h"), "w").write(note + h)
    open(os.path.join(DEST, "BluetoothHIDMaster.cpp"), "w").write(note + c)
    print("vendored", src, "->", os.path.normpath(DEST))


if __name__ == "__main__":
    main()
