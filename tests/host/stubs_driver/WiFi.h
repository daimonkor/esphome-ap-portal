#pragma once
#include <functional>
#include <map>

#include "esp_wifi.h"

enum arduino_event_id_t { ARDUINO_EVENT_WIFI_STA_DISCONNECTED, ARDUINO_EVENT_WIFI_STA_GOT_IP };
struct arduino_event_info_t {
  struct {
    uint8_t reason;
  } wifi_sta_disconnected;
};
struct FakeWiFi {
  std::map<arduino_event_id_t, std::function<void(arduino_event_id_t, arduino_event_info_t)>> on;
  void setAutoReconnect(bool) {}
  void onEvent(std::function<void(arduino_event_id_t, arduino_event_info_t)> f, arduino_event_id_t id) { on[id] = f; }
  void lost(uint8_t r) { on[ARDUINO_EVENT_WIFI_STA_DISCONNECTED](ARDUINO_EVENT_WIFI_STA_DISCONNECTED, {{r}}); }
  void got_ip() { on[ARDUINO_EVENT_WIFI_STA_GOT_IP](ARDUINO_EVENT_WIFI_STA_GOT_IP, {{0}}); }
  bool isConnected() { return driver->st == Driver::IP; }
  void begin(const std::string &s, const std::string &p) { driver->connect(s, p); }
  void disconnect() { driver->disconnect(); }
  bool softAP(const std::string &n, const std::string &p, int ch = 1) { return driver->start_ap(n, p, ch); }
  void softAPdisconnect() { driver->stop_ap(); }
  uint32_t softAPgetStationNum() { return driver->clients; }
};
extern FakeWiFi WiFi;
