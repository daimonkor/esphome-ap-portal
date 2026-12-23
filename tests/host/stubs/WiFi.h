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
  bool auto_reconnect{true};
  void setAutoReconnect(bool on) { auto_reconnect = on; }
  std::map<arduino_event_id_t, std::function<void(arduino_event_id_t, arduino_event_info_t)>> on;
  void onEvent(std::function<void(arduino_event_id_t, arduino_event_info_t)> f, arduino_event_id_t id) { on[id] = f; }
  void lost(uint8_t reason) { on[ARDUINO_EVENT_WIFI_STA_DISCONNECTED](ARDUINO_EVENT_WIFI_STA_DISCONNECTED, {{reason}}); }
  void got_ip() { on[ARDUINO_EVENT_WIFI_STA_GOT_IP](ARDUINO_EVENT_WIFI_STA_GOT_IP, {{0}}); }
};
extern FakeWiFi WiFi;
