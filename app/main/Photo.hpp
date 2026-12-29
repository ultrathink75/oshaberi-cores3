// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstddef>
#include <cstdint>

// 細かい文字を読むための写真。画面の映像より、縦も横も2倍細かい。
// 白黒なので、1つの点が1バイトになる。
namespace photo {
constexpr unsigned WIDTH = 640, HEIGHT = 480, BYTES = WIDTH * HEIGHT;

// どれだけはっきり写っているか。ぶれや、ぼけが大きいほど小さくなる。
uint64_t sharpness(const uint8_t *pixels);
// JPEGにして、できた大きさを返す。capacity に収まる中で、いちばんよい画質にする。
// うまくいかなければ 0 を返す。
size_t compress(const uint8_t *pixels, uint8_t *jpeg, size_t capacity);
} // namespace photo
