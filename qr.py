# QR codes for the start screen: a phone camera pointed at the board joins its Wi-Fi or opens the app.
# Plain Python, small enough for the Pico: byte mode, versions 1-4 (21x21 to 33x33 modules), error
# correction M where it fits, else L. That covers a Wi-Fi network name and password of up to about 60
# characters together. The layout follows ISO/IEC 18004; the mask is chosen by the standard's penalty.

# GF(256) for the Reed-Solomon error correction (polynomial 0x11D)
_EXP = bytearray(512)
_LOG = bytearray(256)
_x = 1
for _i in range(255):
    _EXP[_i] = _x
    _LOG[_x] = _i
    _x <<= 1
    if _x & 0x100:
        _x ^= 0x11D
for _i in range(255, 512):
    _EXP[_i] = _EXP[_i - 255]

# (version, level) -> (error correction codewords per block, blocks, data codewords per block)
_BLOCKS = {
    (1, "M"): (10, 1, 16), (1, "L"): (7, 1, 19),
    (2, "M"): (16, 1, 28), (2, "L"): (10, 1, 34),
    (3, "M"): (26, 1, 44), (3, "L"): (15, 1, 55),
    (4, "M"): (18, 2, 32), (4, "L"): (20, 1, 80),
}
_LEVEL_BITS = {"L": 1, "M": 0}
_ALIGN = {2: 18, 3: 22, 4: 26}  # the one alignment pattern's centre (row and column)


def _mul(a, b):
    return 0 if a == 0 or b == 0 else _EXP[_LOG[a] + _LOG[b]]


def _ec(data, n):
    """The n Reed-Solomon codewords for one block."""
    gen = bytearray([1])
    for i in range(n):  # times (x - a^i)
        nxt = bytearray(len(gen) + 1)
        for j, g in enumerate(gen):
            nxt[j] ^= g
            nxt[j + 1] ^= _mul(g, _EXP[i])
        gen = nxt
    rem = bytearray(n)
    for d in data:
        f = d ^ rem[0]
        rem = rem[1:] + bytearray(1)
        for j in range(n):
            rem[j] ^= _mul(gen[j + 1], f)
    return rem


