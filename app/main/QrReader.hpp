// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <string>

// 白黒の画像から、QRコードを探す。
// 1枚に0.2秒ほどかかるので、カメラとは別のコアで動かす。
namespace qr {
// 640×480の画像を渡して、探し始める。前の1枚がまだなら、何もしない。
void look(const uint8_t *pixels);
// 読めた文字を返して、忘れる。まだなければ空を返す。
std::string take_text();
} // namespace qr
