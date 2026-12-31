// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Wifi.hpp"
#include "Clock.hpp"
#include "Consent.hpp"
#include "Settings.hpp"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "live_esp32.h"
#include "lwip/dns.h"
#include "nvs.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace {
constexpr const char *TAG = "Wifi";
constexpr size_t KNOWN_MAX = 8, NEARBY_MAX = 40;
constexpr EventBits_t GOT_IP = 1, LOST = 2;
constexpr int64_t JOIN_LIMIT_US = 20 * 1000000LL; // つながるのを待つ時間
constexpr int64_t ROUND_US = 3 * 1000000LL; // 探し直すまでの間隔
// 同意が要るWi-Fiで、インターネットが使えるかを確かめる間隔。
// 同意しても、1時間ほどで切れるお店がある。
constexpr int64_t CHECK_US = 15 * 1000000LL;
constexpr int64_t CHECK_SOON_US = 3 * 1000000LL; // 同意を待っている間

struct Network {
  char name[33];
  char password[65];
  bool hidden; // 一覧に出ていなかった。名前を隠しているかもしれない
};
struct Request {
  enum { SEARCH, JOIN, JOIN_KNOWN, CANCEL } kind;
  Network network;
  unsigned number; // 何番目の頼みか。取り消した頼みの結果を、見分けるため
};

QueueHandle_t requests;
EventGroupHandle_t events;
std::atomic<bool> online{false}, manual{false}, resting{false};
std::atomic<bool> blocked{false}; // つながっているが、同意がまだ
std::atomic<bool> relay_wanted{false};
std::atomic<int> lost_reason{0};

std::mutex guard; // ここから下の6つは、画面の処理からも使われる
WifiState state = WifiState::SEARCHING;
char state_name[33];
JoinResult result = JoinResult::WAITING;
unsigned join_number = 0;
std::vector<WifiNearby> nearby;
bool searching = false;

void set_state(WifiState value, const char *name = "") {
  std::lock_guard lock(guard);
  state = value;
  strlcpy(state_name, name, sizeof(state_name));
}

// 直前の一覧に、この名前があったか。
bool visible(const char *name) {
  return std::any_of(nearby.begin(), nearby.end(), [&](const WifiNearby &n) {
    return !strcmp(n.name, name);
  });
}

// ── 覚えているWi-Fi ──
// 新しく使った順に並べて、本体の保存領域（NVS）に残す。
Network known[KNOWN_MAX];
size_t known_count = 0;

Network *find_known(const char *name) {
  const auto end = known + known_count;
  const auto found = std::find_if(
      known, end, [&](const Network &k) { return !strcmp(k.name, name); });
  return found == end ? nullptr : found;
}
// 先頭に加える。いっぱいなら、いちばん長く使っていないものを忘れる。
void remember(const Network &network) {
  Network added = network;
  added.hidden = !visible(added.name);
  if (known_count && !memcmp(known, &added, sizeof(added)))
    return;
  auto *place = find_known(added.name);
  if (!place)
    place = known + (known_count < KNOWN_MAX ? known_count++ : KNOWN_MAX - 1);
  std::move_backward(known, place, place + 1);
  known[0] = added;

  nvs_handle_t nvs;
  if (nvs_open("wifi", NVS_READWRITE, &nvs) != ESP_OK)
    return;
  nvs_set_blob(nvs, "known", known, known_count * sizeof(Network));
  nvs_commit(nvs);
  nvs_close(nvs);
}
void load_known() {
  nvs_handle_t nvs;
  if (nvs_open("wifi", NVS_READWRITE, &nvs) != ESP_OK)
    return;
  size_t bytes = sizeof(known);
  if (nvs_get_blob(nvs, "known", known, &bytes) == ESP_OK)
    known_count = bytes / sizeof(Network);

  // write.py で書いたWi-Fiも、新しいものなら加える。
  Network written{};
  strcpy(written.name, settings.wifi_name);
  strcpy(written.password, settings.wifi_password);
  const uint32_t crc = esp_rom_crc32_le(
      0, reinterpret_cast<const uint8_t *>(&written), sizeof(written));
  uint32_t last = 0;
  nvs_get_u32(nvs, "written", &last);
  if (*written.name && crc != last) {
    remember(written);
    nvs_set_u32(nvs, "written", crc);
    nvs_commit(nvs);
  }
  nvs_close(nvs);
}

