// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Consent.hpp"
#include "dhcpserver/dhcpserver.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
constexpr const char *TAG = "Consent";
// ふつうは、中身のない返事（204）が返るページ。Androidも、同じように使う。
// 暗号化していないので、同意が要るWi-Fiでは、同意の画面に回される。
constexpr const char *CHECK_URL =
    "http://connectivitycheck.gstatic.com/generate_204";
constexpr esp_ip4_addr_t MASK{ESP_IP4TOADDR(255, 255, 255, 0)};
constexpr esp_ip4_addr_t PLACES[] = {{ESP_IP4TOADDR(192, 168, 4, 1)},
                                     {ESP_IP4TOADDR(172, 29, 4, 1)},
                                     {ESP_IP4TOADDR(10, 87, 4, 1)}};

esp_netif_t *phone = nullptr; // スマートフォンがつながる側
// 名前とパスワードは、電源を入れるたびに変える。同じ日の2回目の同意では、
// スマートフォンが覚えているので、QRコードを読み直さなくてもつながる。
char name[33], password[13];
std::atomic<bool> ready{false}, used{false};

void on_event(void *, esp_event_base_t base, int32_t id, void *) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
    const auto error = esp_netif_napt_enable(phone);
    ready = error == ESP_OK;
    if (error != ESP_OK)
      ESP_LOGE(TAG, "Cannot relay: %s", esp_err_to_name(error));
  } else if (base == IP_EVENT) {
    used = true;
    ESP_LOGI(TAG, "Phone joined");
  } else {
    used = false;
    ESP_LOGI(TAG, "Phone left");
  }
}
void prepare() {
  phone = esp_netif_create_default_wifi_ap();
  // 本体のWi-Fiを出す準備は、先に登録された処理がする。この順番は変えない。
  esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_START, on_event,
                             nullptr);
  esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED,
                             on_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, on_event,
                             nullptr);
  constexpr char LETTERS[] = "abcdefghjkmnpqrstuvwxyz23456789";
  snprintf(name, sizeof(name), "oshaberi-%04u", unsigned(esp_random() % 10000));
  for (size_t i = 0; i + 1 < sizeof(password); ++i)
    password[i] = LETTERS[esp_random() % (sizeof(LETTERS) - 1)];
}
} // namespace

Internet internet_check() {
  esp_http_client_config_t config{};
  config.url = CHECK_URL;
  config.timeout_ms = 4000;
  config.disable_auto_redirect = true;
  auto *client = esp_http_client_init(&config);
  if (!client)
    return Internet::UNKNOWN;
  int status = 0;
  if (esp_http_client_open(client, 0) == ESP_OK &&
      esp_http_client_fetch_headers(client) >= 0)
    status = esp_http_client_get_status_code(client);
  esp_http_client_cleanup(client);
  // 400番台と500番台は、確認用のページの側の不調かもしれないので、決めつけない。
  return status == 204                                   ? Internet::OPEN
         : (status >= 200 && status < 400) || status == 511 ? Internet::CONSENT
                                                            : Internet::UNKNOWN;
}

esp_ip4_addr_t relay_address(const esp_netif_ip_info_t &shop,
                             esp_ip4_addr_t dns) {
  // 番地の範囲が広いほうに合わせて比べる。
  const uint32_t wide = shop.netmask.addr & MASK.addr;
  for (const auto &place : PLACES)
    if ((place.addr ^ shop.ip.addr) & wide &&
        (place.addr ^ dns.addr) & MASK.addr)
      return place;
  return PLACES[0];
}
void relay_start(esp_netif_t *shop) {
  if (!phone)
    prepare();
  esp_netif_ip_info_t there{}, here{};
  esp_netif_dns_info_t dns{};
  esp_netif_get_ip_info(shop, &there);
  esp_netif_get_dns_info(shop, ESP_NETIF_DNS_MAIN, &dns);
  here.ip = here.gw = relay_address(there, dns.ip.u_addr.ip4);
  here.netmask = MASK;

  // スマートフォンにも、shop のDNSサーバーを使わせる。同意の画面に回すために、
  // 名前を調べる通信の答えを差しかえるWi-Fiがある。
  dhcps_offer_t offer = OFFER_DNS;
  esp_netif_dhcps_stop(phone);
  esp_netif_set_ip_info(phone, &here);
  esp_netif_dhcps_option(phone, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                         &offer, sizeof(offer));
  esp_netif_set_dns_info(phone, ESP_NETIF_DNS_MAIN, &dns);
  esp_netif_dhcps_start(phone);

  wifi_config_t config{};
  auto &ap = config.ap;
  ap.ssid_len = strlen(name);
  memcpy(ap.ssid, name, ap.ssid_len);
  strcpy(reinterpret_cast<char *>(ap.password), password);
  ap.authmode = WIFI_AUTH_WPA2_PSK;
  ap.max_connection = 1; // 使う人のスマートフォンだけ
  ap.pmf_cfg.capable = true;
  // 1台のアンテナで両方につなぐので、チャンネルは shop と同じにする。
  wifi_ap_record_t record{};
  if (esp_wifi_sta_get_ap_info(&record) == ESP_OK)
    ap.channel = record.primary;
  auto error = esp_wifi_set_mode(WIFI_MODE_APSTA);
  if (error == ESP_OK)
    error = esp_wifi_set_config(WIFI_IF_AP, &config);
  if (error != ESP_OK) {
    ESP_LOGE(TAG, "Cannot start: %s", esp_err_to_name(error));
    return relay_stop();
  }
  // 電波が届かなくなったスマートフォンの場所を、早めに空ける。
  esp_wifi_set_inactive_time(WIFI_IF_AP, 30);
  ESP_LOGI(TAG, "Relay started (memory %u left)",
           unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
}
void relay_stop() {
  ready = used = false;
  esp_netif_napt_disable(phone);
  esp_wifi_set_mode(WIFI_MODE_STA);
  ESP_LOGI(TAG, "Relay stopped");
}
std::string relay_code() {
  return ready ? std::string("WIFI:T:WPA;S:") + name + ";P:" + password + ";;"
               : "";
}
bool relay_used() { return used; }
