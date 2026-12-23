#pragma once
// The few Wi-Fi driver calls ap_portal_radio.h needs, with a pretend radio behind them.
#include <cstdint>
#include "esp_err.h"
enum wifi_country_policy_t { WIFI_COUNTRY_POLICY_AUTO, WIFI_COUNTRY_POLICY_MANUAL };
struct wifi_country_t {
  char cc[3];
  uint8_t schan, nchan;
  int8_t max_tx_power;
  wifi_country_policy_t policy;
};
struct wifi_ap_record_t {
  uint8_t primary;
};
enum wifi_storage_t { WIFI_STORAGE_FLASH, WIFI_STORAGE_RAM };
enum { WIFI_REASON_ASSOC_LEAVE = 8 };
struct FakeRadio {
  bool associated{false};
  uint8_t router_channel{6};
  wifi_country_t country{{'0', '1', 0}, 1, 11, 20, WIFI_COUNTRY_POLICY_AUTO};
  wifi_storage_t storage{WIFI_STORAGE_FLASH};  // what Arduino starts with
  wifi_country_t flash{country};               // what a restart would find
  int country_calls{0}, info_calls{0};
};
extern FakeRadio radio;
inline esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *r) {
  radio.info_calls++;
  if (!radio.associated)
    return ESP_FAIL;
  r->primary = radio.router_channel;
  return ESP_OK;
}
inline esp_err_t esp_wifi_get_country(wifi_country_t *c) { return *c = radio.country, ESP_OK; }
inline esp_err_t esp_wifi_set_storage(wifi_storage_t s) { return radio.storage = s, ESP_OK; }
// As the driver of ESP-IDF 5.5: the setting "01" knows the channels 1 to 11 only, and a new setting goes to the flash.
inline esp_err_t esp_wifi_set_country(const wifi_country_t *c) {
  if (c->schan < 1 || c->schan + c->nchan > 12)
    return ESP_ERR_INVALID_ARG;
  radio.country = *c;
  radio.country_calls++;
  if (radio.storage == WIFI_STORAGE_FLASH)
    radio.flash = *c;
  return ESP_OK;
}
