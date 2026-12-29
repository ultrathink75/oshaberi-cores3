// SPDX-FileCopyrightText: 2026 OpenAI
// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// マイクとスピーカーを動かす。SDKの examples/m5stack/main/Audio.cpp をもとに、
// スピーカーで鳴った音も受け取れるようにしたもの。
#include "Audio.hpp"
#include "Load.hpp"
#include "bsp/m5stack_core_s3.h"
#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "esp_codec_dev_defaults.h"
#include "esp_timer.h"
#include <algorithm>

namespace {
i2s_chan_handle_t tx, rx;
const audio_codec_if_t *speaker, *microphone;
bool opened = false;
uint32_t starvations = 0;
portMUX_TYPE counter_lock = portMUX_INITIALIZER_UNLOCKED;

bool IRAM_ATTR tx_empty(i2s_chan_handle_t, i2s_event_data_t *, void *) {
  portENTER_CRITICAL_ISR(&counter_lock);
  ++starvations;
  portEXIT_CRITICAL_ISR(&counter_lock);
  return false;
}
// マイクの音を読むのが間に合わず、古い音から失われたとき。
bool IRAM_ATTR rx_lost(i2s_chan_handle_t, i2s_event_data_t *, void *) {
  ++load_lost;
  return false;
}
const audio_codec_ctrl_if_t *control(uint8_t address) {
  audio_codec_i2c_cfg_t config{};
  config.port = BSP_I2C_NUM;
  config.addr = address;
  config.bus_handle = bsp_i2c_get_handle();
  const auto *result = audio_codec_new_i2c_ctrl(&config);
  ESP_ERROR_CHECK(result ? ESP_OK : ESP_ERR_NO_MEM);
  return result;
}
bool start(const audio_codec_if_t *codec, int bits, int channels) {
  esp_codec_dev_sample_info_t format{};
  format.sample_rate = AUDIO_RATE;
  format.bits_per_sample = bits;
  format.channel = channels;
  return codec->set_fs(codec, &format) == ESP_CODEC_DEV_OK &&
         codec->enable(codec, true) == ESP_CODEC_DEV_OK;
}
} // namespace

void audio_init() {
  ESP_ERROR_CHECK(bsp_i2c_init());
  ESP_ERROR_CHECK(bsp_feature_enable(BSP_FEATURE_SPEAKER, true));
  ESP_ERROR_CHECK(bsp_feature_enable(BSP_FEATURE_MIC, true));

  // マイクとスピーカーは、同じ刻み（1回に64ビット）で動かす。
  // 送る側：左右に、同じ音を32ビットずつ。音は、はじめの16ビットに入れる。
  // 受ける側：16ビットずつ4つ。1つめがマイク、2つめがスピーカーで鳴った音。
  // この組み合わせは、M5Stack公式のStackChanのファームウェアと同じ。
  i2s_chan_config_t channels =
      I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  channels.dma_desc_num = 6; // 20ミリ秒ずつ、120ミリ秒ぶんをためておく
  channels.dma_frame_num = AUDIO_CHUNK;
  channels.auto_clear = true;
  ESP_ERROR_CHECK(i2s_new_channel(&channels, &tx, &rx));
  i2s_std_config_t out{};
  out.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE);
  out.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                     I2S_SLOT_MODE_MONO);
  out.gpio_cfg.mclk = GPIO_NUM_0;
  out.gpio_cfg.bclk = GPIO_NUM_34;
  out.gpio_cfg.ws = GPIO_NUM_33;
  out.gpio_cfg.dout = BSP_I2S_DOUT;
  out.gpio_cfg.din = GPIO_NUM_NC;
  ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &out));
  i2s_tdm_config_t in{};
  in.clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(AUDIO_RATE);
  in.slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(
      I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO,
      i2s_tdm_slot_mask_t(I2S_TDM_SLOT0 | I2S_TDM_SLOT1));
  in.slot_cfg.total_slot = 4;
  in.gpio_cfg.mclk = out.gpio_cfg.mclk;
  in.gpio_cfg.bclk = out.gpio_cfg.bclk;
  in.gpio_cfg.ws = out.gpio_cfg.ws;
  in.gpio_cfg.dout = GPIO_NUM_NC;
  in.gpio_cfg.din = BSP_I2S_DSIN;
  ESP_ERROR_CHECK(i2s_channel_init_tdm_mode(rx, &in));
  i2s_event_callbacks_t callbacks{};
  callbacks.on_send_q_ovf = tx_empty;
  ESP_ERROR_CHECK(i2s_channel_register_event_callback(tx, &callbacks, nullptr));
  callbacks = {};
  callbacks.on_recv_q_ovf = rx_lost;
  ESP_ERROR_CHECK(i2s_channel_register_event_callback(rx, &callbacks, nullptr));

  aw88298_codec_cfg_t aw{};
  aw.ctrl_if = control(AW88298_CODEC_DEFAULT_ADDR);
  aw.gpio_if = audio_codec_new_gpio();
  aw.hw_gain.pa_gain = 15;
  speaker = aw88298_codec_new(&aw);
  // 3つ選ぶと、4つの枠に分けて送ってくるようになる。
  // 3番は、スピーカーにつながる線から取った音。
  es7210_codec_cfg_t es{};
  es.ctrl_if = control(ES7210_CODEC_DEFAULT_ADDR);
  es.mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3;
  microphone = es7210_codec_new(&es);
  ESP_ERROR_CHECK(speaker && microphone ? ESP_OK : ESP_ERR_NO_MEM);
}

