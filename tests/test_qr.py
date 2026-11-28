"""The QR encoder (qr.py) that draws the start screen's codes. When zbarimg (the zbar tools) and Pillow are
installed, the codes are also decoded the way a phone camera would read them; otherwise only their
structure is checked."""

import os
import random
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import qr  # noqa: E402

try:
    from PIL import Image
except ImportError:
    Image = None
ZBAR = shutil.which("zbarimg")


def decode(rows, quiet=2, zoom=6):
    """What zbarimg reads from the code drawn dark-on-light with `quiet` light modules round it."""
    n = len(rows)
    im = Image.new("L", ((n + 2 * quiet) * zoom,) * 2, 255)
    for y, row in enumerate(rows):
        for x, v in enumerate(row):
            if v:
                im.paste(0, ((x + quiet) * zoom, (y + quiet) * zoom, (x + quiet + 1) * zoom, (y + quiet + 1) * zoom))
    return decode_image(im)


def decode_image(im):
    d = tempfile.mkdtemp()
    try:
        path = os.path.join(d, "code.png")
        im.save(path)
        out = subprocess.run([ZBAR, "-q", "--raw", path], capture_output=True, text=True).stdout
        return out[:-1] if out.endswith("\n") else out
    finally:
        shutil.rmtree(d, ignore_errors=True)


class Structure(unittest.TestCase):
    def test_sizes(self):
        self.assertEqual(len(qr.matrix("A")), 21)
        self.assertEqual(len(qr.matrix("http://192.168.4.1/")), 25)
        self.assertEqual(len(qr.matrix(qr.wifi_text("Scoreboard", "pickleball"))), 29)  # the board's own
        self.assertEqual(len(qr.matrix("x" * 62)), 33)
        self.assertIsNone(qr.matrix("x" * 79))  # beyond version 4: the board shows text only

    def test_finder_patterns(self):
        rows = qr.matrix("hello")
        n = len(rows)
        for cx, cy in ((3, 3), (n - 4, 3), (3, n - 4)):
            self.assertEqual(rows[cy][cx], 1)  # the centre
            self.assertEqual(rows[cy][cx + 2], 0)  # the light ring
            self.assertEqual(rows[cy][cx + 3], 1)  # the dark ring

    def test_wifi_text_escapes_special_characters(self):
        self.assertEqual(qr.wifi_text("Scoreboard", "pickleball"), "WIFI:T:WPA;S:Scoreboard;P:pickleball;;")
        self.assertEqual(qr.wifi_text('a;b,c:"d\\', "p;w"), 'WIFI:T:WPA;S:a\\;b\\,c\\:\\"d\\\\;P:p\\;w;;')
        self.assertEqual(qr.wifi_text("Open", ""), "WIFI:T:nopass;S:Open;;")


@unittest.skipUnless(ZBAR and Image, "needs zbarimg and Pillow")
class Decodes(unittest.TestCase):
    def test_the_boards_codes(self):
        for text in (qr.wifi_text("Scoreboard", "pickleball"), "http://192.168.4.1/", "http://192.168.100.200/"):
            self.assertEqual(decode(qr.matrix(text)), text)

    def test_every_version_and_level_at_full_capacity(self):
        for (version, level), (_, blocks, per) in qr._BLOCKS.items():
            text = "z" * (blocks * per - 2)
            self.assertEqual(decode(qr._build(text.encode(), version, level)), text, (version, level))

    def test_random_texts(self):
        rng = random.Random(7)
        alphabet = "abcXYZ019 !@#;:,\\\"-_."
        for length in range(1, 63, 3):
            text = "".join(rng.choice(alphabet) for _ in range(length))
            self.assertEqual(decode(qr.matrix(text)), text)


if __name__ == "__main__":
    unittest.main()
