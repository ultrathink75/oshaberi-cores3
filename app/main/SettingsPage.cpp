// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "SettingsPage.hpp"
#include "Power.hpp"
#include "Settings.hpp"
#include "Sound.hpp"
#include "Talk.hpp"
#include "Ui.hpp"
#include <cstring>
#include <iterator>
#include <string>

using namespace ui;

namespace {
constexpr int VOLUME_STEP = 5;
// 設定を1行に1つずつ並べる。行の上の位置、ボタンの高さ、名前の位置。
constexpr int row(int n) { return 3 + 39 * n; }
constexpr int HEIGHT = 36, NAME_X = 16, NAME_Y = 5;
lv_obj_t *panel;     // 画面全体をおおう土台。閉じている間は nullptr
bool wanted = false; // 開いておくか。ボタンの処理の中では、これだけを変える
bool changed = false; // 変えた値を、まだ保存していない
bool renew = false;   // つなぐときにAIに渡す設定を変えた
bool turn_voice = false; // 声のボタンが押された
bool turn_off = false;   // 「電源を切る」が押された
lv_obj_t *voice_label, *voice_button, *off_button;
struct Slider {
  lv_obj_t *knob, *number;
} volume, brightness;

// 選べる声。ボタンを押すたびに、次のものへ移る。
// harema と shida は日本語用の声、marin はOpenAIの標準の声。
struct Voice {
  const char *name, *label;
};
constexpr Voice VOICES[] = {
    {"harema", "女性"}, {"shida", "男性"}, {"marin", "marin"}};
// 今の声の番号。write.py では、ほかの声も書き込める。そのときは -1。
int current_voice() {
  for (size_t i = 0; i < std::size(VOICES); ++i)
    if (!strcmp(settings.voice, VOICES[i].name))
      return int(i);
  return -1;
}

// 「入」と「切」を切り替える設定。
struct Switch {
  const char *name;
  bool *value;
  bool renews; // つなぐときにAIに渡す設定か
};
Switch SWITCHES[] = {
    {"声で割り込む", &settings.interrupt, false},
    {"検索エラーを避ける", &settings.avoid_error, true}};

lv_obj_t *new_name(int n, const char *name) {
  auto *label = new_label(panel, WHITE, name);
  lv_obj_set_pos(label, NAME_X, row(n) + NAME_Y);
  return label;
}
// 名前、つまみ、値の行を作る。
// moved はつまみを動かすたびに、left は指を離したときに呼ばれる。
Slider new_slider(int n, const char *name, int min, int max,
                  lv_event_cb_t moved, lv_event_cb_t left) {
  new_name(n, name);
  auto *number = new_label(panel, WHITE);
  lv_obj_align(number, LV_ALIGN_TOP_RIGHT, -12, row(n) + NAME_Y);

  auto *slider = lv_slider_create(panel);
  lv_obj_remove_style_all(slider);
  lv_obj_set_pos(slider, 108, row(n) + 13);
  lv_obj_set_size(slider, 140, 10);
  lv_obj_set_ext_click_area(slider, 14);
  lv_obj_set_style_pad_all(slider, 12, LV_PART_KNOB); // つまみを大きくする
  const auto paint = [&](uint32_t color, lv_part_t part) {
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, part);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, part);
    lv_obj_set_style_bg_color(slider, lv_color_hex(color), part);
  };
  paint(0x39434B, LV_PART_MAIN);
  paint(GREEN, LV_PART_INDICATOR);
  paint(WHITE, LV_PART_KNOB);
  lv_slider_set_range(slider, min, max);
  lv_obj_add_event_cb(slider, moved, LV_EVENT_VALUE_CHANGED, number);
  lv_obj_add_event_cb(slider, left, LV_EVENT_RELEASED, nullptr);
  return {slider, number};
}
// つまみと数字を、今の設定に合わせる。AIが声で頼まれて変えることもある。
void paint_slider(const Slider &slider, int value, int step) {
  if (lv_slider_is_dragged(slider.knob))
    return;
  lv_slider_set_value(slider.knob, value / step, LV_ANIM_OFF);
  set_text(slider.number, std::to_string(value).c_str());
}
// つまみの今の値を返し、数字も書き換える。
int read_slider(lv_event_t *event, int step) {
  const int value =
      lv_slider_get_value(lv_event_get_target_obj(event)) * step;
  set_text(static_cast<lv_obj_t *>(lv_event_get_user_data(event)),
           std::to_string(value).c_str());
  return value;
}

