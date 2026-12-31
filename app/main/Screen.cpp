// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// 話すときの画面。カメラの映像を画面いっぱいに映し、下に透ける字幕を重ねる。
// 画面を触ると、映像を消して、字幕だけをたくさん出す。もう一度触ると戻る。
// 右上のボタンで、映像を送るのをやめたり、音も映像も止めたりできる。
// 話していないときは、会話、通訳、英会話の練習のどれにするかを選べる。
#include "Screen.hpp"
#include "Camera.hpp"
#include "CaptionText.hpp"
#include "Clock.hpp"
#include "Cost.hpp"
#include "Power.hpp"
#include "Settings.hpp"
#include "SettingsPage.hpp"
#include "Timer.hpp"
#include "Ui.hpp"
#include "Wifi.hpp"
#include "WifiPages.hpp"
#include "bsp/m5stack_core_s3.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live_esp32.h"
#include "src/display/lv_display_private.h"
#include "src/draw/lv_draw_private.h"
#include "src/misc/lv_text_private.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

LV_FONT_DECLARE(noto_sans_jp);
LV_FONT_DECLARE(camera_icons);

using namespace ui;

namespace {
// 字幕の行数。映像に重ねるときは、映像が隠れすぎないように減らす。
constexpr unsigned LINE_COUNT = 7, LINES_ON_VIDEO = 3;
constexpr int LINE_WIDTH = 312;
constexpr uint32_t USER = BLUE, ASSISTANT = YELLOW;
constexpr int BIG = 70, SMALL = 46; // 大きいボタンの高さと、右上のボタンの幅
constexpr lv_opa_t INK = 217; // 映像に重ねる字幕の濃さ（85%）。後ろが少し透ける
constexpr int EDGE = 2;       // その字幕に付ける、黒いふちの太さ
constexpr lv_opa_t SHADE = LV_OPA_70; // 映像に重ねる印の、後ろの黒の濃さ
constexpr uint32_t REST_MS = 60000;   // さわらないと、この時間で画面を消す
// 電池だけで動いているとき、画面を消してからこの時間で、電源も切る。
constexpr int64_t POWER_OFF_US = 10 * 60 * 1000000LL;
constexpr int LOW_BATTERY = 15; // 電池の残りがこれ以下（%）なら、話している間も出す
// 画面が替わった直後の、この時間は、さわっても何も起きないようにする。
// 続けて2度押したとき、替わった先のボタンまで押されてしまうため。
constexpr int64_t SETTLE_US = 300000;
// モードごとの、ボタンの名前と、画面に出す文。順番は Mode と同じ。
struct ModeText {
  const char *name;
  const char *about;  // はじめの画面に出す説明
  const char *first;  // つながってから、だれかが話すまで出す文
  const char *now;    // 話している間、左上に出す文
  const char *paused; // 止めている間に出す文
};
constexpr ModeText MODES[] = {
    {"会話", "何でも話しかけてください", "話しかけてください", "会話中",
     "会話を止めています。\n音も映像も送っていません。"},
    {"通訳", "日本語と英語を、声で訳します", "日本語か英語で話してください",
     "通訳中", "通訳を止めています。\n音は送っていません。"},
    {"英会話", "英語で話す練習をします", "どんな場面を練習しますか？", "練習中",
     "練習を止めています。\n音も映像も送っていません。"},
};
const ModeText &mode_text() { return MODES[int(settings.mode)]; }

lv_obj_t *video, *wifi_button, *wifi_text;
lv_obj_t *modes, *mode_buttons[std::size(MODES)]; // モードを選ぶボタン
lv_obj_t *middle, *notice, *detail; // 画面の中ほどに出す知らせと、料金の目安
lv_obj_t *captions, *lines[LINE_COUNT], *overlays;
// 映像に重ねる字幕。1行ずつ、ふちを付けた絵にしておく。
constexpr int INK_HEIGHT = LINE_HEIGHT + 2 * EDGE;
struct Overlay {
  // 1画素を1バイトで表した絵。上の4ビットが濃さで、下の4ビットが、文字の色を
  // 混ぜる割合。残りは、ふちの黒になる。
  uint8_t *ink;
  std::string text; // 絵にしてある文字
  uint32_t color;
} overlay[LINES_ON_VIDEO];
lv_obj_t *overlay_areas[LINES_ON_VIDEO]; // それを出す場所
lv_obj_t *canvas; // 字幕を絵にするときに、文字を描く所。画面には出さない
lv_obj_t *button, *button_text; // 大きいボタン。「話す」「続ける」「スマホで同意」
lv_obj_t *end_button;           // 「終わる」。止めている間だけ出す
// 話すときに出すもの。sending は、映像を送っている間だけ出す赤い印。
lv_obj_t *pause_button, *camera_button, *camera_icon, *sending, *condition;
lv_obj_t *gear, *cover;
// Wi-Fiを選ぶボタン、タイマー、少なくなった電池を、横に並べる入れ物。
// 話していないときは画面の上、話すときは左上の様子の下に置く。
lv_obj_t *marks;
// 絵と文字の印。battery は「話す」の画面、low はほかの画面に出す電池の残り。
struct Mark {
  lv_obj_t *box, *icon, *text;
} battery, low, remaining;
lv_obj_t *alarm; // 時間になったことを知らせる画面。出していなければ nullptr
bool video_wanted = true; // 字幕だけでなく、映像も出すか
bool in_talk = false;     // 映像と字幕を出しているところか
bool warning = false;     // もうすぐ止めると知らせているところか
std::atomic<bool> alarm_touched{false};
// ボタンは、指を離したときに働く。押している間に、AIがカメラを切ったり、Wi-Fiの
// 様子が変わったりすると、押したときの見た目と逆のことをしてしまう。
// そうならないように、押したときの様子を覚えておく。
bool camera_was_on = false, consent_was_shown = false;
std::atomic<int> camera_wanted{-1}; // ボタンで選ばれた、カメラの入り切り。なければ -1
std::atomic<uint32_t> untouched_ms{0};
std::atomic<uint32_t> beats{0}; // 画面を描く処理が動いている間、増え続ける数
live_transcript_t *snapshot; // 大きいので、screen_init() で外付けのメモリに置く
uint32_t revision = UINT32_MAX;

// ── 字幕 ──
// 行の頭に置かない文字と、行の終わりに置かない文字。
bool contains(const char *set, uint32_t c) {
  for (uint32_t i = 0; set[i];)
    if (lv_text_encoded_next(set, &i) == c)
      return true;
  return false;
}
bool may_break(const char *text, uint32_t at) {
  uint32_t next = at, last = at;
  return !contains("、。，．,.・：；:;？！?!）)」』】〕〉》］｝”’ー〜～…‥々"
                   "ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ％%",
                   lv_text_encoded_next(text, &next)) &&
         !contains("（(「『【〔〈《［｛“‘￥¥", lv_text_encoded_prev(text, &last));
}
// 1行に入るバイト数を返す。折り返す場所が悪ければ、何文字か前にずらす。
size_t next_line(const char *text) {
  lv_text_attributes_t attributes{};
  attributes.max_width = LINE_WIDTH;
  const uint32_t full = lv_text_get_next_line(text, LV_TEXT_LEN_MAX, &font,
                                              nullptr, &attributes);
  if (!text[full] || text[full - 1] == '\n')
    return full;
  uint32_t at = full;
  for (int i = 0; i < 4 && at; ++i) {
    if (may_break(text, at))
      return at;
    lv_text_encoded_prev(text, &at);
  }
  return full;
}
// 字幕の絵を、映像の上に重ねる。映像と同じように、画面を描くときに呼ばれ、
// その分を直接書く。LVGLに頼むと、文字のない所まで混ぜ合わせるので、重い。
void blend_overlay(lv_event_t *event) {
  // 絵の1バイトごとの、残す映像と、混ぜる文字の色の割合。32で、全部になる。
  struct Share {
    uint8_t back, text;
  };
  static constexpr auto SHARES = [] {
    std::array<Share, 256> shares{};
    for (int i = 0; i < 256; ++i)
      shares[i] = {uint8_t(32 - (i >> 4) * 32 / 15),
                   uint8_t((i >> 4) * (i & 15) * 32 / 225)};
    return shares;
  }();
  // 赤、緑、青を、1度にかけ算できるように、間をあけて並べる。
  constexpr uint32_t APART = 0x07E0F81F;
  const auto &line = overlay[uintptr_t(lv_event_get_user_data(event))];
  const uint32_t color = lv_color_to_u16(lv_color_hex(line.color));
  const uint32_t text = (color | color << 16) & APART;

  lv_area_t place;
  lv_obj_get_coords(lv_event_get_current_target_obj(event), &place);
  auto *layer = lv_event_get_layer(event);
  const auto &part = layer->_clip_area;
  const int first = std::max(part.y1, place.y1),
            last = std::min(part.y2, place.y2);
  for (int y = first; y <= last; ++y) {
    auto *start = static_cast<uint16_t *>(lv_draw_layer_go_to_xy(
        layer, part.x1 - layer->buf_area.x1, y - layer->buf_area.y1));
    const uint8_t *row = line.ink + (y - place.y1) * 320;
    // 4画素ずつ読む。文字のない所は、まとめて飛ばせる。
    for (int x = part.x1 & ~3; x <= part.x2; x += 4) {
      uint32_t four = *reinterpret_cast<const uint32_t *>(row + x);
      if (!four)
        continue;
      if (x < part.x1) // 描く範囲からはみ出す画素を、外す
        four &= ~0u << 8 * (part.x1 - x);
      if (x + 3 > part.x2)
        four &= ~0u >> 8 * (x + 3 - part.x2);
      for (auto *to = start + x - part.x1; four; ++to, four >>= 8) {
        const uint32_t dot = four & 255;
        if (!dot)
          continue;
        const uint32_t back = (*to | uint32_t(*to) << 16) & APART;
        const uint32_t made =
            (back * SHARES[dot].back + text * SHARES[dot].text) >> 5 & APART;
        *to = made | made >> 16;
      }
    }
  }
}
// 映像の下に重ねる count 行の字幕のうち、n 行目を変える。
// 映像は1秒に10回ほど描き直すので、文字は変わったときだけ描いて、絵にしておく。
void draw_overlay(unsigned n, unsigned count, const char *text, uint32_t color,
                  bool center = false) {
  auto &line = overlay[n];
  auto *ready = std::find_if(&line, std::end(overlay), [&](const Overlay &old) {
    return old.text == text && old.color == color;
  });
  if (ready != std::end(overlay)) {
    // 前と同じか、下の行から上がってきた文字。絵をそのまま使う。
    std::swap(line, *ready);
  } else {
    line.text = text;
    line.color = color;
    lv_canvas_fill_bg(canvas, lv_color_black(), LV_OPA_TRANSP);
    lv_layer_t layer;
    lv_canvas_init_layer(canvas, &layer);
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.font = &font;
    label.text = text;
    label.align = center ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT;
    const auto draw = [&](int x, int y, uint32_t ink) {
      label.color = lv_color_hex(ink);
      const lv_area_t area{x, y, x + LINE_WIDTH - 1, y + LINE_HEIGHT - 1};
      lv_draw_label(&layer, &label, &area);
    };
    // 黒い文字を8つの向きにずらして描き、その上に色の付いた文字を描く。
    for (const auto &[x, y] : {std::pair{-EDGE, 0}, {EDGE, 0}, {0, -EDGE},
                              {0, EDGE}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}})
      draw(4 + x, EDGE + y, 0x000000);
    draw(4, EDGE, color);
    lv_canvas_finish_layer(canvas, &layer);

    // 描いた絵を、1画素1バイトに縮める。文字の色の割合は、明るさで分かる。
    const auto brightest = [](uint32_t c) {
      return std::max({c >> 16 & 255, c >> 8 & 255, c & 255});
    };
    const uint32_t full = brightest(color);
    const auto *drawn = lv_canvas_get_draw_buf(canvas);
    for (int y = 0; y < INK_HEIGHT; ++y) {
      const auto *from = reinterpret_cast<const uint32_t *>(
          drawn->data + y * drawn->header.stride);
      for (int x = 0; x < 320; ++x) {
        const uint32_t deep = ((from[x] >> 24) * INK * 15 / 255 + 127) / 255;
        const uint32_t mix =
            std::min<uint32_t>((brightest(from[x]) * 15 + full / 2) / full, 15);
        line.ink[y * 320 + x] = deep ? deep << 4 | mix : 0;
      }
    }
  }
  auto *area = overlay_areas[n];
  lv_obj_set_y(area, 236 - (int(count) - int(n)) * LINE_HEIGHT - EDGE);
  show(area, n < count);
  lv_obj_invalidate(area);
}
// 発話を行に分けて並べ、最後の room 行を出す。あふれたら1行ずつ上へ送る。
void draw_captions(unsigned room, bool on_video) {
  // 一番上に出ている行の位置。次もここから並べるので、折り返しがずれない。
  static uint32_t conversation = 0, top_block = 0;
  static size_t top_at = 0;

  live_esp32_transcripts(snapshot);
  live_caption_view::simplify(*snapshot, [](uint32_t c) {
    lv_font_glyph_dsc_t glyph{};
    return lv_font_get_glyph_dsc(&font, &glyph, c, 0) && !glyph.is_placeholder;
  });
  if (conversation != snapshot->generation) { // 新しい会話が始まった
    conversation = snapshot->generation;
    top_block = 0;
  }
  const auto *blocks = snapshot->blocks;
  unsigned first = 0;
  while (first < snapshot->count && blocks[first].id != top_block)
    ++first;
  if (first == snapshot->count)
    first = top_at = 0;

  struct Row {
    unsigned block;
    size_t at, length;
  } rows[LINE_COUNT]; // いつも最後の7行だけが残る
  unsigned total = 0;
  for (unsigned i = first; i < snapshot->count; ++i)
    for (size_t at = i == first ? top_at : 0; blocks[i].text[at];) {
      const size_t length = next_line(blocks[i].text + at);
      rows[total++ % LINE_COUNT] = {i, at, length};
      at += length;
    }
  const unsigned count = std::min(total, room);
  for (unsigned n = 0; n < LINE_COUNT; ++n) {
    char value[LIVE_TRANSCRIPT_BYTES] = "";
    uint32_t color = ASSISTANT;
    if (n < count) {
      const auto &row = rows[(total - count + n) % LINE_COUNT];
      size_t length = row.length;
      memcpy(value, blocks[row.block].text + row.at, length);
      while (length && strchr(" \r\n", value[length - 1]))
        --length;
      value[length] = 0;
      if (blocks[row.block].speaker == LIVE_SPEAKER_USER)
        color = USER;
    }
    if (!on_video) {
      set_color(lines[n], color);
      set_text(lines[n], value);
    } else if (n < LINES_ON_VIDEO) {
      draw_overlay(n, count, value, color);
    }
  }
  lv_obj_set_height(captions, int(count) * LINE_HEIGHT + 8);
  if (total) {
    const auto &top = rows[total > LINE_COUNT ? total % LINE_COUNT : 0];
    top_block = blocks[top.block].id;
    top_at = top.at;
  }
  revision = snapshot->revision;
}

