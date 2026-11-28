// Port of qr.py: see qr.h. The steps follow ISO/IEC 18004 as the Python version does, in the same order.
#include "qr.h"

#include <cstdlib>
#include <cstring>

namespace qr {

namespace {

uint8_t EXP[512], LOG[256];
bool tablesReady = false;

void tables() {
  if (tablesReady) return;
  int x = 1;
  for (int i = 0; i < 255; i++) {
    EXP[i] = (uint8_t)x;
    LOG[x] = (uint8_t)i;
    x <<= 1;
    if (x & 0x100) x ^= 0x11D;
  }
  for (int i = 255; i < 512; i++) EXP[i] = EXP[i - 255];
  tablesReady = true;
}

uint8_t mul(uint8_t a, uint8_t b) { return (a == 0 || b == 0) ? 0 : EXP[LOG[a] + LOG[b]]; }

struct Blocks {
  int ec, blocks, per;
};

bool blocksFor(int version, char level, Blocks &out) {
  static const struct {
    int v;
    char l;
    Blocks b;
  } T[] = {{1, 'M', {10, 1, 16}}, {1, 'L', {7, 1, 19}},  {2, 'M', {16, 1, 28}}, {2, 'L', {10, 1, 34}},
           {3, 'M', {26, 1, 44}}, {3, 'L', {15, 1, 55}}, {4, 'M', {18, 2, 32}}, {4, 'L', {20, 1, 80}}};
  for (auto &t : T)
    if (t.v == version && t.l == level) {
      out = t.b;
      return true;
    }
  return false;
}

std::vector<uint8_t> ecWords(const std::vector<uint8_t> &data, int n) {
  std::vector<uint8_t> gen{1};
  for (int i = 0; i < n; i++) {
    std::vector<uint8_t> nxt(gen.size() + 1, 0);
    for (size_t j = 0; j < gen.size(); j++) {
      nxt[j] ^= gen[j];
      nxt[j + 1] ^= mul(gen[j], EXP[i]);
    }
    gen = nxt;
  }
  std::vector<uint8_t> rem(n, 0);
  for (uint8_t d : data) {
    uint8_t f = d ^ rem[0];
    rem.erase(rem.begin());
    rem.push_back(0);
    for (int j = 0; j < n; j++) rem[j] ^= mul(gen[j + 1], f);
  }
  return rem;
}

std::vector<uint8_t> codewords(const std::string &text, int version, char level) {
  Blocks b;
  blocksFor(version, level, b);
  int cap = b.blocks * b.per;
  std::vector<uint8_t> bits;
  auto put = [&](int value, int n) {
    for (int i = n - 1; i >= 0; i--) bits.push_back((value >> i) & 1);
  };
  put(4, 4);  // byte mode
  put((int)text.size(), 8);
  for (unsigned char c : text) put(c, 8);
  int term = std::min(4, cap * 8 - (int)bits.size());
  put(0, term);
  while (bits.size() % 8) bits.push_back(0);
  std::vector<uint8_t> data(cap, 0);
  size_t used = bits.size() / 8;
  for (size_t i = 0; i < used; i++) {
    int v = 0;
    for (int k = 0; k < 8; k++) v = (v << 1) | bits[i * 8 + k];
    data[i] = (uint8_t)v;
  }
  for (size_t i = used, k = 0; i < (size_t)cap; i++, k++) data[i] = (k % 2 == 0) ? 0xEC : 0x11;
  std::vector<std::vector<uint8_t>> chunks, ecs;
  for (int k = 0; k < b.blocks; k++) {
    chunks.emplace_back(data.begin() + k * b.per, data.begin() + (k + 1) * b.per);
    ecs.push_back(ecWords(chunks.back(), b.ec));
  }
  std::vector<uint8_t> out;
  for (int i = 0; i < b.per; i++)
    for (auto &c : chunks) out.push_back(c[i]);
  for (int i = 0; i < b.ec; i++)
    for (auto &e : ecs) out.push_back(e[i]);
  return out;
}

int formatBits(char level, int mask) {
  int data = ((level == 'L' ? 1 : 0) << 3) | mask;
  int rem = data;
  for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  return ((data << 10) | (rem & 0x3FF)) ^ 0x5412;
}

bool maskAt(int m, int x, int y) {
  switch (m) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
  }
}

struct Grid {
  int n;
  Matrix dark, fixed;
  explicit Grid(int version) : n(17 + 4 * version), dark(n, std::vector<uint8_t>(n, 0)), fixed(n, std::vector<uint8_t>(n, 0)) {}
  void set(int x, int y, bool d) {
    dark[y][x] = d ? 1 : 0;
    fixed[y][x] = 1;
  }
};

void drawFormat(Grid &g, char level, int mask) {
  int bits = formatBits(level, mask), n = g.n;
  for (int i = 0; i < 6; i++) g.set(8, i, (bits >> i) & 1);
  g.set(8, 7, (bits >> 6) & 1);
  g.set(8, 8, (bits >> 7) & 1);
  g.set(7, 8, (bits >> 8) & 1);
  for (int i = 9; i < 15; i++) g.set(14 - i, 8, (bits >> i) & 1);
  for (int i = 0; i < 8; i++) g.set(n - 1 - i, 8, (bits >> i) & 1);
  for (int i = 8; i < 15; i++) g.set(8, n - 15 + i, (bits >> i) & 1);
  g.set(8, n - 8, 1);  // the dark module
}

int penalty(const Matrix &rows) {
  int n = (int)rows.size(), score = 0;
  std::vector<std::vector<uint8_t>> lines = rows;
  for (int x = 0; x < n; x++) {
    std::vector<uint8_t> col(n);
    for (int y = 0; y < n; y++) col[y] = rows[y][x];
    lines.push_back(col);
  }
  static const uint8_t P1[] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0}, P2[] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1};
  for (auto &line : lines) {
    int run = 0, last = -1;
    for (uint8_t v : line) {
      if (v == last) {
        run++;
      } else {
        if (run >= 5) score += run - 2;
        run = 1;
        last = v;
      }
    }
    if (run >= 5) score += run - 2;
    for (int i = 0; i + 11 <= n; i++) {
      if (!memcmp(&line[i], P1, 11)) score += 40;
      if (!memcmp(&line[i], P2, 11)) score += 40;
    }
  }
  for (int y = 0; y + 1 < n; y++)
    for (int x = 0; x + 1 < n; x++)
      if (rows[y][x] == rows[y][x + 1] && rows[y][x] == rows[y + 1][x] && rows[y][x] == rows[y + 1][x + 1]) score += 3;
  int dark = 0;
  for (auto &r : rows)
    for (uint8_t v : r) dark += v;
  score += (std::abs(dark * 20 - n * n * 10) / (n * n)) * 10;
  return score;
}

