// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "WifiPages.hpp"
#include "Camera.hpp"
#include "Consent.hpp"
#include "QrReader.hpp"
#include "Sound.hpp"
#include "Ui.hpp"
#include "Wifi.hpp"
#include "WifiCode.hpp"
#include "esp_timer.h"
#include "src/widgets/buttonmatrix/lv_buttonmatrix_private.h"
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

using namespace ui;

namespace {
enum Page {
  CLOSED,
  LIST,     // 近くのWi-Fiの一覧
  NAME,     // 名前を手で入れる
  PASSWORD, // パスワードを入れる
  SCAN,     // カメラでQRコードを読む
  JOINING,  // つないでいる
  FAILED,   // 読んだQRコードでは、つながらなかった
  CONSENT,  // 同意の画面を、スマートフォンで開く
};
// ボタンの処理の中では画面を作り替えず、次に出す画面を決めるだけにする。
Page page = CLOSED, next_page = CLOSED;
bool changed = false;

lv_obj_t *panel;   // 画面全体をおおう土台
lv_obj_t *message; // 一覧や接続中の画面の、まん中の文
lv_obj_t *body, *cancel, *title, *field, *keys;
std::vector<WifiNearby> list;
bool waiting = false; // 一覧が届くのを待っている

char name[33], password[65]; // 入れている途中の文字。失敗しても消さない
bool by_hand = false;        // 名前も手で入れた
bool scanned = false;        // 名前とパスワードを、QRコードから読んだ
const char *problem;         // 前の失敗の説明
int64_t joined_at, scan_until, note_until, consent_until;

void go(Page to) {
  next_page = to;
  changed = true;
}
void join(const char *word) {
  problem = nullptr;
  wifi_join(name, word);
  go(JOINING);
}
lv_obj_t *new_message(int y, uint32_t color, const char *text) {
  auto *label = new_label(panel, color, text);
  lv_obj_set_width(label, 312);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_line_space(label, 5, 0);
  lv_obj_align(label, LV_ALIGN_CENTER, 0, y);
  return label;
}

// ── 近くのWi-Fiの一覧 ──
void choose(lv_event_t *event) {
  const auto &network = list[size_t(lv_event_get_user_data(event))];
  char current[33];
  const auto state = wifi_state(current);
  if (!strcmp(current, network.name)) {
    if (state == WifiState::ONLINE)
      return go(CLOSED);
    if (state == WifiState::CONSENT)
      return go(CONSENT);
  }
  if (strcmp(name, network.name)) { // 別の相手なら、入れかけの文字は使わない
    strcpy(name, network.name);
    *password = 0;
  }
  by_hand = scanned = false;
  problem = nullptr;
  if (network.saved)
    join(nullptr);
  else if (network.open)
    join("");
  else
    go(PASSWORD);
}
void start_search() {
  waiting = true;
  lv_obj_clean(body);
  show(message, true);
  set_text(message, "Wi-Fiを探しています");
  wifi_search();
}
void build_list() {
  new_button(panel, 4, 5, 62, 38, GRAY, [](lv_event_t *) { go(CLOSED); },
             "戻る");
  new_button(panel, 72, 5, 110, 38, GREEN, [](lv_event_t *) { go(SCAN); },
             "QRコード");
  new_button(
      panel, 188, 5, 78, 38, GRAY,
      [](lv_event_t *) {
        if (!by_hand)
          *name = *password = 0;
        by_hand = true;
        scanned = false;
        problem = nullptr;
        go(NAME);
      },
      "手入力");
  auto *again = new_button(panel, 272, 5, 44, 38, GRAY,
                           [](lv_event_t *) { start_search(); });
  lv_obj_center(new_icon(again, GRAY, LV_SYMBOL_REFRESH));
  message = new_message(20, WHITE, "");
  body = new_area(panel, 0, 50, 320, 190);
  lv_obj_set_scrollable(body, true);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  start_search();
}
void fill_list() {
  waiting = false;
  char current[33];
  const auto state = wifi_state(current);
  const bool online = state == WifiState::ONLINE || state == WifiState::CONSENT;
  show(message, list.empty());
  set_text(message, "使えるWi-Fiが\n見つかりません。");
  for (size_t i = 0; i < list.size(); ++i) {
    const auto &network = list[i];
    const bool here = online && !strcmp(current, network.name);
    const char *tag = here            ? "接続中"
                      : network.saved ? "保存"
                      : network.open  ? "鍵なし"
                                      : "";
    const auto color = here ? GREEN : WHITE;
    auto *row = new_button(body, 8, int(i) * 45, 304, 41, color, choose,
                           nullptr, reinterpret_cast<void *>(i));
    lv_obj_set_scroll_on_focus(row, false);
    new_line(row, 9, 6, *tag ? 208 : 286, color,
             printable(network.name).c_str());
    auto *note = new_label(row, here ? GREEN : GRAY, tag);
    lv_obj_align(note, LV_ALIGN_RIGHT_MID, -9, 0);
  }
}

// ── 名前とパスワードの入力 ──
// 最後のキーの文字は、名前とパスワードで変える。
const char *LOWER[] = {
    "1",   "2", "3", "4", "5", "6", "7", "8", "9",  "0", "\n", //
    "q",   "w", "e", "r", "t", "y", "u", "i", "o",  "p", "\n", //
    "a",   "s", "d", "f", "g", "h", "j", "k", "l",  "\n",      //
    "ABC", "z", "x", "c", "v", "b", "n", "m", "\n",            //
    "戻る", "記号", "空白", "消す", "",  ""};
const char *UPPER[] = {
    "1",   "2", "3", "4", "5", "6", "7", "8", "9",  "0", "\n", //
    "Q",   "W", "E", "R", "T", "Y", "U", "I", "O",  "P", "\n", //
    "A",   "S", "D", "F", "G", "H", "J", "K", "L",  "\n",      //
    "abc", "Z", "X", "C", "V", "B", "N", "M", "\n",            //
    "戻る", "記号", "空白", "消す", "",  ""};
const char *SYMBOL[] = {
    "-", "_",  ".", ",", ":", ";", "!", "?",  "\n", //
    "@", "#",  "$", "%", "&", "*", "+", "=",  "\n", //
    "/", "\\", "|", "~", "^", "`", "'", "\"", "\n", //
    "(", ")",  "[", "]", "{", "}", "<", ">",  "\n", //
    "戻る", "英字", "空白", "消す", "", ""};

template <size_t N> void show_keys(const char *(&map)[N]) {
  map[N - 2] = page == NAME ? "次へ" : "つなぐ";
  lv_buttonmatrix_set_map(keys, map);
  lv_buttonmatrix_clear_button_ctrl_all(keys, lv_buttonmatrix_ctrl_t(0xFFFF));
  const char *key;
  for (uint32_t i = 0; (key = lv_buttonmatrix_get_button_text(keys, i)); ++i) {
    const bool letter = !key[1];
    const bool erase = !strcmp(key, "消す"); // 押し続けると、続けて消える
    lv_buttonmatrix_set_button_width(keys, i, letter ? 2 : 3);
    if (letter)
      lv_buttonmatrix_set_button_ctrl(keys, i, LV_BUTTONMATRIX_CTRL_POPOVER);
    else if (!erase)
      lv_buttonmatrix_set_button_ctrl(keys, i, LV_BUTTONMATRIX_CTRL_CLICK_TRIG);
    if (!erase)
      lv_buttonmatrix_set_button_ctrl(keys, i, LV_BUTTONMATRIX_CTRL_NO_REPEAT);
    if (key == map[N - 2]) {
      lv_buttonmatrix_set_button_width(keys, i, 5);
      lv_buttonmatrix_set_button_ctrl(keys, i, LV_BUTTONMATRIX_CTRL_CHECKED);
    }
  }
}
void show_title() {
  const std::string text =
      problem        ? problem
      : page == NAME ? "Wi-Fiの名前"
                     : "パスワード：" + printable(name);
  set_text(title, text.c_str());
  set_color(title, problem ? RED : WHITE);
}
void keep_text() {
  strcpy(page == NAME ? name : password, lv_textarea_get_text(field));
}
void submit() {
  keep_text();
  if (page == NAME) {
    if (*name)
      go(PASSWORD);
    return;
  }
  // 名前を手で入れたときは、空のままなら「パスワードなし」とみなす。
  const size_t length = strlen(password);
  if (length < 8 && !(by_hand && !length)) {
    problem = "パスワードは8文字以上です";
    return show_title();
  }
  join(password);
}
void type(lv_event_t *) {
  const char *key = lv_buttonmatrix_get_button_text(
      keys, lv_buttonmatrix_get_selected_button(keys));
  if (!key)
    return;
  const auto is = [&](const char *text) { return !strcmp(key, text); };
  problem = nullptr; // 打ち直し始めたら、前の失敗の説明は消す
  show_title();
  if (!key[1])
    lv_textarea_add_text(field, key);
  else if (is("空白"))
    lv_textarea_add_text(field, " ");
  else if (is("消す"))
    lv_textarea_delete_char(field);
  else if (is("ABC"))
    show_keys(UPPER);
  else if (is("abc") || is("英字"))
    show_keys(LOWER);
  else if (is("記号"))
    show_keys(SYMBOL);
  else if (is("戻る")) {
    keep_text();
    go(page == PASSWORD && by_hand ? NAME : LIST);
  } else
    submit();
}
// 指が隣のキーにずれたら、そのキーを選び直す。離したときのキーが入る。
// （LVGLのままでは、ずれると押したこと自体が取り消される）
void slide(lv_event_t *event) {
  static bool letter = false; // 文字のキーから押し始めた
  auto *matrix = reinterpret_cast<lv_buttonmatrix_t *>(keys);
  const auto selected = lv_buttonmatrix_get_selected_button(keys);
  const auto is_letter = [&](uint32_t i) {
    return lv_buttonmatrix_has_button_ctrl(keys, i,
                                           LV_BUTTONMATRIX_CTRL_POPOVER);
  };
  if (lv_event_get_code(event) == LV_EVENT_PRESSED)
    letter = selected != LV_BUTTONMATRIX_BUTTON_NONE && is_letter(selected);
  if (!letter || selected != LV_BUTTONMATRIX_BUTTON_NONE)
    return;
  lv_point_t point;
  lv_indev_get_point(lv_event_get_indev(event), &point);
  lv_area_t origin;
  lv_obj_get_coords(keys, &origin);
  for (uint32_t i = 0; i < matrix->btn_cnt; ++i) {
    const auto &area = matrix->button_areas[i];
    if (is_letter(i) && point.x >= origin.x1 + area.x1 - 2 &&
        point.x <= origin.x1 + area.x2 + 2 &&
        point.y >= origin.y1 + area.y1 - 2 &&
        point.y <= origin.y1 + area.y2 + 2)
      return lv_buttonmatrix_set_selected_button(keys, i);
  }
}
void build_editor() {
  title = new_line(panel, 6, 3, 308, WHITE);
  show_title();

  field = lv_textarea_create(panel);
  lv_obj_remove_style_all(field);
  lv_obj_set_pos(field, 4, 32);
  lv_obj_set_size(field, 312, 35);
  lv_obj_set_style_border_width(field, 1, 0);
  lv_obj_set_style_border_color(field, lv_color_hex(GRAY), 0);
  lv_obj_set_style_radius(field, 6, 0);
  lv_obj_set_style_pad_hor(field, 7, 0);
  lv_obj_set_style_pad_ver(field, 3, 0);
  lv_obj_set_style_text_color(field, lv_color_hex(YELLOW), 0);
  lv_obj_set_style_text_color(field, lv_color_hex(0x66727B),
                              LV_PART_TEXTAREA_PLACEHOLDER);
  constexpr int CURSOR = int(LV_PART_CURSOR) | LV_STATE_FOCUSED;
  lv_obj_set_style_border_side(field, LV_BORDER_SIDE_LEFT, CURSOR);
  lv_obj_set_style_border_width(field, 2, CURSOR);
  lv_obj_set_style_border_color(field, lv_color_hex(GREEN), CURSOR);
  lv_obj_set_style_anim_duration(field, 500, CURSOR);
  lv_textarea_set_one_line(field, true);
  lv_textarea_set_max_length(field, page == NAME ? 32 : 64);
  lv_textarea_set_placeholder_text(field, page == NAME ? "大文字と小文字を区別して入力"
                                          : by_hand    ? "なければ空のまま"
                                                       : "8文字以上");
  lv_textarea_set_text(field, page == NAME ? name : password);
  lv_obj_set_focused(field, true);

  keys = lv_buttonmatrix_create(panel);
  lv_obj_remove_style_all(keys);
  lv_obj_set_pos(keys, 0, 70);
  lv_obj_set_size(keys, 320, 170);
  lv_obj_set_scrollable(keys, false);
  lv_obj_set_click_focusable(keys, false);
  lv_obj_set_style_pad_all(keys, 2, 0);
  lv_obj_set_style_pad_gap(keys, 3, 0);
  lv_obj_set_style_radius(keys, 5, LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(keys, LV_OPA_COVER, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(keys, lv_color_hex(0x2C343B), LV_PART_ITEMS);
  lv_obj_set_style_text_color(keys, lv_color_hex(WHITE), LV_PART_ITEMS);
  constexpr int CHECKED = int(LV_PART_ITEMS) | LV_STATE_CHECKED;
  lv_obj_set_style_bg_color(keys, lv_color_hex(0x145C40), CHECKED);
  constexpr int PRESSED = int(LV_PART_ITEMS) | LV_STATE_PRESSED;
  lv_obj_set_style_bg_color(keys, lv_color_hex(GREEN), PRESSED);
  lv_obj_set_style_text_color(keys, lv_color_black(), PRESSED);
  lv_obj_add_event_cb(keys, type, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(keys, slide, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(keys, slide, LV_EVENT_PRESSING, nullptr);
  show_keys(LOWER);
}

// ── QRコード ──
// スマートフォンの操作に手間どることもあるので、しばらく開いておく。
constexpr int64_t SCAN_LIMIT_US = 180 * 1000000LL;

void build_scan() {
  scan_until = esp_timer_get_time() + SCAN_LIMIT_US;
  note_until = 0;
  qr::take_text(); // 前に読んだものが残っていれば、捨てる
  scan_start(new_area(panel, 0, 0, 320, 240));

  // このくらいの大きさに写ると読みやすい、という目安。
  auto *frame = new_area(panel, 95, 41, 130, 130);
  lv_obj_set_style_border_width(frame, 3, 0);
  lv_obj_set_style_border_color(frame, lv_color_hex(GREEN), 0);
  lv_obj_set_style_radius(frame, 10, 0);

  new_button(panel, 4, 5, 62, 38, GRAY, [](lv_event_t *) { go(LIST); },
             "戻る");
  message = new_message(0, WHITE, "");
  lv_obj_set_width(message, 320);
  lv_obj_align(message, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_pad_ver(message, 3, 0);
  lv_obj_set_style_bg_color(message, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(message, LV_OPA_70, 0);
}
void check_scan() {
  const int64_t now = esp_timer_get_time();
  if (now > scan_until)
    return go(LIST);
  lv_display_trigger_activity(nullptr); // さわらなくても、画面を消さない

  WifiCode code;
  const std::string text = qr::take_text();
  const auto kind = read_wifi_code(text, code);
  if (kind == CodeKind::WIFI) {
    sound_check();
    strcpy(name, code.name);
    strcpy(password, code.password);
    by_hand = false;
    scanned = true;
    return join(password);
  }
  if (!text.empty()) {
    problem = kind == CodeKind::OTHER ? "Wi-Fi用のQRコードでは\nありません"
                                      : "この方式のWi-Fiには\nつなげません";
    note_until = now + 3000000;
  }
  const bool note = now < note_until;
  set_color(message, note ? YELLOW : WHITE);
  set_text(message, note              ? problem
                    : preview_ready() ? "Wi-FiのQRコードを\n枠に合わせてください"
                                      : "カメラを準備しています");
}
void build_failed() {
  new_message(-28, WHITE, ("「" + printable(name) + "」" + problem).c_str());
  new_button(panel, 16, 184, 136, 46, GRAY, [](lv_event_t *) { go(LIST); },
             "戻る");
  new_button(panel, 168, 184, 136, 46, GREEN, [](lv_event_t *) { go(SCAN); },
             "もう一度");
}

// ── 同意 ──
// 本体のWi-FiのQRコードをスマートフォンで読むと、同意の画面が開く。
// 同意の画面が自分から出ないスマートフォンのために、次に、開くためのQRコードを出す。
// 確認のメールのリンクを押すと登録が終わるWi-Fiでは、メールを読めるように、
// しばらく仮に使わせてくれる。その間も中継を続けるので、15分まで待つ。
constexpr int64_t CONSENT_LIMIT_US = 900 * 1000000LL;
// スマートフォンが本体のWi-Fiから離れてから、閉じるまでの時間。
constexpr int64_t CONSENT_END_US = 4 * 1000000LL;
constexpr const char *CONSENT_URL = "http://captive.apple.com/";
lv_obj_t *paper, *code; // QRコードと、まわりの白い所
lv_obj_t *done;         // 「終わる」。つながってから出す
int64_t phone_left_at;  // スマートフォンが、本体のWi-Fiから離れた

void build_consent() {
  consent_until = esp_timer_get_time() + CONSENT_LIMIT_US;
  joined_at = phone_left_at = 0;
  new_button(panel, 4, 5, 62, 38, GRAY, [](lv_event_t *) { go(CLOSED); },
             "戻る");
  new_line(panel, 78, 11, 238, WHITE, "スマホで同意する");
  paper = new_area(panel, 6, 50, 185, 185);
  lv_obj_set_style_bg_color(paper, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(paper, LV_OPA_COVER, 0);
  code = lv_qrcode_create(paper);
  lv_qrcode_set_size(code, 145);
  lv_obj_center(code);
  show(paper, false);
  done = new_button(panel, 92, 184, 136, 46, GREEN,
                    [](lv_event_t *) { go(CLOSED); }, "終わる");
  show(done, false);
  message = new_message(20, WHITE, "準備しています");
}
void check_consent() {
  const int64_t now = esp_timer_get_time();
  char current[33];
  const auto state = wifi_state(current);
  lv_display_trigger_activity(nullptr); // さわらなくても、画面を消さない
  if (now > consent_until)
    return go(CLOSED);

  if (state == WifiState::ONLINE) {
    if (!joined_at) {
      joined_at = now;
      sound_check();
      show(paper, false);
      // スマートフォンがつないだままなら、確認のメールなどが残っているかもしれない。
      const bool phone = relay_used();
      show(done, phone);
      set_text(message, phone ? "つながりました。\n確認のメールなどが残って\n"
                                "いれば、スマホで続けます。\n済んだら、下を押します。"
                              : "つながりました。");
      set_color(message, GREEN);
      lv_obj_set_width(message, 312);
      lv_obj_align(message, LV_ALIGN_CENTER, 0, phone ? -10 : 20);
    }
    // スマートフォンが離れたら、終わったとみなして閉じる。
    if (relay_used())
      phone_left_at = 0;
    else if (!phone_left_at)
      phone_left_at = now;
    else if (now - phone_left_at > CONSENT_END_US)
      go(CLOSED);
    return;
  }
  // 途中で切れたら、はじめの画面に戻る。戻ると、自動でつなぎ直す。
  if (state != WifiState::CONSENT)
    return go(CLOSED);
  // 仮に使えた時間が終わったら、もう一度QRコードを出す。
  if (joined_at) {
    joined_at = phone_left_at = 0;
    show(done, false);
    set_color(message, WHITE);
  }

  const std::string wifi = relay_code();
  if (wifi.empty())
    return;
  const std::string text = relay_used() ? CONSENT_URL : wifi;
  static std::string drawn; // 今のQRコードの中身
  if (lv_obj_is_visible(paper) && text == drawn)
    return;
  drawn = text;
  lv_qrcode_set_data(code, text.c_str());
  show(paper, true);
  set_text(message, relay_used() ? "スマホの\n画面で\n同意する\n\n出なければ\nこれを読む"
                                 : "スマホの\nカメラで\nこれを読み\nWi-Fiに\nつなぐ");
  lv_obj_set_width(message, 118);
  lv_obj_set_pos(message, 0, 0);
  lv_obj_align(message, LV_ALIGN_RIGHT_MID, -4, 22);
}

// ── つないでいる間 ──
void build_joining() {
  joined_at = 0;
  message = new_message(
      -30, WHITE, ("「" + printable(name) + "」に\nつないでいます").c_str());
  cancel = new_button(
      panel, 100, 178, 120, 46, RED,
      [](lv_event_t *) {
        wifi_cancel();
        go(scanned ? LIST : *password || by_hand ? PASSWORD : LIST);
      },
      "やめる");
}
void check_joining() {
  switch (wifi_join_result()) {
  case JoinResult::WAITING:
    return;
  case JoinResult::OK:
    char current[33];
    if (wifi_state(current) == WifiState::CONSENT)
      return go(CONSENT);
    if (!joined_at) {
      joined_at = esp_timer_get_time();
      set_text(message, "つながりました");
      set_color(message, GREEN);
      show(cancel, false);
    } else if (esp_timer_get_time() - joined_at > 1200000) {
      *name = *password = 0;
      by_hand = scanned = false;
      go(CLOSED);
    }
    return;
  case JoinResult::BAD_PASSWORD:
    problem = scanned ? "に\nつながりませんでした。\nパスワードが違うようです。"
                      : "パスワードが違うようです";
    break;
  case JoinResult::NOT_FOUND:
    problem = scanned ? "が\n見つかりませんでした。\n2.4GHz用のWi-Fiか、\n"
                        "確かめてください。"
                      : "見つかりませんでした";
    if (by_hand)
      return go(NAME);
    break;
  case JoinResult::FULL:
    problem = scanned ? "に\nつながりませんでした。\nつなげる台数がいっぱいです。"
                      : "つなげる台数がいっぱいです";
    break;
  case JoinResult::FAILED:
    problem = scanned ? "に\nつながりませんでした。" : "つながりませんでした";
  }
  go(scanned ? FAILED : PASSWORD);
}

void rebuild() {
  changed = false;
  if (page == SCAN)
    scan_stop(); // 映像を出している部品を片付ける前に、やめる
  page = next_page;
  if (panel)
    lv_obj_delete(panel);
  panel = nullptr;
  wifi_manual(page != CLOSED);
  wifi_relay(page == CONSENT);
  if (page == CLOSED) {
    list = {};
    return;
  }
  panel = new_area(lv_screen_active(), 0, 0, 320, 240);
  lv_obj_set_clickable(panel, true); // 下の画面のボタンが押されないようにする
  lv_obj_set_style_bg_color(panel, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
  switch (page) {
  case LIST:
    return build_list();
  case SCAN:
    return build_scan();
  case JOINING:
    return build_joining();
  case FAILED:
    return build_failed();
  case CONSENT:
    return build_consent();
  default:
    build_editor();
  }
}
} // namespace

void wifi_pages_open() { go(LIST); }
void wifi_pages_consent() { go(CONSENT); }
bool wifi_pages_update() {
  if (changed)
    rebuild();
  if (page == LIST && waiting && wifi_nearby(list))
    fill_list();
  if (page == SCAN)
    check_scan();
  if (page == JOINING)
    check_joining();
  if (page == CONSENT)
    check_consent();
  return page != CLOSED;
}
