// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "live_esp32.h"

// 音の出し入れのしかたを、会話の設定に書く。audio_init() のあとに呼ぶ。
void sound_setup(live_esp32_config_t &config);
// 音量を確かめるための短い音を鳴らす。話している間は鳴らさない。
void sound_check();
// タイマーの音を鳴らし続ける、または止める。話している間は、AIの声に重ねる。
void sound_bell(bool on);
