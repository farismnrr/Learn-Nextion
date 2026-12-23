#include "qrcode.h"

#include <stdlib.h>
#include <string.h>

namespace qr {

namespace {

// Level L, versions 1 to 14: error correction codewords per block and number of blocks.
const int8_t ECC_PER_BLOCK[MAX_VERSION + 1] = {-1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30};
const int8_t BLOCKS[MAX_VERSION + 1] = {-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4};

constexpr int MAX_RAW_CODEWORDS = 581;  // version 14
constexpr int MAX_BLOCK = 146;
constexpr int PENALTY_N1 = 3, PENALTY_N2 = 3, PENALTY_N3 = 40, PENALTY_N4 = 10;

int rawModules(int ver) {
  int n = (16 * ver + 128) * ver + 64;
  if (ver >= 2) {
    const int align = ver / 7 + 2;
    n -= (25 * align - 10) * align - 55;
    if (ver >= 7) n -= 36;
  }
  return n;
}

int dataCodewords(int ver) { return rawModules(ver) / 8 - ECC_PER_BLOCK[ver] * BLOCKS[ver]; }

uint8_t gfMultiply(uint8_t x, uint8_t y) {
  int z = 0;
  for (int i = 7; i >= 0; i--) {
    z = (z << 1) ^ ((z >> 7) * 0x11D);
    z ^= ((y >> i) & 1) * x;
  }
  return static_cast<uint8_t>(z);
}

void divisor(int degree, uint8_t *out) {
  memset(out, 0, degree);
  out[degree - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; i++) {
    for (int j = 0; j < degree; j++) {
      out[j] = gfMultiply(out[j], root);
      if (j + 1 < degree) out[j] ^= out[j + 1];
    }
    root = gfMultiply(root, 0x02);
  }
}

void remainder(const uint8_t *data, int length, const uint8_t *gen, int degree, uint8_t *out) {
  memset(out, 0, degree);
  for (int i = 0; i < length; i++) {
    const uint8_t factor = data[i] ^ out[0];
    memmove(out, out + 1, degree - 1);
    out[degree - 1] = 0;
    for (int j = 0; j < degree; j++) out[j] ^= gfMultiply(gen[j], factor);
  }
}

bool bit(uint32_t value, int i) { return (value >> i) & 1; }

// Working state of one encode: the modules, and which of them belong to the fixed patterns.
struct Grid {
  int size;
  uint8_t modules[(MAX_SIZE * MAX_SIZE + 7) / 8];
  uint8_t fixed[(MAX_SIZE * MAX_SIZE + 7) / 8];

