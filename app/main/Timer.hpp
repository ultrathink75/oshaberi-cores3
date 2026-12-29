// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string>

// タイマー。1つだけかけられる。会話を止めている間も、画面が消えている間も動く。
// 本体の電源が切れると、なくなる。
struct Timer {
  bool on = false;    // かかっているか、時間になって知らせているところ
  int left = 0;       // 残りの秒数。0なら、時間になった
  std::string title;  // 時間になったときに出す文。「3分たちました」など
  std::string label;  // 何の時間か。なければ空
};
// seconds 秒後に知らせる。前のタイマーがあれば、置きかわる。
void timer_set(int seconds, const std::string &title, const std::string &label);
// 取り消す。時間になって知らせていれば、やめる。
void timer_cancel();
// 今の様子を返す。時間になったら、音を鳴らし始める。1秒に20回ほど呼ぶ。
Timer timer_update();
// AIに伝える、タイマーの様子。どのタスクから呼んでもよい。
std::string timer_facts();
