// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "Talk.hpp"

// 画面を準備する。audio_init() のあとに呼ぶ。
void screen_init();

// 今の状態に合わせて画面を描き直す。
void screen_update(const Talk &talk);
// 前に呼んでから、画面を描く処理が進んだか。1秒に2回ほど true になる。
bool screen_alive();
// 最後に画面にさわってからの時間（ミリ秒）。
uint32_t screen_untouched_ms();