  bool get(int x, int y) const {
    const int at = y * size + x;
    return (modules[at >> 3] >> (at & 7)) & 1;
  }
  void set(int x, int y, bool on) {
    const int at = y * size + x;
    if (on) modules[at >> 3] |= 1 << (at & 7);
    else modules[at >> 3] &= ~(1 << (at & 7));
  }
  bool isFixed(int x, int y) const {
    const int at = y * size + x;
    return (fixed[at >> 3] >> (at & 7)) & 1;
  }
  void setFixed(int x, int y, bool on) {
    set(x, y, on);
    const int at = y * size + x;
    fixed[at >> 3] |= 1 << (at & 7);
  }
};

void drawFinder(Grid &g, int cx, int cy) {
  for (int dy = -4; dy <= 4; dy++) {
    for (int dx = -4; dx <= 4; dx++) {
      const int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
      const int x = cx + dx, y = cy + dy;
      if (x >= 0 && x < g.size && y >= 0 && y < g.size) g.setFixed(x, y, dist != 2 && dist != 4);
    }
  }
}

void drawAlignment(Grid &g, int cx, int cy) {
  for (int dy = -2; dy <= 2; dy++)
    for (int dx = -2; dx <= 2; dx++) g.setFixed(cx + dx, cy + dy, (abs(dx) > abs(dy) ? abs(dx) : abs(dy)) != 1);
}

void drawFormat(Grid &g, int mask) {
  const uint32_t data = (1u << 3) | mask;  // level L is 01
  uint32_t rem = data;
  for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  const uint32_t bits = ((data << 10) | rem) ^ 0x5412;
  for (int i = 0; i <= 5; i++) g.setFixed(8, i, bit(bits, i));
  g.setFixed(8, 7, bit(bits, 6));
  g.setFixed(8, 8, bit(bits, 7));
  g.setFixed(7, 8, bit(bits, 8));
  for (int i = 9; i < 15; i++) g.setFixed(14 - i, 8, bit(bits, i));
  for (int i = 0; i < 8; i++) g.setFixed(g.size - 1 - i, 8, bit(bits, i));
  for (int i = 8; i < 15; i++) g.setFixed(8, g.size - 15 + i, bit(bits, i));
  g.setFixed(8, g.size - 8, true);  // the one always dark module
}

void drawVersion(Grid &g, int ver) {
  if (ver < 7) return;
  uint32_t rem = ver;
  for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
  const uint32_t bits = (static_cast<uint32_t>(ver) << 12) | rem;
  for (int i = 0; i < 18; i++) {
    const int a = g.size - 11 + i % 3, b = i / 3;
    g.setFixed(a, b, bit(bits, i));
    g.setFixed(b, a, bit(bits, i));
  }
}

void drawFixed(Grid &g, int ver) {
  for (int i = 0; i < g.size; i++) {
    g.setFixed(6, i, i % 2 == 0);
    g.setFixed(i, 6, i % 2 == 0);
  }
  drawFinder(g, 3, 3);
  drawFinder(g, g.size - 4, 3);
  drawFinder(g, 3, g.size - 4);
  if (ver > 1) {
    const int count = ver / 7 + 2;
    const int step = (ver * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
    int at[8];
    at[0] = 6;
    for (int i = count - 1, pos = g.size - 7; i >= 1; i--, pos -= step) at[i] = pos;
    for (int i = 0; i < count; i++)
      for (int j = 0; j < count; j++)
        if (!((i == 0 && j == 0) || (i == 0 && j == count - 1) || (i == count - 1 && j == 0))) drawAlignment(g, at[i], at[j]);
  }
  drawFormat(g, 0);  // only to mark its modules as fixed; the real one is drawn with the mask
  drawVersion(g, ver);
}

void drawCodewords(Grid &g, const uint8_t *all, int count) {
  int i = 0;
  for (int right = g.size - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < g.size; vert++) {
      for (int j = 0; j < 2; j++) {
        const int x = right - j;
        const bool upward = ((right + 1) & 2) == 0;
        const int y = upward ? g.size - 1 - vert : vert;
        if (!g.isFixed(x, y) && i < count * 8) {
          g.set(x, y, bit(all[i >> 3], 7 - (i & 7)));
          i++;
        }
      }
    }
  }
}

void applyMask(Grid &g, int mask) {
  for (int y = 0; y < g.size; y++) {
    for (int x = 0; x < g.size; x++) {
      bool flip = false;
      switch (mask) {
        case 0: flip = (x + y) % 2 == 0; break;
        case 1: flip = y % 2 == 0; break;
        case 2: flip = x % 3 == 0; break;
        case 3: flip = (x + y) % 3 == 0; break;
        case 4: flip = (x / 3 + y / 2) % 2 == 0; break;
        case 5: flip = x * y % 2 + x * y % 3 == 0; break;
        case 6: flip = (x * y % 2 + x * y % 3) % 2 == 0; break;
        default: flip = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
      }
      if (flip && !g.isFixed(x, y)) g.set(x, y, !g.get(x, y));
    }
  }
}

// The standard's penalty rules, as the reference encoders score them.
int finderPatterns(const int h[7]) {
  const int n = h[1];
  const bool core = n > 0 && h[2] == n && h[3] == n * 3 && h[4] == n && h[5] == n;
  return (core && h[0] >= n * 4 && h[6] >= n ? 1 : 0) + (core && h[6] >= n * 4 && h[0] >= n ? 1 : 0);
}
void addRun(int size, int length, int h[7]) {
  if (h[0] == 0) length += size;  // the white border before the first run
  memmove(h + 1, h, 6 * sizeof(int));
  h[0] = length;
}
int endRuns(int size, bool color, int length, int h[7]) {
  if (color) {
    addRun(size, length, h);
    length = 0;
  }
  length += size;
  addRun(size, length, h);
  return finderPatterns(h);
}

int penalty(const Grid &g) {
  int result = 0;
  for (int pass = 0; pass < 2; pass++) {  // rows, then columns
    for (int a = 0; a < g.size; a++) {
      bool color = false;
      int run = 0, h[7] = {0, 0, 0, 0, 0, 0, 0};
      for (int b = 0; b < g.size; b++) {
        const bool m = pass == 0 ? g.get(b, a) : g.get(a, b);
        if (m == color) {
          run++;
          if (run == 5) result += PENALTY_N1;
          else if (run > 5) result++;
        } else {
          addRun(g.size, run, h);
          if (!color) result += finderPatterns(h) * PENALTY_N3;
          color = m;
          run = 1;
        }
      }
      result += endRuns(g.size, color, run, h) * PENALTY_N3;
    }
  }
  int dark = 0;
  for (int y = 0; y < g.size; y++) {
    for (int x = 0; x < g.size; x++) {
      const bool c = g.get(x, y);
      if (c) dark++;
      if (x < g.size - 1 && y < g.size - 1 && c == g.get(x + 1, y) && c == g.get(x, y + 1) && c == g.get(x + 1, y + 1)) result += PENALTY_N2;
    }
  }
  const int total = g.size * g.size;
  const int k = (abs(dark * 20 - total * 10) + total - 1) / total - 1;
  return result + k * PENALTY_N4;
}

class Bits {
public:
  explicit Bits(uint8_t *out) : out_(out) {}
  void add(uint32_t value, int count) {
    for (int i = count - 1; i >= 0; i--, length_++) {
      if (bit(value, i)) out_[length_ >> 3] |= 0x80 >> (length_ & 7);
    }
  }
  int length() const { return length_; }

private:
  uint8_t *out_;
  int length_ = 0;
};

}  // namespace

bool encode(const char *text, size_t length, Code &out, int forcedMask) {
  out.clear();
  if (!text || length == 0 || length > MAX_TEXT || forcedMask > 7) return false;

  int ver = 1;
  for (; ver <= MAX_VERSION; ver++) {
    const int countBits = ver <= 9 ? 8 : 16;
    if (4 + countBits + 8 * static_cast<int>(length) <= dataCodewords(ver) * 8) break;
  }
  if (ver > MAX_VERSION) return false;

  const int capacity = dataCodewords(ver);
  uint8_t data[MAX_RAW_CODEWORDS] = {0};
  Bits bits(data);
  bits.add(0x4, 4);  // byte mode
  bits.add(static_cast<uint32_t>(length), ver <= 9 ? 8 : 16);
  for (size_t i = 0; i < length; i++) bits.add(static_cast<uint8_t>(text[i]), 8);
  const int terminator = capacity * 8 - bits.length() < 4 ? capacity * 8 - bits.length() : 4;
  bits.add(0, terminator);
  bits.add(0, (8 - bits.length() % 8) % 8);
  for (uint8_t pad = 0xEC; bits.length() < capacity * 8; pad ^= 0xEC ^ 0x11) bits.add(pad, 8);

  // Error correction per block, then data and error correction interleaved.
  const int blocks = BLOCKS[ver], eccLength = ECC_PER_BLOCK[ver];
  const int raw = rawModules(ver) / 8;
  const int shortBlocks = blocks - raw % blocks, shortLength = raw / blocks;
  uint8_t gen[30], ecc[4][30];
  divisor(eccLength, gen);
  int start[4], used = 0;
  for (int b = 0; b < blocks; b++) {
    const int dataLength = shortLength - eccLength + (b < shortBlocks ? 0 : 1);
    start[b] = used;
    remainder(data + used, dataLength, gen, eccLength, ecc[b]);
    used += dataLength;
  }
  uint8_t all[MAX_RAW_CODEWORDS];
  int at = 0;
  for (int col = 0; col < shortLength - eccLength + 1; col++)
    for (int b = 0; b < blocks; b++)
      if (col < shortLength - eccLength + (b < shortBlocks ? 0 : 1)) all[at++] = data[start[b] + col];
  for (int col = 0; col < eccLength; col++)
    for (int b = 0; b < blocks; b++) all[at++] = ecc[b][col];

  Grid g;
  memset(&g, 0, sizeof(g));
  g.size = ver * 4 + 17;
  drawFixed(g, ver);
  drawCodewords(g, all, raw);

  int best = forcedMask, lowest = 0x7fffffff;
  if (forcedMask < 0) {
    for (int m = 0; m < 8; m++) {
      applyMask(g, m);
      drawFormat(g, m);
      const int score = penalty(g);
      if (score < lowest) {
        lowest = score;
        best = m;
      }
      applyMask(g, m);  // undo: masking twice restores the modules
    }
  }
  applyMask(g, best);
  drawFormat(g, best);

  out.size_ = g.size;
  out.mask_ = best;
  const int bytes = (g.size * g.size + 7) / 8;
  memcpy(out.bits_, g.modules, bytes);
  return true;
}

}  // namespace qr
