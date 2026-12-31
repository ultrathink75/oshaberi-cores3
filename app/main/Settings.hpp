// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once

// 話し方のモード。はじめの画面で選ぶ。番号で保存するので、順番は変えない。
enum class Mode { TALK, INTERPRET, ENGLISH }; // 会話、通訳、英会話の練習

struct Settings {
  // write.py が本体に書き込んだ設定。
  char wifi_name[33]; // 空でもよい。本体の画面でもWi-Fiを選べる
  char wifi_password[65];
  char api_key[257];
  char style[1025];  // 話し方の追加の指示。空でもよい
  char trial_dns[16]; // お店のWi-Fiのまねを試すときの、相手の番地。ふだんは空
  bool mirror;      // 画面の映像を、鏡のように左右逆に映すか

  // 本体の画面で変える設定。
  char voice[64]; // 声の名前（harema、shida など）。はじめは write.py の値
  int volume = 80;       // 音量（0〜100）
  int brightness = 5;    // 画面の明るさ（1〜8）
  bool interrupt = true; // AIが話している途中に、声で割り込めるようにするか
  bool avoid_error = true; // 検索が失敗し続けるエラーを避けるか（docs/usage.md）
  bool camera = true;      // カメラの映像をAIに送るか
  Mode mode = Mode::TALK;

  // 通訳では、カメラを使わない。
  bool uses_camera() const { return camera && mode != Mode::INTERPRET; }
};
extern Settings settings;

// 設定を読む。書き込まれていないか、壊れていたら false を返す。
bool settings_load();
// 本体の画面で変えた設定を、電源を切っても残るように保存する。
void settings_save();
