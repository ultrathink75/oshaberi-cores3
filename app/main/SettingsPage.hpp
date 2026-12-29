// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once

// 声の種類、音量、画面の明るさ、声での割り込みを変える画面。話している間も開ける。
void settings_page_open();
// 今の状態に合わせて描き直す。画面が開いていれば true を返す。
bool settings_page_update(bool talking);
