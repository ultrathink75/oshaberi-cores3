// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Settings.hpp"
#include "cJSON.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "nvs.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

Settings settings{};

namespace {
// write.py が書き込んだ声の名前。本体で選んだ声と、どちらが新しいかを見分ける。
char written_voice[sizeof(Settings::voice)];

// 先頭12バイト：目印、JSONの長さ、JSONのCRC32。その後ろにJSONが続く。
struct Header {
  char magic[4];
  uint32_t length, crc;
};
constexpr size_t PARTITION_BYTES = 4096;

template <size_t N>
bool copy(const cJSON *root, const char *name, char (&out)[N]) {
  const char *value =
      cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, name));
  if (!value || strlen(value) >= N)
    return false;
  strcpy(out, value);
  return true;
}
// write.py が書き込んだ設定を読む。
bool load_written() {
  const auto *partition = esp_partition_find_first(
      esp_partition_type_t(0x40), esp_partition_subtype_t(0x01), "settings");
  std::string data(PARTITION_BYTES, '\0');
  if (!partition ||
      esp_partition_read(partition, 0, data.data(), data.size()) != ESP_OK)
    return false;
  Header header;
  memcpy(&header, data.data(), sizeof(header));
  const char *json = data.data() + sizeof(header);
  if (memcmp(header.magic, "LVJA", 4) ||
      header.length > data.size() - sizeof(header) ||
      esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(json),
                       header.length) != header.crc)
    return false;
  cJSON *root = cJSON_ParseWithLength(json, header.length);
  const bool ok = copy(root, "wifi_name", settings.wifi_name) &&
                  copy(root, "wifi_password", settings.wifi_password) &&
                  copy(root, "openai_api_key", settings.api_key) &&
                  copy(root, "voice", settings.voice) &&
                  copy(root, "style", settings.style) && *settings.api_key &&
                  *settings.voice;
  if (ok) {
    // mirror が書かれていなければ、true にする。
    settings.mirror =
        !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root, "mirror"));
    copy(root, "trial_dns", settings.trial_dns); // なければ、空のまま
    // 音量が書かれていれば、はじめの値として使う。
    const auto *volume = cJSON_GetObjectItemCaseSensitive(root, "volume");
    if (cJSON_IsNumber(volume))
      settings.volume = volume->valueint;
  } else {
    settings = {};
  }
  cJSON_Delete(root);
  return ok;
}
// 本体の画面で変えた設定を読む。まだなければ、今の値のままにする。
void load_changed() {
  nvs_handle_t nvs;
  if (nvs_open("screen", NVS_READONLY, &nvs) != ESP_OK)
    return;
  int32_t value;
  if (nvs_get_i32(nvs, "volume", &value) == ESP_OK)
    settings.volume = value;
  if (nvs_get_i32(nvs, "brightness", &value) == ESP_OK)
    settings.brightness = value;
  if (nvs_get_i32(nvs, "interrupt", &value) == ESP_OK)
    settings.interrupt = value;
  if (nvs_get_i32(nvs, "avoid_error", &value) == ESP_OK)
    settings.avoid_error = value;
  if (nvs_get_i32(nvs, "camera", &value) == ESP_OK)
    settings.camera = value;
  if (nvs_get_i32(nvs, "mode", &value) == ESP_OK && value >= 0 &&
      value <= int32_t(Mode::ENGLISH))
    settings.mode = Mode(value);

  // 本体で選んだ声は、そのあと write.py で別の声が書き込まれるまで使う。
  char base[sizeof(settings.voice)]{}, chosen[sizeof(settings.voice)]{};
  size_t size = sizeof(base);
  if (nvs_get_str(nvs, "voice_base", base, &size) == ESP_OK &&
      !strcmp(base, written_voice)) {
    size = sizeof(chosen);
    if (nvs_get_str(nvs, "voice", chosen, &size) == ESP_OK && *chosen)
      strcpy(settings.voice, chosen);
  }
  nvs_close(nvs);
}
} // namespace

bool settings_load() {
  const bool ok = load_written();
  strcpy(written_voice, settings.voice);
  load_changed();
  settings.volume = std::clamp(settings.volume, 0, 100);
  settings.brightness = std::clamp(settings.brightness, 1, 8);
  return ok;
}
void settings_save() {
  nvs_handle_t nvs;
  if (nvs_open("screen", NVS_READWRITE, &nvs) != ESP_OK)
    return;
  nvs_set_i32(nvs, "volume", settings.volume);
  nvs_set_i32(nvs, "brightness", settings.brightness);
  nvs_set_i32(nvs, "interrupt", settings.interrupt);
  nvs_set_i32(nvs, "avoid_error", settings.avoid_error);
  nvs_set_i32(nvs, "camera", settings.camera);
  nvs_set_i32(nvs, "mode", int32_t(settings.mode));
  nvs_set_str(nvs, "voice", settings.voice);
  nvs_set_str(nvs, "voice_base", written_voice);
  nvs_commit(nvs);
  nvs_close(nvs);
}