// 「入」「切」のボタンを、今の設定に合わせる。
void paint_switch(lv_obj_t *button, bool on) {
  set_button_color(button, on ? GREEN : GRAY);
  set_text(lv_obj_get_child(button, 0), on ? "入" : "切");
}
void flip_switch(lv_event_t *event) {
  const auto &item = *static_cast<Switch *>(lv_event_get_user_data(event));
  *item.value = !*item.value;
  changed = true;
  renew |= item.renews;
  paint_switch(lv_event_get_target_obj(event), *item.value);
}

// 声のボタンを、今の設定に合わせる。
void paint_voice(bool talking) {
  // 話している間に変えた声は、次の会話から使われる。
  set_text(voice_label, talking ? "次回の声" : "声の種類");
  const int now = current_voice();
  set_text(lv_obj_get_child(voice_button, 0),
           now < 0 ? "ほか" : VOICES[now].label);
}

void build() {
  panel = new_area(lv_screen_active(), 0, 0, 320, 240);
  lv_obj_set_clickable(panel, true); // 下の画面のボタンが押されないようにする
  lv_obj_set_style_bg_color(panel, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
  new_button(panel, 8, row(0), 80, HEIGHT, GRAY,
             [](lv_event_t *) { wanted = false; }, "戻る");
  off_button = new_button(panel, 172, row(0), 140, HEIGHT, RED,
                          [](lv_event_t *) { turn_off = true; }, "電源を切る");
  voice_label = new_name(1, "");
  voice_button = new_button(panel, 232, row(1), 80, HEIGHT, WHITE,
                            [](lv_event_t *) { turn_voice = true; }, "");
  int n = 2;
  for (auto &item : SWITCHES) {
    new_name(n, item.name);
    paint_switch(new_button(panel, 232, row(n), 80, HEIGHT, GRAY, flip_switch,
                            "", &item),
                 *item.value);
    ++n;
  }
  volume = new_slider(
      n, "音量", 0, 100 / VOLUME_STEP,
      [](lv_event_t *event) {
        settings.volume = read_slider(event, VOLUME_STEP);
      },
      [](lv_event_t *) {
        changed = true;
        sound_check();
      });
  brightness = new_slider(
      n + 1, "明るさ", 1, 8,
      [](lv_event_t *event) { settings.brightness = read_slider(event, 1); },
      [](lv_event_t *) { changed = true; });
}
} // namespace

void settings_page_open() { wanted = true; }
bool settings_page_update(bool talking) {
  if (turn_voice) {
    turn_voice = false;
    strcpy(settings.voice,
           VOICES[(current_voice() + 1) % std::size(VOICES)].name);
    changed = renew = true;
  }
  if (changed) {
    changed = false;
    settings_save();
  }
  if (renew) {
    renew = false;
    talk_settings_changed();
  }
  if (turn_off) {
    turn_off = false;
    power_off();
  }
  if (wanted && !panel) {
    build();
  } else if (!wanted && panel) {
    lv_obj_delete(panel);
    panel = nullptr;
  }
  if (panel) {
    paint_voice(talking);
    paint_slider(volume, settings.volume, VOLUME_STEP);
    paint_slider(brightness, settings.brightness, 1);
    show(off_button, !talking); // 話している間は、先に会話を止めてもらう
  }
  return wanted;
}
