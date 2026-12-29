// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstddef>
#include <cstdint>

// スピーカーから回り込んだAIの声を、マイクの音から取り除く。
// これで、AIが話している間もマイクを止めずに、割り込む声を届けられる。

// 起動したときに1回だけ呼ぶ。
void echo_init();
// mic の中身を、回り込みを取り除いた音に置きかえる（20ミリ秒ほど遅れて出てくる）。
// heard は、同じ瞬間にスピーカーで鳴った音。volume は、AIの声にかけている音量（0〜1）。
// 重い処理なので、スピーカーが鳴っていて playing が true の間だけ取り除く。
void echo_remove(int16_t *mic, const int16_t *heard, size_t samples,
                 float volume, bool playing);
// 取り除けるか。スピーカーで鳴った音の大きさに、まだ合わせ終わっていなければ false。
bool echo_ready();
