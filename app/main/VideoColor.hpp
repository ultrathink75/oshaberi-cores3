// SPDX-FileCopyrightText: 2026 OpenAI
// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// カメラの映像の色を、速く変換する処理。SDKの examples/stackchan/main/VideoPixels.hpp を
// もとにしたもの。
#pragma once
#include "CameraEncoding.hpp"
#include "VideoPixels.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace stackchan {
using m5_camera::HEIGHT, m5_camera::WIDTH;

template <size_t N>
constexpr auto weigh(const std::array<uint8_t, N> &scale, int by, int add) {
  std::array<uint16_t, N> table{};
  for (size_t i = 0; i < N; ++i)
    table[i] = scale[i] * by + add;
  return table;
}
// カメラの映像（RGB565、上位のバイトが先）を、明るさと色に分ける（I420）。
// SDKの to_i420() を速くしたもの。明るさは同じで、色のちがいは1以下。
// 画素ごとのかけ算は、先に作った表で済ませる。
// 色は、2×2の4画素をならしてから求める。
inline void to_i420_fast(const uint8_t *from, uint8_t *to) {
  static constexpr auto RED = weigh(scale5, 66, 128 + 16 * 256);
  static constexpr auto GREEN = weigh(scale6, 129, 0);
  static constexpr auto BLUE = weigh(scale5, 25, 0);

  uint8_t *u = to + WIDTH * HEIGHT, *v = u + WIDTH * HEIGHT / 4;
  for (unsigned y = 0; y < HEIGHT; y += 2) {
    const auto *above = reinterpret_cast<const uint32_t *>(from);
    const auto *below = above + WIDTH / 2;
    auto *light = to, *light_below = to + WIDTH;
    for (unsigned x = 0; x < WIDTH; x += 2) {
      // 2画素を1度に読む。逆に並べると、右の画素が下の16ビットに来る。
      const uint32_t a = __builtin_bswap32(*above++);
      const uint32_t b = __builtin_bswap32(*below++);
      const auto dot = [](uint32_t p) {
        return RED[p >> 11 & 31] + GREEN[p >> 5 & 63] + BLUE[p & 31];
      };
      *light++ = dot(a >> 16) >> 8;
      *light++ = dot(a) >> 8;
      *light_below++ = dot(b >> 16) >> 8;
      *light_below++ = dot(b) >> 8;
      // 4画素の赤、緑、青の合計。赤と青は31、緑は63が、いちばん明るい。
      const int red = (a >> 27) + (a >> 11 & 31) + (b >> 27) + (b >> 11 & 31);
      const int green =
          (a >> 21 & 63) + (a >> 5 & 63) + (b >> 21 & 63) + (b >> 5 & 63);
      const int blue = (a >> 16 & 31) + (a & 31) + (b >> 16 & 31) + (b & 31);
      // 38×255÷31 などを、64倍した数。
      *u++ = (128 * 65536 + 32768 - 20005 * red - 19170 * green + 58962 * blue) >>
             16;
      *v++ = (128 * 65536 + 32768 + 58962 * red - 24351 * green - 9476 * blue) >>
             16;
    }
    from += WIDTH * 4;
    to += WIDTH * 2;
  }
}
} // namespace stackchan
