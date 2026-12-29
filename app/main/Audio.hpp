// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <cstddef>
#include <cstdint>

// マイクとスピーカー。音は1秒に24000個、16ビット、モノラル。
constexpr int AUDIO_RATE = 24000;
constexpr size_t AUDIO_CHUNK = 480; // 1回に扱える数（20ミリ秒）

void audio_init();
esp_err_t audio_open();
void audio_close();
// mic にマイクの音、heard にスピーカーで鳴った音を入れる。どちらも同じ瞬間の音。
esp_err_t audio_read(int16_t *mic, int16_t *heard, size_t samples);
esp_err_t audio_write(const int16_t *pcm, size_t samples);
// スピーカーへ送る音が足りなくなった回数。
uint32_t audio_starvations();
