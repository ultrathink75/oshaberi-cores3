// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "live_esp32.h"
#include <string>

// 会話の時間と、料金の目安。OpenAIの料金表をもとに、本体で計算する。
// ここにある関数は、すべて同じタスクから呼ぶ。
struct Cost {
  double seconds = 0; // つながっていた時間。待機中も含む
  double dollars = 0;
};
// 新しい会話を始める。続きから話すときは呼ばない。
void cost_begin();
// 会話の接続がある間、1秒に20回ほど呼ぶ。
void cost_count(const live_esp32_status_t &state);
// 会話の接続が終わったら呼ぶ。今月の合計に加えて、電源を切っても残す。
void cost_finish(const live_esp32_status_t &state);
Cost cost_talk();  // この会話。止める前の分も含む
Cost cost_month(); // 今月の合計。今が何月か分からなければ0
// 「約0.88ドル」の形。
std::string cost_text(const Cost &cost);
