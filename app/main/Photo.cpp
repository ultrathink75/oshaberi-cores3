// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// 写真のはっきりしている度合いを測り、JPEGにする。
// 部品の esp_new_jpeg は、声の通信にも要る内蔵メモリーを約40KB使う。
// 写真は白黒だけなので、内蔵メモリーをほとんど使わない、短い処理をここに書いた。
#include "Photo.hpp"
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iterator>

namespace photo {
uint64_t sharpness(const uint8_t *pixels) {
  // 2つとなりの点との明るさの差を、4行おきに足す。文字のふちが鋭いほど大きい。
  uint64_t sum = 0;
  for (unsigned y = 0; y < HEIGHT; y += 4) {
    const auto *row = pixels + y * WIDTH, *below = row + 2 * WIDTH;
    for (unsigned x = 0; x + 2 < WIDTH; ++x) {
      const int across = row[x] - row[x + 2], down = row[x] - below[x];
      sum += across * across + down * down;
    }
  }
  return sum;
}

namespace {
// JPEGの規格（ITU-T T.81）の、付録Kにある表。
// 粗さの表：波の細かさごとに、どれだけ大まかに記録するか。
constexpr uint8_t ROUGHNESS[] = {
    16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
    14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
    18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
// 8×8の値を並べる順番。粗い波から細かい波へ、ななめに進む。
constexpr uint8_t ORDER[] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
// 符号の表：長さごとの個数と、短い順に並べた値。よく出る値ほど短い符号になる。
constexpr uint8_t DC_COUNTS[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1};
constexpr uint8_t DC_VALUES[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr uint8_t AC_COUNTS[16] = {0, 2, 1, 3, 3, 2, 4, 3,
                                   5, 5, 4, 4, 0, 0, 1, 0x7D};
constexpr uint8_t AC_VALUES[] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
    0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08,
    0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3,
    0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6,
    0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9,
    0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4,
    0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA};

struct Code {
  uint16_t bits;
  uint8_t size;
};
// 符号の表から、値ごとの符号を作る。
void make_codes(const uint8_t *counts, const uint8_t *values, Code *codes) {
  unsigned bits = 0;
  for (unsigned size = 1; size <= 16; ++size, bits <<= 1)
    for (unsigned i = 0; i < counts[size - 1]; ++i)
      codes[*values++] = {uint16_t(bits++), uint8_t(size)};
}

// JPEGを書く場所。いっぱいになったら、書かずに長さだけを数える。
struct Writer {
  uint8_t *out;
  size_t capacity, length = 0;
  uint32_t waiting = 0; // まだ1バイトに満たないビット
  unsigned count = 0;

  void byte(uint8_t value) {
    if (length < capacity)
      out[length] = value;
    ++length;
  }
  template <size_t N> void bytes(const uint8_t (&values)[N]) {
    for (const auto value : values)
      byte(value);
  }
  void bits(unsigned value, unsigned size) {
    waiting = waiting << size | value;
    for (count += size; count >= 8; count -= 8) {
      const uint8_t next = waiting >> (count - 8);
      byte(next);
      if (next == 0xFF) // 目印とまちがえないように、0をはさむ
        byte(0);
    }
  }
  // 大きさ（ビット数）の符号と、値そのものを続けて書く。
  void number(const Code *codes, unsigned run, int value) {
    unsigned size = 0;
    for (unsigned rest = std::abs(value); rest; rest >>= 1)
      ++size;
    const auto &code = codes[run << 4 | size];
    bits(code.bits, code.size);
    bits((value < 0 ? value - 1 : value) & ((1u << size) - 1), size);
  }
};

// 並んだ8つの明るさを、細かさごとの波の強さに分ける（離散コサイン変換）。
float wave[8][4];
void make_wave() {
  for (int k = 0; k < 8; ++k)
    for (int i = 0; i < 4; ++i)
      wave[k][i] = cosf((2 * i + 1) * k * float(M_PI) / 16) *
                   (k ? 0.5f : sqrtf(0.125f));
}
void transform(float *v, int step) {
  float same[4], opposite[4];
  for (int i = 0; i < 4; ++i) {
    const float a = v[i * step], b = v[(7 - i) * step];
    same[i] = a + b;
    opposite[i] = a - b;
  }
  for (int k = 0; k < 8; ++k) {
    const float *from = k % 2 ? opposite : same;
    v[k * step] = from[0] * wave[k][0] + from[1] * wave[k][1] +
                  from[2] * wave[k][2] + from[3] * wave[k][3];
  }
}

// 決めた画質でJPEGにする。capacity に収まらなければ 0 を返す。
size_t encode(const uint8_t *pixels, int quality, uint8_t *jpeg,
              size_t capacity) {
  Writer to{jpeg, capacity};
  // はじめに、表と大きさを書く。
  to.bytes({0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0,
            1, 0, 1, 0, 0, 0xFF, 0xDB, 0, 67, 0});
  const int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
  float divide[64];
  for (const auto at : ORDER) {
    int step = (ROUGHNESS[at] * scale + 50) / 100;
    step = step < 1 ? 1 : step > 255 ? 255 : step;
    to.byte(step);
    divide[at] = 1.0f / step;
  }
  to.bytes({0xFF, 0xC0, 0, 11, 8, HEIGHT >> 8, HEIGHT & 255, WIDTH >> 8,
            WIDTH & 255, 1, 1, 0x11, 0, 0xFF, 0xC4, 0,
            19 + std::size(DC_VALUES), 0x00});
  to.bytes(DC_COUNTS);
  to.bytes(DC_VALUES);
  to.bytes({0xFF, 0xC4, 0, 19 + std::size(AC_VALUES), 0x10});
  to.bytes(AC_COUNTS);
  to.bytes(AC_VALUES);
  to.bytes({0xFF, 0xDA, 0, 8, 1, 1, 0x00, 0, 63, 0});

  Code dc[16]{}, ac[256]{};
  make_codes(DC_COUNTS, DC_VALUES, dc);
  make_codes(AC_COUNTS, AC_VALUES, ac);
  int before = 0; // 1つ前の、8×8の平均の明るさ
  for (unsigned top = 0; top < HEIGHT && to.length <= capacity; top += 8)
    for (unsigned left = 0; left < WIDTH; left += 8) {
      float block[64];
      for (int y = 0; y < 8; ++y) {
        const auto *row = pixels + (top + y) * WIDTH + left;
        for (int x = 0; x < 8; ++x)
          block[y * 8 + x] = float(row[x]) - 128;
        transform(block + y * 8, 1);
      }
      for (int x = 0; x < 8; ++x)
        transform(block + x, 8);
      const auto rounded = [&](int at) {
        const float value = block[at] * divide[at];
        return int(value < 0 ? value - 0.5f : value + 0.5f);
      };
      const int average = rounded(0);
      to.number(dc, 0, average - before);
      before = average;
      unsigned zeros = 0;
      for (int i = 1; i < 64; ++i) {
        const int value = rounded(ORDER[i]);
        if (!value) {
          ++zeros;
          continue;
        }
        for (; zeros > 15; zeros -= 16)
          to.bits(ac[0xF0].bits, ac[0xF0].size); // 0が16個続く、という符号
        to.number(ac, zeros, value);
        zeros = 0;
      }
      if (zeros)
        to.bits(ac[0].bits, ac[0].size); // 残りはすべて0、という符号
    }
  to.bits(0x7F, 7); // 半端なビットを埋める
  to.bytes({0xFF, 0xD9});
  return to.length <= capacity ? to.length : 0;
}
} // namespace

size_t compress(const uint8_t *pixels, uint8_t *jpeg, size_t capacity) {
  make_wave();
  for (const int quality : {85, 75, 60, 45, 25})
    if (const size_t length = encode(pixels, quality, jpeg, capacity))
      return length;
  return 0;
}
} // namespace photo
