// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once

// 電池のようす。
struct Battery {
  int percent;   // 残量（%）。電池がないときは -1
  bool charging; // 充電している
  bool usb;      // USBから電気が来ている
};

// 充電のしかたを決める。audio_init() のあとに呼ぶ。
void power_init();
// 電池のようすを返す。読み直すのは5秒に1回だけ。
Battery power_battery();
// 画面の明かりを、level（1〜8）の明るさで点ける。0なら消す。
void power_light(int level);
// 本体の電源を切る。左側の電源ボタンを押すと、また入る。
void power_off();