// ── 同意が要るWi-Fi ──
esp_netif_t *station;
int64_t next_check = 0; // 次に、インターネットが使えるかを確かめる
bool relaying = false;  // 本体のWi-Fiを出している
bool watch = false;     // つながっている間も、確かめ続ける

// 覚えている名前の答えを捨てる。同意の前は、同意の画面の番地に差しかえられた
// 答えが届くことがある。残っていると、同意のあとも、そこへつなぎに行ってしまう。
void forget_names() {
  esp_netif_tcpip_exec(
      [](void *) {
        dns_clear_cache();
        return ESP_OK;
      },
      nullptr);
}
// インターネットが使えるかを確かめる。ふつうのWi-Fiでは、つないだときの1回だけ。
// 鍵のないWi-Fiと、1度でも同意が要ったWi-Fiでは、つながっている間も続ける。
void check_internet() {
  if (blocked)
    forget_names();
  const auto found = internet_check();
  if (online && found != Internet::UNKNOWN &&
      blocked != (found == Internet::CONSENT)) {
    blocked = !blocked;
    watch = true;
    ESP_LOGI(TAG, "%s (stack %u left)",
             blocked ? "Consent needed" : "Internet is open",
             unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    if (!blocked) {
      forget_names();
      clock_sync();
    }
    live_esp32_network_changed(!blocked);
  }
  next_check =
      watch ? esp_timer_get_time() + (relaying ? CHECK_SOON_US : CHECK_US)
            : INT64_MAX;
}
void update_relay() {
  const bool relay = relay_wanted && online;
  if (relay == relaying)
    return;
  relaying = relay;
  next_check = 0;
  if (relay)
    relay_start(station);
  else
    relay_stop();
}

// ── 探す、つなぐ ──
bool usable(wifi_auth_mode_t mode) {
  return mode == WIFI_AUTH_OPEN || mode == WIFI_AUTH_WPA2_PSK ||
         mode == WIFI_AUTH_WPA_WPA2_PSK || mode == WIFI_AUTH_WPA3_PSK ||
         mode == WIFI_AUTH_WPA2_WPA3_PSK;
}
// 近くのWi-Fiを、電波の強い順に並べる。同じ名前は1つにまとめる。
void search() {
  std::vector<wifi_ap_record_t> records(NEARBY_MAX);
  uint16_t count = NEARBY_MAX;
  auto error = esp_wifi_scan_start(nullptr, true);
  if (error == ESP_OK)
    error = esp_wifi_scan_get_ap_records(&count, records.data());
  if (error != ESP_OK) {
    ESP_LOGW(TAG, "Scan failed: %s", esp_err_to_name(error));
    esp_wifi_clear_ap_list();
    count = 0;
  }
  std::vector<WifiNearby> found;
  for (unsigned i = 0; i < count; ++i) {
    WifiNearby item{};
    memcpy(item.name, records[i].ssid, sizeof(item.name) - 1);
    if (!*item.name || !usable(records[i].authmode) ||
        std::any_of(found.begin(), found.end(), [&](const WifiNearby &n) {
          return !strcmp(n.name, item.name);
        }))
      continue;
    item.open = records[i].authmode == WIFI_AUTH_OPEN;
    item.saved = find_known(item.name) != nullptr;
    item.channel = records[i].primary;
    found.push_back(item);
  }
  ESP_LOGI(TAG, "Found %u networks", unsigned(found.size()));
  std::lock_guard lock(guard);
  nearby = std::move(found);
  searching = false;
}
JoinResult explain(int reason) {
  switch (reason) {
  case WIFI_REASON_NO_AP_FOUND:
  case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
  case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
  case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
    return JoinResult::NOT_FOUND;
  case WIFI_REASON_MIC_FAILURE:
  case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
  case WIFI_REASON_HANDSHAKE_TIMEOUT:
  case WIFI_REASON_AUTH_FAIL:
    return JoinResult::BAD_PASSWORD;
  case WIFI_REASON_ASSOC_TOOMANY:
    return JoinResult::FULL;
  default:
    return JoinResult::FAILED;
  }
}
// つながるか、だめだと分かるまで待つ。画面から次の頼みが来たら、すぐやめる。
// again を true にすると、最後につながったチャンネルから探す。
// ふつうは、一覧にあったチャンネルから探す。全部のチャンネルを探すと2.5秒かかる。
int last_channel = 0;
std::atomic<bool> full{false}; // 台数がいっぱいで、断られた
int channel_of(const char *name) {
  std::lock_guard lock(guard);
  for (const auto &item : nearby)
    if (!strcmp(item.name, name))
      return item.channel;
  return 0;
}
JoinResult join(const Network &network, bool again = false) {
  ESP_LOGI(TAG, "Joining \"%s\"", network.name);
  wifi_config_t config{};
  auto &sta = config.sta;
  memcpy(sta.ssid, network.name, strlen(network.name));
  memcpy(sta.password, network.password, strlen(network.password));
  sta.threshold.authmode =
      *network.password ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  sta.pmf_cfg.capable = true;
  sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
  sta.channel = again ? last_channel : channel_of(network.name);
  sta.scan_method = sta.channel ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN;
  sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

  auto outcome = JoinResult::FAILED;
  // スマートフォンのテザリングでは、はじめのうち返事が来ないことがある。
  // そのときは4回まで、ほかの理由なら2回まで試す。
  for (int attempt = 0; attempt < 4; ++attempt) {
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(100)); // 前の接続が切れた知らせを、先に受け取る
    xEventGroupClearBits(events, GOT_IP | LOST);
    blocked = false;
    next_check = 0;
    watch = !*network.password || (again && watch);
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK ||
        esp_wifi_connect() != ESP_OK)
      break;
    const int64_t limit = esp_timer_get_time() + JOIN_LIMIT_US;
    EventBits_t bits = 0;
    while (!bits && esp_timer_get_time() < limit &&
           !uxQueueMessagesWaiting(requests))
      bits = xEventGroupWaitBits(events, GOT_IP | LOST, false, false,
                                 pdMS_TO_TICKS(100));
    if (bits & GOT_IP) {
      wifi_ap_record_t record{};
      if (esp_wifi_sta_get_ap_info(&record) == ESP_OK)
        last_channel = record.primary;
      full = false;
      set_state(WifiState::ONLINE, network.name);
      return JoinResult::OK;
    }
    if (!(bits & LOST))
      break;
    ESP_LOGW(TAG, "Failed, reason=%d", int(lost_reason));
    if (outcome != JoinResult::BAD_PASSWORD)
      outcome = explain(lost_reason);
    if (outcome == JoinResult::NOT_FOUND ||
        (attempt && outcome != JoinResult::FAILED))
      break;
  }
  esp_wifi_disconnect();
  full = outcome == JoinResult::FULL;
  set_state(WifiState::OFFLINE);
  return outcome;
}