def _codewords(text_bytes, version, level):
    ec_n, blocks, per = _BLOCKS[(version, level)]
    cap = blocks * per
    bits = []

    def put(value, n):
        for i in range(n - 1, -1, -1):
            bits.append((value >> i) & 1)

    put(0b0100, 4)  # byte mode
    put(len(text_bytes), 8)
    for b in text_bytes:
        put(b, 8)
    put(0, min(4, cap * 8 - len(bits)))  # terminator
    while len(bits) % 8:
        bits.append(0)
    data = bytearray(cap)
    for i in range(len(bits) // 8):
        v = 0
        for b in bits[i * 8:i * 8 + 8]:
            v = (v << 1) | b
        data[i] = v
    for i, pad in zip(range(len(bits) // 8, cap), [0xEC, 0x11] * cap):
        data[i] = pad
    chunks = [data[k * per:(k + 1) * per] for k in range(blocks)]
    ecs = [_ec(c, ec_n) for c in chunks]
    out = bytearray()
    for i in range(per):  # interleave the blocks (all the same length up to version 4)
        for c in chunks:
            out.append(c[i])
    for i in range(ec_n):
        for e in ecs:
            out.append(e[i])
    return out


def _format_bits(level, mask):
    data = (_LEVEL_BITS[level] << 3) | mask
    rem = data
    for _ in range(10):
        rem = (rem << 1) ^ ((rem >> 9) * 0x537)
    return ((data << 10) | (rem & 0x3FF)) ^ 0x5412


def _mask(m, x, y):
    if m == 0:
        return (x + y) % 2 == 0
    if m == 1:
        return y % 2 == 0
    if m == 2:
        return x % 3 == 0
    if m == 3:
        return (x + y) % 3 == 0
    if m == 4:
        return (x // 3 + y // 2) % 2 == 0
    if m == 5:
        return x * y % 2 + x * y % 3 == 0
    if m == 6:
        return (x * y % 2 + x * y % 3) % 2 == 0
    return ((x + y) % 2 + x * y % 3) % 2 == 0


class _Grid:
    def __init__(self, version):
        self.n = 17 + 4 * version
        self.dark = [bytearray(self.n) for _ in range(self.n)]  # [row][column], 1 = dark
        self.fixed = [bytearray(self.n) for _ in range(self.n)]  # function patterns (not data)

    def set(self, x, y, dark):
        self.dark[y][x] = 1 if dark else 0
        self.fixed[y][x] = 1


def _draw_format(g, level, mask):
    bits = _format_bits(level, mask)
    n = g.n
    for i in range(6):
        g.set(8, i, (bits >> i) & 1)
    g.set(8, 7, (bits >> 6) & 1)
    g.set(8, 8, (bits >> 7) & 1)
    g.set(7, 8, (bits >> 8) & 1)
    for i in range(9, 15):
        g.set(14 - i, 8, (bits >> i) & 1)
    for i in range(8):
        g.set(n - 1 - i, 8, (bits >> i) & 1)
    for i in range(8, 15):
        g.set(8, n - 15 + i, (bits >> i) & 1)
    g.set(8, n - 8, 1)  # the dark module


def _penalty(rows):
    n = len(rows)
    score = 0
    cols = [bytearray(rows[y][x] for y in range(n)) for x in range(n)]
    for line in rows + cols:  # runs of 5+ of a colour, and finder-like 1:1:3:1:1 patterns
        run, last = 0, -1
        for v in line:
            if v == last:
                run += 1
            else:
                if run >= 5:
                    score += run - 2
                run, last = 1, v
        if run >= 5:
            score += run - 2
        s = bytes(line)
        for pat in (b"\x01\x00\x01\x01\x01\x00\x01\x00\x00\x00\x00", b"\x00\x00\x00\x00\x01\x00\x01\x01\x01\x00\x01"):
            i = s.find(pat)
            while i >= 0:
                score += 40
                i = s.find(pat, i + 1)
    for y in range(n - 1):  # 2x2 blocks of one colour
        a, b = rows[y], rows[y + 1]
        for x in range(n - 1):
            if a[x] == a[x + 1] == b[x] == b[x + 1]:
                score += 3
    dark = sum(sum(r) for r in rows)
    score += (abs(dark * 20 - n * n * 10) // (n * n)) * 10  # balance of dark and light
    return score


def matrix(text):
    """The QR code for `text` as a list of rows (bytearrays, 1 = dark module), or None if it won't fit
    in version 4. Picks the smallest version, with error correction M where it fits."""
    data = text.encode() if isinstance(text, str) else bytes(text)
    for version in (1, 2, 3, 4):
        for level in ("M", "L"):
            ec_n, blocks, per = _BLOCKS[(version, level)]
            if len(data) + 2 <= blocks * per:  # 4-bit mode + 8-bit length: at most 2 bytes of overhead
                return _build(data, version, level)
    return None


def _build(data, version, level):
    words = _codewords(data, version, level)
    g = _Grid(version)
    n = g.n
    for cx, cy in ((3, 3), (n - 4, 3), (3, n - 4)):  # finder patterns with their separators
        for dy in range(-4, 5):
            for dx in range(-4, 5):
                x, y = cx + dx, cy + dy
                if 0 <= x < n and 0 <= y < n:
                    d = max(abs(dx), abs(dy))
                    g.set(x, y, d not in (2, 4))
    for i in range(n):  # timing patterns
        if not g.fixed[6][i]:
            g.set(i, 6, i % 2 == 0)
        if not g.fixed[i][6]:
            g.set(6, i, i % 2 == 0)
    if version in _ALIGN:
        c = _ALIGN[version]
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                g.set(c + dx, c + dy, max(abs(dx), abs(dy)) != 1)
    _draw_format(g, level, 0)  # reserves the format areas
    i, total = 0, len(words) * 8
    right = n - 1
    while right >= 1:  # data in two-module columns, zigzagging up and down from the bottom right
        if right == 6:
            right = 5
        for vert in range(n):
            for j in (0, 1):
                x = right - j
                y = (n - 1 - vert) if ((right + 1) & 2) == 0 else vert
                if not g.fixed[y][x] and i < total:
                    g.dark[y][x] = (words[i >> 3] >> (7 - (i & 7))) & 1
                    i += 1
        right -= 2
    best, best_rows = None, None
    for m in range(8):
        rows = [bytearray(r) for r in g.dark]
        for y in range(n):
            fixed, row = g.fixed[y], rows[y]
            for x in range(n):
                if not fixed[x] and _mask(m, x, y):
                    row[x] ^= 1
        trial = _Grid(version)
        trial.dark, trial.fixed = rows, [bytearray(r) for r in g.fixed]
        _draw_format(trial, level, m)
        p = _penalty(rows)
        if best is None or p < best:
            best, best_rows = p, rows
    return best_rows


def wifi_text(ssid, password):
    """What a phone camera reads as "join this Wi-Fi network"."""
    def esc(s):
        out = ""
        for ch in s:
            out += ("\\" + ch) if ch in '\\;,:"' else ch
        return out
    if password:
        return "WIFI:T:WPA;S:%s;P:%s;;" % (esc(ssid), esc(password))
    return "WIFI:T:nopass;S:%s;;" % esc(ssid)