// ── お知らせ ──
const char *idle_text(const Talk &talk) {
  if (!*settings.api_key)
    return "設定がありません。\nパソコンで write.py を\n実行してください。";
  char name[33];
  switch (wifi_state(name)) {
  case WifiState::SEARCHING:
    return "Wi-Fiを探しています";
  case WifiState::JOINING:
    return "Wi-Fiにつないでいます";
  case WifiState::OFFLINE:
    return wifi_full() ? "つなげる台数がいっぱいで、\nWi-Fiに断られました。"
                       : "Wi-Fiにつながっていません。\n"
                         "いちばん上で選んでください。";
  case WifiState::CONSENT:
    return "このWi-Fiを使うには、\n画面での同意が要ります。";
  case WifiState::ONLINE:
    break;
  }
  return talk.message  ? talk.message
         : talk.paused ? mode_text().paused
                       : mode_text().about;
}
// 画面の中ほどに出すと、何行になるか。
constexpr int NOTICE_WIDTH = 312, NOTICE_SPACE = 5;
int count_lines(const char *text) {
  lv_point_t size;
  lv_text_get_size(&size, text, &font, 0, NOTICE_SPACE, NOTICE_WIDTH,
                   LV_TEXT_FLAG_NONE);
  return (size.y + NOTICE_SPACE) / (LINE_HEIGHT + NOTICE_SPACE);
}
// 大きいボタンが、「スマホで同意」になっているか。
bool consent_shown() {
  char name[33];
  return wifi_state(name) == WifiState::CONSENT;
}
void touch_screen(lv_event_t *) {
  // 知らせを消すためにさわったときは、そのままにする。
  if (in_talk && settings.uses_camera() && !warning)
    video_wanted = !video_wanted;
}
// カメラのボタンが押されたとき、AIがカメラを切ったとき、モードを替えたときに、
// 映像を送るか送らないかを切りかえる。
void update_camera() {
  if (const int wanted = camera_wanted.exchange(-1);
      wanted >= 0 && wanted != settings.camera) {
    settings.camera = wanted;
    settings_save();
  }
  static int drawn = -1;
  if (drawn == settings.uses_camera())
    return;
  drawn = settings.uses_camera();
  video_wanted = true;
  live_esp32_camera(drawn);
  set_text(camera_icon, drawn ? "\uF03D" : "\uF4E2");
  set_button_color(camera_button, drawn ? WHITE : GRAY);
}