// 覚えているWi-Fiのうち、近くにあるものへ、新しく使った順につなぐ。
// 名前を隠しているかもしれないものは、一覧になくても直接つないでみる。
void join_known() {
  search();
  for (size_t i = 0; i < known_count; ++i) {
    if (visible(known[i].name))
      set_state(WifiState::JOINING, known[i].name);
    else if (!known[i].hidden)
      continue;
    if (join(known[i]) == JoinResult::OK) {
      remember(known[i]);
      return;
    }
    if (uxQueueMessagesWaiting(requests))
      return;
  }
  set_state(WifiState::OFFLINE);
}
void serve(Request &request) {
  auto &network = request.network;
  if (request.kind == Request::SEARCH)
    search();
  if (request.kind != Request::JOIN && request.kind != Request::JOIN_KNOWN)
    return;
  auto outcome = JoinResult::FAILED;
  if (request.kind == Request::JOIN_KNOWN)
    if (const auto *saved = find_known(network.name))
      network = *saved;
  outcome = join(network);
  if (outcome == JoinResult::OK) {
    remember(network);
    if (!*network.password) // 同意が要るかを確かめてから、画面に知らせる
      check_internet();
  }
  std::lock_guard lock(guard);
  if (request.number == join_number)
    result = outcome;
}

