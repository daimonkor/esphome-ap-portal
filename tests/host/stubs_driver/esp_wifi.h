#pragma once
// A pretend Wi-Fi driver with routers around it. It follows what the driver of ESP-IDF 5.5 does (read from the
// disassembly of libnet80211.a for the ESP32-S3), in the parts a channel lock touches:
//  * set_country: refused when the first channel is not in the table of the country code ("01": 1 to 11); equal to
//    the one that is set: nothing happens; else it is stored, in flash too unless esp_wifi_set_storage(RAM); when
//    the current channel is outside the new range, Wi-Fi stops and starts again on the first allowed one;
//  * with policy AUTO the station uses 1 to 14, else the range; the access point always the range;
//  * a connection attempt moves the access point to the channel of the network it has found, and there it stays;
//  * an access point on a channel outside the range is refused, and the open "ESP_XXXXXX" of the driver stays on air.
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "esp_err.h"

enum wifi_country_policy_t { WIFI_COUNTRY_POLICY_AUTO, WIFI_COUNTRY_POLICY_MANUAL };
enum wifi_storage_t { WIFI_STORAGE_FLASH, WIFI_STORAGE_RAM };
struct wifi_country_t {
  char cc[3];
  uint8_t schan, nchan;
  int8_t max_tx_power;
  wifi_country_policy_t policy;
};
struct wifi_ap_record_t {
  uint8_t primary;
};

struct Net {
  std::string ssid, pass;
  uint8_t ch;
  bool on;
  uint32_t dhcp_ms;
};
struct Flash {  // survives a restart
  bool has{false};
  wifi_country_t country{};
};
extern uint32_t fake_ms;

struct Driver {
  Flash *flash;
  std::vector<Net> *air;
  std::function<void(uint8_t)> on_lost;
  std::function<void()> on_ip;
  wifi_country_t country{{'0', '1', 0}, 1, 11, 20, WIFI_COUNTRY_POLICY_AUTO};
  bool to_flash{true};
  // access point
  bool ap{false}, ap_open{true};
  std::string ap_ssid{"ESP_XXXXXX"};
  uint8_t ap_cfg{1};
  uint32_t clients{0};
  // station
  enum State { IDLE, SCAN, TRY, ASSOC, IP } st{IDLE};
  uint8_t home{1};
  std::string ssid, pass;
  uint32_t until{0};
  int found{-1};
  // what a user would notice
  int thrown_off{0}, cut{0}, wide_scans{0};

  Driver(Flash *f, std::vector<Net> *a) : flash(f), air(a) {
    if (f->has)
      country = f->country;
  }
  static uint8_t last(const wifi_country_t &c) { return c.schan + c.nchan - 1; }
  bool ap_ok(uint8_t ch) const { return ch >= country.schan && ch <= last(country); }
  bool sta_ok(uint8_t ch) const { return country.policy == WIFI_COUNTRY_POLICY_AUTO ? ch >= 1 && ch <= 14 : ap_ok(ch); }

  esp_err_t set_country(const wifi_country_t &c) {
    if (c.nchan == 0 || c.schan < 1 || c.schan > 11 || c.schan + c.nchan > 15)
      return ESP_ERR_INVALID_ARG;
    if (c.schan == country.schan && c.nchan == country.nchan && c.policy == country.policy)
      return ESP_OK;
    country = c;
    if (to_flash)
      *flash = {true, c};
    if (!(ap ? ap_ok(home) : sta_ok(home)))
      restart();
    return ESP_OK;
  }
  void restart() {
    if (ap)
      thrown_off += clients, clients = 0, ap_cfg = country.schan;
    if (st != IDLE) {
      const uint8_t why = st == SCAN || st == TRY ? 36 : 8;
      cut++, st = IDLE, on_lost(why);
    }
    home = country.schan;
  }
  bool start_ap(const std::string &n, const std::string &p, uint8_t ch) {
    if (!ap)
      ap = true, home = st == IDLE || st == SCAN ? ap_cfg : home;
    if (!ap_ok(ch))
      return false;
    ap_ssid = n, ap_open = p.size() < 8, ap_cfg = ch;
    if (st == IDLE || st == SCAN)
      home = ch;
    return true;
  }
  void stop_ap() { ap = false, clients = 0; }
  void disconnect() {
    const State was = st;
    st = IDLE;
    if (was != IDLE)
      on_lost(was == SCAN || was == TRY ? 36 : 8);
  }
  esp_err_t connect(const std::string &s, const std::string &p) {
    if (st == SCAN || st == TRY)
      return ESP_ERR_WIFI_STATE;
    disconnect();
    ssid = s, pass = p, st = SCAN, found = -1;
    uint32_t ms = 0;
    int seen = 0;
    for (uint8_t ch = 1; ch <= 14 && found < 0; ch++) {
      if (!sta_ok(ch))
        continue;
      ms += ch <= 11 ? 120 : 360, seen++;
      for (size_t i = 0; i < air->size() && found < 0; i++)
        if ((*air)[i].on && (*air)[i].ch == ch && (*air)[i].ssid == s)
          found = int(i);
    }
    if (seen > 1 && ap)
      wide_scans++;
    until = fake_ms + ms;
    return ESP_OK;
  }
  void tick() {
    if ((st == ASSOC || st == IP) && !(*air)[found].on) {
      st = IDLE, on_lost(200);
      return;
    }
    if (st == IDLE || st == IP || int32_t(fake_ms - until) < 0)
      return;
    if (st == SCAN && found < 0) {
      st = IDLE, on_lost(201);
    } else if (st == SCAN) {
      st = TRY, home = (*air)[found].ch;
      until = fake_ms + ((*air)[found].pass == pass ? 400 : 3000);
    } else if (st == TRY && (*air)[found].pass != pass) {
      st = IDLE, on_lost(15);
    } else if (st == TRY) {
      st = ASSOC, until = fake_ms + (*air)[found].dhcp_ms;
    } else {
      st = IP, on_ip();
    }
  }
};
extern Driver *driver;

inline esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *r) {
  if (driver->st != Driver::ASSOC && driver->st != Driver::IP)
    return ESP_FAIL;
  return r->primary = driver->home, ESP_OK;
}
inline esp_err_t esp_wifi_get_country(wifi_country_t *c) { return *c = driver->country, ESP_OK; }
inline esp_err_t esp_wifi_set_country(const wifi_country_t *c) { return driver->set_country(*c); }
inline esp_err_t esp_wifi_set_storage(wifi_storage_t s) { return driver->to_flash = s == WIFI_STORAGE_FLASH, ESP_OK; }