esp_err_t audio_open() {
  opened = i2s_channel_enable(tx) == ESP_OK;
  if (!opened)
    return ESP_FAIL;
  if (i2s_channel_enable(rx) != ESP_OK || !start(speaker, 32, 2) ||
      speaker->set_vol(speaker, 0) != ESP_CODEC_DEV_OK ||
      !start(microphone, 16, 4) ||
      microphone->set_mic_channel_gain(microphone, 1 << 0, 24) !=
          ESP_CODEC_DEV_OK ||
      microphone->set_mic_channel_gain(microphone, 1 << 2, 12) !=
          ESP_CODEC_DEV_OK) {
    audio_close();
    return ESP_FAIL;
  }
  return ESP_OK;
}
void audio_close() {
  if (!opened)
    return;
  microphone->enable(microphone, false);
  speaker->enable(speaker, false);
  i2s_channel_disable(rx);
  i2s_channel_disable(tx);
  opened = false;
}

esp_err_t audio_read(int16_t *mic, int16_t *heard, size_t samples) {
  if (!opened || samples > AUDIO_CHUNK)
    return ESP_ERR_INVALID_STATE;
  int16_t both[AUDIO_CHUNK][2];
  size_t read = 0;
  const size_t bytes = samples * sizeof(both[0]);
  const auto result = i2s_channel_read(rx, both, bytes, &read, 250);
  if (result != ESP_OK || read != bytes)
    return result == ESP_OK ? ESP_FAIL : result;
  for (size_t i = 0; i < samples; ++i) {
    mic[i] = both[i][0];
    heard[i] = both[i][1];
  }
  return ESP_OK;
}
esp_err_t audio_write(const int16_t *pcm, size_t samples) {
  if (!opened)
    return ESP_ERR_INVALID_STATE;
  int32_t wide[AUDIO_CHUNK];
  const int64_t deadline = esp_timer_get_time() + 500000;
  while (samples) {
    const auto count = std::min(samples, AUDIO_CHUNK);
    for (size_t i = 0; i < count; ++i)
      wide[i] = pcm[i] * 65536;
    const int64_t left_ms = (deadline - esp_timer_get_time()) / 1000;
    if (left_ms <= 0)
      return ESP_ERR_TIMEOUT;
    size_t written = 0;
    const size_t bytes = count * sizeof(wide[0]);
    const auto result = i2s_channel_write(tx, wide, bytes, &written, left_ms);
    if (result != ESP_OK || written != bytes)
      return result == ESP_OK ? ESP_FAIL : result;
    pcm += count;
    samples -= count;
  }
  return ESP_OK;
}
uint32_t audio_starvations() {
  portENTER_CRITICAL(&counter_lock);
  const uint32_t value = starvations;
  portEXIT_CRITICAL(&counter_lock);
  return value;
}