// Wi-Fiを動かすのは、この処理だけにする。
void run(void *) {
  int64_t next_round = 0;
  bool restart = false; // つなぎ直しを、すぐ始める
  bool lost = false;    // つながっていたのに、切れた
  for (;;) {
    Request request;
    const bool asked = xQueueReceive(requests, &request, pdMS_TO_TICKS(250));
    update_relay();
    if (asked) {
      serve(request);
      restart = true;
      continue;
    }
    if (online || manual || resting) {
      restart = true;
      lost = online;
      if (resting && next_check != INT64_MAX)
        next_check = 0; // 画面を点けたら、すぐに確かめる
      else if (online && esp_timer_get_time() >= next_check)
        check_internet();
      continue;
    }
    if (restart) {
      restart = false;
      next_round = 0;
      // まず、今までの相手へつなぎ直す。会話の途中でも、すぐ戻れば続けられる。
      set_state(WifiState::SEARCHING);
      if (lost && known_count && join(known[0], true) == JoinResult::OK)
        continue;
      set_state(WifiState::SEARCHING);
    }
    if (esp_timer_get_time() < next_round)
      continue;
    join_known();
    next_round = esp_timer_get_time() + ROUND_US;
  }
}
// お店のWi-Fiのまねを試すとき（shop.py）は、名前を調べる相手を替える。
// 相手が動いていなければ、もとのDNSサーバーが使われる。
void use_trial_dns() {
  esp_netif_dns_info_t trial{}, usual{};
  if (!*settings.trial_dns ||
      esp_netif_str_to_ip4(settings.trial_dns, &trial.ip.u_addr.ip4) != ESP_OK)
    return;
  esp_netif_get_dns_info(station, ESP_NETIF_DNS_MAIN, &usual);
  esp_netif_set_dns_info(station, ESP_NETIF_DNS_MAIN, &trial);
  esp_netif_set_dns_info(station, ESP_NETIF_DNS_BACKUP, &usual);
}
void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    use_trial_dns();
    online = true;
    clock_sync();
    live_esp32_network_changed(true);
    xEventGroupSetBits(events, GOT_IP);
    ESP_LOGI(TAG, "IP acquired");
  } else if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) ||
             (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP)) {
    online = false;
    live_esp32_network_changed(false);
    // IPアドレスが切れた知らせは、2分遅れて届く。接続の失敗とは分けて扱う。
    if (base == WIFI_EVENT) {
      lost_reason = static_cast<wifi_event_sta_disconnected_t *>(data)->reason;
      xEventGroupSetBits(events, LOST);
    }
  }
}
void ask(decltype(Request::kind) kind, const char *name = "",
         const char *password = "", unsigned number = 0) {
  Request request{kind, {}, number};
  strlcpy(request.network.name, name, sizeof(request.network.name));
  strlcpy(request.network.password, password, sizeof(request.network.password));
  xQueueSend(requests, &request, 0);
}
} // namespace

void wifi_init() {
  requests = xQueueCreate(8, sizeof(Request));
  events = xEventGroupCreate();
  load_known();
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  station = esp_netif_create_default_wifi_sta();
  const wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&config));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  // はじめの設定のままだと、日本でよく使われる12と13のチャンネルでは、
  // 相手の電波を待つだけになり、見つけにくい。
  if (esp_wifi_set_country_code("JP", true) != ESP_OK)
    ESP_LOGW(TAG, "Country code is not set");
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             on_event, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                             on_event, nullptr));
  ESP_ERROR_CHECK(esp_wifi_start());
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
  // 本体の保存領域に書くので、スタックは内蔵メモリに置く。
  ESP_ERROR_CHECK(xTaskCreatePinnedToCore(run, "wifi", 7168, nullptr, 2,
                                          nullptr, 1) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}
bool wifi_ready() { return online && !blocked; }
bool wifi_full() { return full; }
void wifi_rest(bool on) {
  resting = on;
  esp_wifi_set_ps(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
}
WifiState wifi_state(char (&name)[33]) {
  std::lock_guard lock(guard);
  strlcpy(name, state_name, sizeof(name));
  if (state == WifiState::ONLINE && !online)
    return WifiState::SEARCHING; // 切れた直後
  if (state == WifiState::ONLINE && blocked)
    return WifiState::CONSENT;
  return state;
}

void wifi_manual(bool on) { manual = on; }
void wifi_search() {
  {
    std::lock_guard lock(guard);
    searching = true;
  }
  ask(Request::SEARCH);
}
bool wifi_nearby(std::vector<WifiNearby> &list) {
  std::lock_guard lock(guard);
  if (searching)
    return false;
  list = nearby;
  return true;
}
void wifi_join(const char *name, const char *password) {
  unsigned number;
  {
    std::lock_guard lock(guard);
    result = JoinResult::WAITING;
    number = ++join_number;
  }
  ask(password ? Request::JOIN : Request::JOIN_KNOWN, name,
      password ? password : "", number);
}
JoinResult wifi_join_result() {
  std::lock_guard lock(guard);
  return result;
}
void wifi_cancel() { ask(Request::CANCEL); }
void wifi_relay(bool on) { relay_wanted = on; }
