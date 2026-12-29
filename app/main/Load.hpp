// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <atomic>
#include <cstdint>

// 本体がどのくらい忙しいかを測って、記録（uv run write.py log）に出す。

// 1つの仕事を何回して、どのくらい時間がかかったか。
struct Work {
  std::atomic<uint32_t> count{0}, total_us{0}, max_us{0};
  void add(int64_t started); // started から今までの時間を加える
};
extern Work load_echo; // AIの声の回り込みを取り除く
extern Work load_draw; // カメラの映像を、画面に1枚描く
extern Work load_video; // AIに送る映像を、1枚圧縮する
// 間に合わずに失われた、マイクの音の数（1つが20ミリ秒）。
extern std::atomic<uint32_t> load_lost;
// 音の大きさだけを記録する（声の中身は残らない）。約21ミリ秒ごとに呼ぶ。
// mic はマイク、heard はスピーカーで鳴った音、left は回り込みを取り除いた
// あとの大きさ。open は、マイクの音をAIに届けるとき true。
void load_sound(float mic, float heard, float left, bool open);

// 会話の間、5秒ごとに記録に出す。1秒に何回か呼ぶ。
void load_log();
