// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string>

// 起動したときに1回だけ呼ぶ。時計を、まずビルドした日時に合わせる。
void clock_init();
// インターネットで時計を合わせる。Wi-Fiにつながるたびに呼ぶ。
void clock_sync();
// 時計がまだ1度も合っていなければ、つながってから2秒後まで待つ。
void clock_wait();
// 日本の、今から ahead 秒後の日時。「2026年12月28日（月）18時5分」の形。
// 電源を入れてから、まだ合っていなければ、空の文字列。
std::string clock_text(int ahead = 0);
// 次に hour 時 minute 分になるまでの秒数。まだ合っていなければ -1。
int clock_until(int hour, int minute);
// 今月を表す数。2026年12月なら 202612。まだ合っていなければ 0。
int clock_month();
// 時間の長さ。「1時間2分3秒」の形で、0のところは省く。
std::string duration_text(int seconds);