// 話していないときに、知らせの下に出す文。止めた会話の時間と料金か、今月の合計。
std::string detail_text(const Talk &talk) {
  if (talk.on)
    return "";
  if (talk.paused)
    return duration_text(cost_talk().seconds) + "、" + cost_text(cost_talk());
  const auto month = cost_month();
  return month.seconds ? "今月は" + cost_text(month) : "";
}

// ── 印 ──
Mark new_mark(lv_obj_t *parent, lv_flex_flow_t flow, const char *symbol = "") {
  auto *box = new_area(parent, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(box, flow);
  lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(box, 6, 0);
  lv_obj_set_style_radius(box, 8, 0);
  lv_obj_set_style_bg_color(box, lv_color_black(), 0);
  return {box, new_icon(box, WHITE, symbol), new_label(box, WHITE)};
}
// 電池の残りを出す。「話す」の画面では、いつも出す。ほかの画面では、少ない
// ときだけ、タイマーなどと並べて出す。並べて出しているかどうかを返す。
bool draw_battery(bool home) {
  const auto now = power_battery();
  const bool few = now.percent <= LOW_BATTERY && !now.charging;
  const bool known = now.percent >= 0 && *settings.api_key;
  static constexpr const char *LEVELS[] = {
      LV_SYMBOL_BATTERY_EMPTY, LV_SYMBOL_BATTERY_1, LV_SYMBOL_BATTERY_2,
      LV_SYMBOL_BATTERY_3, LV_SYMBOL_BATTERY_FULL};
  const int percent = std::max(now.percent, 0);
  const auto color = few ? RED : now.charging ? GREEN : GRAY;
  for (const auto &mark : {battery, low}) {
    set_text(mark.icon,
             now.charging ? LV_SYMBOL_CHARGE : LEVELS[(percent + 12) / 25]);
    set_text(mark.text, (std::to_string(percent) + "%").c_str());
    set_color(mark.icon, color);
    set_color(mark.text, color);
  }
  show(battery.box, known && home);
  show(low.box, known && few && !home);
  return known && few && !home;
}

// ── タイマー ──
// 残り時間の印を出す。時間になったら、画面いっぱいに知らせる。
void draw_timer(const Timer &timer) {
  show(remaining.box, timer.left);
  if (timer.left) {
    char text[16];
    const int hours = timer.left / 3600, minutes = timer.left / 60 % 60;
    if (hours)
      snprintf(text, sizeof(text), "%d:%02d:%02d", hours, minutes,
               timer.left % 60);
    else
      snprintf(text, sizeof(text), "%d:%02d", minutes, timer.left % 60);
    set_text(remaining.text, text);
  }

  const bool ringing = timer.on && !timer.left;
  if (ringing && !alarm) {
    lv_display_trigger_activity(nullptr); // 画面が消えていれば、点ける
    alarm = new_area(lv_layer_top(), 0, 0, 320, 240);
    lv_obj_move_background(alarm); // 消えた画面を点けるときは、cover が先
    lv_obj_set_clickable(alarm, true);
    lv_obj_add_event_cb(
        alarm, [](lv_event_t *) { alarm_touched = true; }, LV_EVENT_CLICKED,
        nullptr);
    lv_obj_set_style_bg_color(alarm, lv_color_hex(YELLOW), 0);
    lv_obj_set_style_bg_opa(alarm, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(alarm, &font, 0);
    lv_obj_set_flex_flow(alarm, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(alarm, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(alarm, 14, 0);
    new_icon(alarm, 0x000000, LV_SYMBOL_BELL);
    new_label(alarm, 0x000000, timer.title.c_str());
    if (!timer.label.empty()) {
      auto *label = new_line(alarm, 0, 0, 300, 0x000000,
                             printable(timer.label.c_str()).c_str());
      lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    }
    new_label(alarm, 0x000000, "さわると止まります");
  } else if (!ringing && alarm) {
    lv_obj_delete(alarm);
    alarm = nullptr;
  }
}

// ── 画面を消す、電源を切る ──
// 話していないときに1分さわらなければ、電池を節約するために消す。触るとまた点く。
// 電池だけで動いていれば、消えたまま10分たつと、電源も切る。
// タイマーがかかっている間は、電源を切らない。
void update_rest(const Talk &talk, const Timer &timer) {
  static bool on = false, paused = false, rang = false, resting = false;
  static int light = -1;
  static int64_t settled_at = 0, power_off_at = 0;
  const int64_t now = esp_timer_get_time();
  if (on && !talk.on)
    lv_display_trigger_activity(nullptr); // 終わったところから1分を数える
  if (on != talk.on || paused != talk.paused || rang != bool(alarm))
    settled_at = now + SETTLE_US;
  on = talk.on;
  paused = talk.paused;
  rang = alarm;
  untouched_ms = lv_display_get_inactive_time(nullptr);

  const bool rest = !talk.on && untouched_ms > REST_MS;
  // 点けるためにさわったときも、下のボタンが押されないようにする。
  show(cover, rest || now < settled_at);
  if (!rest || power_battery().usb || timer.left) {
    power_off_at = now + POWER_OFF_US;
  } else if (now >= power_off_at) {
    power_off_at = now + POWER_OFF_US; // 切れなかったら、またあとで試す
    power_off();
  }
  if (const int level = rest ? 0 : settings.brightness; level != light) {
    light = level;
    power_light(light);
  }
  if (rest == resting)
    return;
  resting = rest;
  wifi_rest(resting);
  talk_rest(resting);
}
} // namespace

void screen_init() {
  snapshot = new live_transcript_t{};
  bsp_display_cfg_t config{};
  config.lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
  config.lvgl_port_cfg.task_priority = 2; // AIに送る映像の処理と同じにして、CPUを分け合う
  config.lvgl_port_cfg.task_affinity = 1;
  config.lvgl_port_cfg.task_stack = 8192;
  config.buffer_size = 320 * 20;
  config.double_buffer = true;
  config.flags.buff_dma = true;
  auto *display = bsp_display_start_with_config(&config);
  ESP_ERROR_CHECK(display ? ESP_OK : ESP_FAIL);
  ESP_ERROR_CHECK(bsp_display_lock(0) ? ESP_OK : ESP_FAIL);
  // 描いたものを液晶へ送り終わるまで、CPUをほかの仕事にゆずって待つ。
  // 決めておかないと、LVGLはCPUを使ったまま待つ。
  lv_display_set_flush_wait_cb(display, [](lv_display_t *waiting) {
    while (waiting->flushing)
      vTaskDelay(1);
  });

  lv_timer_create([](lv_timer_t *) { ++beats; }, 500, nullptr);

  // 字間はそのままに、行の高さだけ画面に合わせて詰める。
  font = noto_sans_jp;
  font.line_height = LINE_HEIGHT;
  font.base_line = 5;

  auto *screen = lv_screen_active();
  lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
  lv_obj_set_style_text_font(screen, &font, 0);
  lv_obj_set_scrollable(screen, false);
  lv_obj_add_event_cb(screen, touch_screen, LV_EVENT_CLICKED, nullptr);

  video = new_area(screen, 0, 0, 320, 240);
  preview_init(video);

  marks = new_area(screen, 0, 0, 304, 0);
  lv_obj_set_flex_flow(marks, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(marks, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(marks, 6, 0);
  wifi_button = new_button(marks, 0, 0, 0, 38, GRAY,
                           [](lv_event_t *) { wifi_pages_open(); });
  lv_obj_set_flex_grow(wifi_button, 1); // 印が出ている分だけ、短くなる
  lv_obj_set_style_pad_left(wifi_button, 9, 0);
  lv_obj_set_style_pad_right(wifi_button, 37, 0);
  wifi_text = new_line(wifi_button, 0, 5, LV_PCT(100), WHITE);
  auto *arrow = lv_label_create(wifi_button);
  lv_label_set_text(arrow, "▼");
  lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, 29, 0);
  remaining = new_mark(marks, LV_FLEX_FLOW_ROW, LV_SYMBOL_BELL);
  low = new_mark(marks, LV_FLEX_FLOW_ROW);
  for (const auto &mark : {remaining, low})
    lv_obj_set_style_pad_hor(mark.box, 9, 0);
  // ボタンの少し外をさわっても押せるように、入れ物を広げておく。
  modes = new_area(screen, 4, 48, 312, 46);
  for (size_t i = 0; i < std::size(MODES); ++i) {
    mode_buttons[i] = new_button(
        modes, 4 + 104 * int(i), 4, 96, 38, GRAY,
        [](lv_event_t *event) {
          talk_mode(Mode(reinterpret_cast<intptr_t>(
              lv_event_get_user_data(event))));
        },
        MODES[i].name, reinterpret_cast<void *>(i));
    lv_obj_set_ext_click_area(mode_buttons[i], 4);
  }
  battery = new_mark(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_width(battery.box, 58);
  lv_obj_align(battery.box, LV_ALIGN_BOTTOM_LEFT, 4, -20);

  middle = new_area(screen, 0, 0, 320, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(middle, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(middle, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(middle, 5, 0);
  notice = new_label(middle, WHITE);
  lv_obj_set_width(notice, NOTICE_WIDTH);
  lv_label_set_long_mode(notice, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(notice, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_line_space(notice, NOTICE_SPACE, 0);
  detail = new_label(middle, GRAY);

  captions = new_area(screen, 0, 0, 320, 0);
  for (unsigned i = 0; i < LINE_COUNT; ++i) {
    lines[i] = new_label(captions, ASSISTANT);
    lv_obj_set_pos(lines[i], 4, 4 + int(i) * LINE_HEIGHT);
  }
  overlays = new_area(screen, 0, 0, 320, 240);
  for (unsigned i = 0; i < LINES_ON_VIDEO; ++i) {
    overlay[i].ink = static_cast<uint8_t *>(calloc(INK_HEIGHT, 320));
    overlay_areas[i] = new_area(overlays, 0, 0, 320, INK_HEIGHT);
    lv_obj_add_event_cb(overlay_areas[i], blend_overlay, LV_EVENT_DRAW_MAIN,
                        reinterpret_cast<void *>(uintptr_t(i)));
  }
  canvas = lv_canvas_create(overlays);
  lv_canvas_set_draw_buf(canvas, lv_draw_buf_create(320, INK_HEIGHT,
                                                    LV_COLOR_FORMAT_ARGB8888, 0));
  show(canvas, false);

  button = new_button(screen, 0, 0, 0, BIG, GREEN, [](lv_event_t *) {
    if (consent_shown() != consent_was_shown)
      return; // 押している間に、ボタンの意味が変わった
    if (consent_was_shown)
      wifi_pages_consent();
    else
      talk_start();
  });
  lv_obj_add_event_cb(
      button, [](lv_event_t *) { consent_was_shown = consent_shown(); },
      LV_EVENT_PRESSED, nullptr);
  button_text = lv_label_create(button);
  end_button = new_button(screen, 8, 156, 96, BIG, WHITE,
                          [](lv_event_t *) { talk_end(); }, "終わる");
  for (auto *big : {button, end_button}) {
    lv_obj_set_style_radius(big, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_ext_click_area(big, 4);
  }
  lv_obj_center(button_text);

  // 話すときに、右上に並べるボタン。映像が見えるように、後ろを少し透かす。
  pause_button = new_button(screen, 269, 5, SMALL, 40, RED,
                            [](lv_event_t *) { talk_pause(); });
  lv_obj_center(new_icon(pause_button, RED, LV_SYMBOL_PAUSE));
  camera_button = new_button(screen, 217, 5, SMALL, 40, WHITE,
                             [](lv_event_t *) { camera_wanted = !camera_was_on; });
  lv_obj_add_event_cb(
      camera_button, [](lv_event_t *) { camera_was_on = settings.camera; },
      LV_EVENT_PRESSED, nullptr);
  camera_icon = lv_label_create(camera_button);
  lv_obj_set_style_text_font(camera_icon, &camera_icons, 0);
  lv_obj_center(camera_icon);
  sending = new_area(camera_button, SMALL - 13, 1, 10, 10);
  lv_obj_set_style_radius(sending, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(sending, lv_color_hex(RED), 0);
  lv_obj_set_style_bg_opa(sending, LV_OPA_COVER, 0);
  gear = new_button(screen, 0, 0, 48, 48, GRAY,
                    [](lv_event_t *) { settings_page_open(); });
  lv_obj_center(new_icon(gear, WHITE, LV_SYMBOL_SETTINGS));
  for (auto *small : {pause_button, camera_button, gear}) {
    lv_obj_set_style_bg_opa(small, SHADE, 0);
    lv_obj_set_ext_click_area(small, 3);
  }

  // 話すときに、左上に出す今の様子。
  condition = new_label(screen, GREEN);
  lv_obj_set_pos(condition, 5, 5);
  lv_obj_set_style_pad_hor(condition, 9, 0);
  lv_obj_set_style_pad_ver(condition, 5, 0);
  lv_obj_set_style_radius(condition, 8, 0);
  lv_obj_set_style_bg_color(condition, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(condition, SHADE, 0);

  cover = new_area(lv_layer_top(), 0, 0, 320, 240);
  lv_obj_set_clickable(cover, true);
  show(cover, false);
  bsp_display_unlock();
  power_light(settings.brightness);
}

uint32_t screen_untouched_ms() { return untouched_ms; }

bool screen_alive() {
  static uint32_t last = 0;
  const uint32_t now = beats;
  return std::exchange(last, now) != now;
}
void screen_update(const Talk &talk) {
  live_esp32_status_t state{};
  live_esp32_status(&state);
  if (!bsp_display_lock(100))
    return;
  in_talk = talk.open;
  warning = talk.stopping_soon;
  if (alarm_touched.exchange(false))
    timer_cancel();
  const auto timer = timer_update();
  draw_timer(timer);
  update_rest(talk, timer);
  update_camera();
  const bool video_shown = in_talk && settings.uses_camera() && video_wanted;
  preview_show(video_shown);
  if (wifi_pages_update() || settings_page_update(talk.on)) {
    show(video, false);
    bsp_display_unlock();
    return;
  }
  const bool talked = in_talk && state.transcript_has_text;
  const bool home = !talk.on && !talk.paused;

  // カメラの準備ができるまで（と、カメラが使えないとき）は、字幕だけを出す。
  const bool on_video = video_shown && preview_ready();
  show(video, on_video);

  // 左上の様子の下に印を出すときは、字幕を1行減らす。
  const bool with_marks = draw_battery(home) || timer.left;
  const unsigned room = on_video     ? LINES_ON_VIDEO
                        : with_marks ? LINE_COUNT - 1
                                     : LINE_COUNT;
  static unsigned drawn_room = 0; // 字幕を並べたときの行数。0なら、まだ並べていない
  if (talked && (revision != state.transcript_revision || room != drawn_room)) {
    draw_captions(room, on_video);
    drawn_room = room;
  }
  show(overlays, on_video);
  show(captions, talked && !on_video);
  show(middle, !talked && !on_video);
  bool picking = false; // モードを選ぶボタンを出しているか
  if (!talked) {
    const char *text = !talk.on            ? idle_text(talk)
                       : talk.reconnecting ? "つなぎ直しています"
                       : in_talk           ? mode_text().first
                                           : "つないでいます";
    // ボタンを出すと、知らせは2行までしか入らない。長ければ、知らせを優先する。
    const int count = count_lines(text);
    picking = home && *settings.api_key && count <= 2;
    const auto more = detail_text(talk);
    set_text(detail, more.c_str());
    show(detail, !more.empty() && count + picking <= 2);
    if (!on_video)
      set_text(notice, text);
    else
      for (unsigned n = 0; n < LINES_ON_VIDEO; ++n)
        draw_overlay(n, 1, n ? "" : text, WHITE, true);
    drawn_room = 0;
  }

  // 話していないときは下に大きいボタン、話すときは右上に小さいボタンを出す。
  char name[33];
  const bool consent = wifi_state(name) == WifiState::CONSENT;
  const bool ready = consent || wifi_ready();
  static int shown = -1;
  const bool camera_shown = talk.on && settings.mode != Mode::INTERPRET;
  const int look = talk.on | talk.paused << 1 | ready << 2 | on_video << 3 |
                   with_marks << 4 | picking << 5 | camera_shown << 6 |
                   consent << 7;
  if (look != shown) {
    shown = look;
    lv_obj_set_y(captions, with_marks ? 69 : 42);
    lv_obj_align(middle, LV_ALIGN_CENTER, 0, talk.on ? 0 : picking ? 3 : -21);
    show(modes, picking);
    lv_obj_set_pos(marks, talk.on ? 5 : 8, talk.on ? 46 : 6);
    lv_obj_set_height(marks, talk.on ? 27 : 38);
    for (const auto &mark : {remaining, low})
      lv_obj_set_style_bg_opa(mark.box, on_video ? SHADE : lv_opa_t(0), 0);

    show(button, !talk.on);
    show(end_button, talk.paused);
    lv_obj_set_width(button, talk.paused ? 144 : 184);
    lv_obj_set_pos(button, talk.paused ? 112 : 68, 156);
    lv_obj_set_disabled(button, !ready);
    set_button_color(button, ready ? GREEN : GRAY);
    set_text(button_text, consent       ? "スマホで同意"
                          : talk.paused ? "続ける"
                                        : "話す");

    show(pause_button, talk.on);
    show(camera_button, camera_shown);
    lv_obj_set_pos(gear, !talk.on ? 264 : camera_shown ? 165 : 217,
                   talk.on ? 5 : 167);
    lv_obj_set_size(gear, talk.on ? SMALL : 48, talk.on ? 40 : 48);
    lv_obj_set_style_radius(gear, talk.on ? 8 : LV_RADIUS_CIRCLE, 0);
  }
  static int drawn_mode = -1;
  if (drawn_mode != int(settings.mode)) {
    drawn_mode = int(settings.mode);
    for (int i = 0; i < int(std::size(MODES)); ++i)
      set_button_color(mode_buttons[i], i == drawn_mode ? GREEN : GRAY);
  }
  show(gear, *settings.api_key);
  show(sending, state.video_active);

  // 上のボタンでWi-Fiを選ぶ。つながっていないときは、緑にして目立たせる。
  show(wifi_button, !talk.on && *settings.api_key);
  if (!talk.on) {
    set_text(wifi_text,
             ready ? ("Wi-Fi：" + printable(name)).c_str() : "Wi-Fiを選ぶ");
    static int color = -1;
    if (color != ready) {
      color = ready;
      set_button_color(wifi_button, ready ? GRAY : GREEN);
      set_color(wifi_text, ready ? WHITE : GREEN);
    }
  }

  show(condition, in_talk);
  const auto [text, color] =
      talk.reconnecting    ? std::pair{"つなぎ直し中", YELLOW}
      : talk.resumed       ? std::pair{"再開しました", GREEN}
      : talk.stopping_soon ? std::pair{"まもなく停止", YELLOW}
      : state.photo_busy   ? std::pair{"撮影中", YELLOW}
      : state.standby      ? std::pair{"待機中", WHITE}
                           : std::pair{mode_text().now, GREEN};
  set_text(condition, text);
  set_color(condition, color);
  bsp_display_unlock();
}
