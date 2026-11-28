"""The board runs CircuitPython, whose built-in types lack some of CPython's methods. The other tests run on
CPython, where these work, so a call to one passes every test and then fails on the board: a finished
match's status once used str.capitalize(), and from then on every request to the board failed.

This test refuses calls to the str methods CircuitPython 9 doesn't have, in the files copied to the board.
"""

import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
BOARD_FILES = ("anim.py", "boot.py", "code.py", "colors.py", "httpfix.py", "icons.py", "panel.py", "qr.py",
               "scoreapp.py", "sports.py")
# str methods CPython has and CircuitPython 9 doesn't
MISSING = ("capitalize", "casefold", "title", "swapcase", "zfill", "ljust", "rjust", "expandtabs",
           "isalnum", "isascii", "isdecimal", "isidentifier", "isnumeric", "isprintable", "istitle",
           "translate", "maketrans", "format_map", "removeprefix", "removesuffix")


class CircuitPythonCompat(unittest.TestCase):
    def test_no_str_methods_the_board_lacks(self):
        pattern = re.compile(r"\.(%s)\(" % "|".join(MISSING))
        found = []
        for name in BOARD_FILES:
            with open(os.path.join(ROOT, name)) as f:
                for n, line in enumerate(f, 1):
                    code = line.split("#", 1)[0]
                    m = pattern.search(code)
                    if m:
                        found.append("%s:%d uses .%s()" % (name, n, m.group(1)))
        self.assertEqual(found, [], "not available on CircuitPython")


if __name__ == "__main__":
    unittest.main()
