"""Draw the web app's home-screen icons (www/icon-*.png, www/apple-touch-icon.png): the board's court view,
team B's court in blue over team A's in red, the white net between them and a yellow ball. Needs Pillow;
run on the computer, not the board:  python3 tools/make_icons.py
"""

import os

from PIL import Image, ImageDraw

WWW = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "www")
BG, RED, BLUE, NET, BALL = (16, 20, 24), (255, 48, 0), (0, 144, 255), (255, 255, 255), (255, 208, 0)


def draw(size=1024):
    im = Image.new("RGB", (size, size), BG)  # full-bleed: the phone rounds the corners itself
    d = ImageDraw.Draw(im)
    s = size / 64  # drawn on the board's 64x64 grid
    line = max(2, round(2.4 * s))

    def box(x0, y0, x1, y1, color):
        d.rectangle([x0 * s, y0 * s, x1 * s, y1 * s], outline=color, width=line)

    box(10, 9, 54, 31, BLUE)  # team B's court (the top of the board)
    box(10, 33, 54, 55, RED)  # team A's court
    d.line([32 * s, 9 * s, 32 * s, 31 * s], fill=BLUE, width=line)  # service-court dividers
    d.line([32 * s, 33 * s, 32 * s, 55 * s], fill=RED, width=line)
    d.rectangle([8 * s, 31.2 * s, 56 * s, 32.8 * s], fill=NET)  # the net
    r = 3.6 * s
    cx, cy = 43 * s, 44 * s
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=BALL)  # the ball, in the server's court
    return im


def main():
    big = draw()
    for name, px in (("icon-512.png", 512), ("icon-192.png", 192), ("apple-touch-icon.png", 180)):
        path = os.path.join(WWW, name)
        big.resize((px, px), Image.LANCZOS).save(path, optimize=True)
        print(path, os.path.getsize(path), "bytes")


if __name__ == "__main__":
    main()