Matrix build(const std::string &text, int version, char level) {
  std::vector<uint8_t> words = codewords(text, version, level);
  Grid g(version);
  int n = g.n;
  int centres[3][2] = {{3, 3}, {n - 4, 3}, {3, n - 4}};
  for (auto &c : centres)
    for (int dy = -4; dy <= 4; dy++)
      for (int dx = -4; dx <= 4; dx++) {
        int x = c[0] + dx, y = c[1] + dy;
        if (x >= 0 && x < n && y >= 0 && y < n) {
          int d = std::max(std::abs(dx), std::abs(dy));
          g.set(x, y, d != 2 && d != 4);
        }
      }
  for (int i = 0; i < n; i++) {
    if (!g.fixed[6][i]) g.set(i, 6, i % 2 == 0);
    if (!g.fixed[i][6]) g.set(6, i, i % 2 == 0);
  }
  if (version >= 2) {
    int c = version == 2 ? 18 : version == 3 ? 22 : 26;
    for (int dy = -2; dy <= 2; dy++)
      for (int dx = -2; dx <= 2; dx++) g.set(c + dx, c + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
  }
  drawFormat(g, level, 0);  // reserves the format areas
  size_t i = 0, total = words.size() * 8;
  for (int right = n - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < n; vert++)
      for (int j = 0; j < 2; j++) {
        int x = right - j;
        int y = ((right + 1) & 2) == 0 ? n - 1 - vert : vert;
        if (!g.fixed[y][x] && i < total) {
          g.dark[y][x] = (words[i >> 3] >> (7 - (i & 7))) & 1;
          i++;
        }
      }
  }
  int best = -1;
  Matrix bestRows;
  for (int m = 0; m < 8; m++) {
    Grid trial = g;
    for (int y = 0; y < n; y++)
      for (int x = 0; x < n; x++)
        if (!g.fixed[y][x] && maskAt(m, x, y)) trial.dark[y][x] ^= 1;
    drawFormat(trial, level, m);
    int p = penalty(trial.dark);
    if (best < 0 || p < best) {
      best = p;
      bestRows = trial.dark;
    }
  }
  return bestRows;
}

}  // namespace

Matrix matrix(const std::string &text) {
  tables();
  for (int version = 1; version <= 4; version++)
    for (char level : {'M', 'L'}) {
      Blocks b;
      blocksFor(version, level, b);
      if ((int)text.size() + 2 <= b.blocks * b.per) return build(text, version, level);
    }
  return Matrix();
}

std::string wifiText(const std::string &ssid, const std::string &password) {
  auto esc = [](const std::string &s) {
    std::string out;
    for (char c : s) {
      if (strchr("\\;,:\"", c)) out += '\\';
      out += c;
    }
    return out;
  };
  if (!password.empty()) return "WIFI:T:WPA;S:" + esc(ssid) + ";P:" + esc(password) + ";;";
  return "WIFI:T:nopass;S:" + esc(ssid) + ";;";
}

}  // namespace qr
