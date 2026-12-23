#pragma once
// ap_portal radio: what quiet mode does with the Wi-Fi driver. Only ESP-IDF calls, no ESPHome and no Arduino:
// the ESPHome component (ap_portal.cpp) and the Arduino layer (src/ApPortal.h) use the same code.

#include <cstdint>

#include <esp_err.h>
#include <esp_wifi.h>

namespace ap_portal_core {

// The router's channel, 0 without an association. Asked from the association itself: the radio's current
// channel means nothing while scans and connect attempts run.
inline uint8_t router_channel() {
  wifi_ap_record_t info{};
  return esp_wifi_sta_get_ap_info(&info) == ESP_OK ? info.primary : 0;
}

// May the access point run on this channel? A router on 12 or 13 is found and used, but without a connection to
// it the default country setting ends at 11, and there the driver refuses an access point as well as a lock.
inline bool channel_allowed(uint8_t channel) {
  wifi_country_t c{};
  return esp_wifi_get_country(&c) == ESP_OK && channel >= c.schan && channel < c.schan + c.nchan;
}

// Connect attempts probe every channel the country setting allows. With one channel allowed they stay on the
// access point's channel and its clients keep their packets. release() puts the original setting back.
class RadioLock {
 public:
  esp_err_t apply(uint8_t channel) {
    if (!this->saved_) {
      const esp_err_t e = esp_wifi_get_country(&this->orig_);
      if (e != ESP_OK)
        return e;
      this->saved_ = true;
    }
    wifi_country_t c = this->orig_;
    c.schan = channel;
    c.nchan = 1;
    c.policy = WIFI_COUNTRY_POLICY_MANUAL;
    // Arduino keeps the driver's settings in flash. A lock in there would survive a restart, and the device would
    // never again look for the router on another channel.
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    const esp_err_t e = esp_wifi_set_country(&c);
    this->held_ = e == ESP_OK;
    return e;
  }

  esp_err_t release() {
    this->held_ = false;
    return this->saved_ ? esp_wifi_set_country(&this->orig_) : ESP_OK;
  }
  bool used() const { return this->saved_; }  // was there ever a lock
  bool held() const { return this->held_; }   // is there one now; the driver may have refused it

 protected:
  wifi_country_t orig_{};
  bool saved_{false};
  bool held_{false};
};

}  // namespace ap_portal_core
