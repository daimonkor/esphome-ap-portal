#pragma once
// ap_portal for Arduino (esp32 core 3.x): the device's own access point next to the router connection.
// The decisions and the radio calls are the same files the ESPHome component uses
// (components/ap_portal/ap_portal_core.h, ap_portal_radio.h). The sketch keeps its own pages, its own
// storage and its own WiFi.begin() / WiFi.softAP(); this class tells it when, and why something failed.
//
//   ApPortal portal;                          // access point 30 s after the router is gone, off 60 s after the last client
//   setup():  portal.begin();  WiFi.begin(ssid, password);  portal.attempt();
//   loop():   ApPortal::Todo t = portal.loop(WiFi.isConnected(), apOn ? WiFi.softAPgetStationNum() : 0);
//             if (t.ap != apOn) { apOn = t.ap; apOn ? startAp(portal.channel()) : stopAp(); }
//             if (t.connect) WiFi.begin(ssid, password);
//             if (t.reboot) ESP.restart();
//
// The driver's settings move from flash to RAM with the first channel lock (ap_portal_radio.h): the sketch stores
// the network by itself. The whole sketch: examples/ArduinoAccessPoint.

#include <Arduino.h>
#include <WiFi.h>

#include <atomic>

#include "../components/ap_portal/ap_portal_core.h"
#include "../components/ap_portal/ap_portal_radio.h"

class ApPortal {
 public:
  struct Todo {
    bool ap;       // the access point should be up now
    bool connect;  // now is the time for WiFi.begin()
    bool reboot;   // no router for the whole timeout, and nobody is on the access point
  };

  static constexpr uint32_t RETRY_MS = 15000;          // a new attempt this often
  static constexpr uint32_t RETRY_CLIENT_MS = 120000;  // with somebody on the access point and no channel lock: an attempt costs them the connection
  static constexpr uint32_t RETRY_SWITCH_MS = 300;     // another network is tried and has said no: again this soon
  static constexpr uint32_t CHANNEL_EVERY_MS = 1000;   // the router's channel is asked this often

  // after_ms: the access point comes up after this long without the router; idle_ms: it goes away after this long
  // with the router and without a client; reboot_ms: restart after this long without the router, 0 = never.
  explicit ApPortal(uint32_t after_ms = 30000, uint32_t idle_ms = 60000, uint32_t reboot_ms = 0)
      : ap_(after_ms, idle_ms), reboot_(reboot_ms) {}

  // Once, before the first WiFi.begin(). From here on the attempts are ours; the Arduino core only repeats the very
  // first one by itself.
  void begin() {
    WiFi.setAutoReconnect(false);
    WiFi.onEvent([this](arduino_event_id_t, arduino_event_info_t i) { this->lost_(i.wifi_sta_disconnected.reason); },
                 ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    WiFi.onEvent(
        [this](arduino_event_id_t, arduino_event_info_t) {
          this->tried_();
          this->fresh_ = true;
        },
        ARDUINO_EVENT_WIFI_STA_GOT_IP);
  }

  // Every loop. router: connected to it; clients: how many are on the access point; armed: the device has a router
  // network and has been on it, only then it may restart for it.
  Todo loop(bool router, uint32_t clients, bool armed = true) {
    const uint32_t now = millis();
    if (router || clients == 0)
      this->guest_ = false;
    // Being on the router is enough, some give the address only seconds later. While another network is tried the
    // channel stays the one of the network to go back to.
    if ((router && this->channel_ == 0) || (!this->switching_ && ap_portal_core::elapsed(now, this->asked_, CHANNEL_EVERY_MS))) {
      this->asked_ = now;
      const uint8_t c = ap_portal_core::router_channel();
      if (c != 0)
        this->channel_ = c;
    }
    Todo t{};
    t.ap = this->ap_.update(router, clients, now);
    t.reboot = this->reboot_.update(router, clients, now, armed);
    const bool due = this->quiet_(router, t.ap, clients, now);
    if (router || this->scanning_)
      return t;
    if (this->switching_) {
      // Refused: again at once, three times. After that at the usual pace, every search takes the access point away.
      const uint32_t n = this->failures_;
      const bool refused = n != this->seen_ && n < ap_portal_core::SWITCH_HOPELESS_FAILS &&
                           ap_portal_core::elapsed(now, this->lost_at_, RETRY_SWITCH_MS);
      t.connect = refused || ap_portal_core::elapsed(now, this->try_, RETRY_MS);
    } else {
      const bool rare = clients > 0 && !this->locked();
      t.connect = due || ap_portal_core::elapsed(now, this->try_, rare ? RETRY_CLIENT_MS : RETRY_MS);
    }
    if (t.connect)
      this->attempt();
    return t;
  }

  // The sketch has called WiFi.begin() by itself (at the start, for another network).
  void attempt() {
    this->try_ = millis();
    this->seen_ = this->failures_.load();
  }

  // true: another router network is about to be tried. It may be on another channel, so the radio is free from now
  // on. Then: WiFi.disconnect(), WiFi.begin(the new one), attempt(). Todo::connect asks for the next attempts, with
  // the new network. switched() says that it worked, hopeless() that it will not; neither may ever come, so give up
  // after some time as well (a camera takes 45 s). false: the switch is over, either way; back to the old network it
  // goes on with WiFi.disconnect(), WiFi.begin(the old one), attempt(): the driver takes no other network while an
  // attempt is running. The reasons are forgotten both times: they belong to one network, so read error() before.
  void switching(bool on) {
    this->switching_ = on;
    this->guest_ = true;
    if (on) {
      this->unlock_();
      this->fresh_ = false;
    }
    this->tried_();
    this->seen_ = 0;
  }
  // A new connection since switching(true). WiFi.isConnected() alone may still mean the old one.
  bool switched() const { return this->fresh_; }

  // true: a search for networks is about to start, false: it is over. A locked radio finds only the networks on its
  // own channel, so the radio is free from now on, and no attempt cuts into the search. An attempt that is running
  // makes the driver refuse the search: without the router call WiFi.disconnect() in between. The next attempt
  // comes right after the search.
  void scanning(bool on) {
    if (this->scanning_ && !on)
      this->try_ = millis() - RETRY_CLIENT_MS;
    this->scanning_ = on;
    if (on)
      this->unlock_();
  }

  // The sketch has raised the access point by itself: there is no router network yet, or somebody asked for it. It
  // then goes away by the same rule, after the router is connected and nobody needs it.
  void raised() { this->ap_.raise(); }

  // Why the router did not take the device: "wrong_password", "not_found", "failed" or "".
  const char *error() const { return ap_portal_core::sta_error_kind(this->answer_ & 0xFF); }
  // The same clear answer several times in a row: this network is not going to work.
  bool hopeless() const {
    const uint16_t a = this->answer_;
    return ap_portal_core::switch_hopeless(a >> 8, a & 0xFF);
  }
  // How many attempts have failed since the last connection or switch.
  uint32_t failures() const { return this->failures_; }

  // For WiFi.softAP(): the router's last channel, or 1 where an access point must not run (12 and 13 by default).
  uint8_t channel() const {
    return this->channel_ != 0 && ap_portal_core::channel_allowed(this->channel_) ? this->channel_ : 1;
  }
  bool locked() const { return this->radio_.held(); }

 protected:
  void tried_() {
    this->answer_ = 0;
    this->failures_ = 0;
  }

  void lost_(uint8_t reason) {  // on the task of the Wi-Fi events
    if (ap_portal_core::own_leave(reason))
      return;
    const uint16_t a = this->answer_;
    this->answer_ = ap_portal_core::switch_streak(a & 0xFF, a >> 8, reason) << 8 | reason;
    this->lost_at_ = millis();
    this->failures_++;
  }

  void unlock_() {
    if (this->lock_.update(false, 0, millis()) == ap_portal_core::ChannelLock::Action::RELEASE)
      this->radio_.release();
  }

  // Locks the radio to the access point's channel while there is no router and somebody is on the access point; with
  // nobody there every attempt searches all channels, so a router that is back on another one is found at once.
  // Returns true when an attempt is due: such a search has just begun, or the lock has just come.
  // If the attempts to another network have left the access point on that one's channel, the driver starts Wi-Fi
  // anew for the lock: this ends an attempt that is running, and it throws everybody off the access point. So the
  // lock does not come for those who are there to see how the switch has ended.
  bool quiet_(bool router, bool ap, uint32_t clients, uint32_t now) {
    using ap_portal_core::ChannelLock;
    const bool quiet = ap_portal_core::quiet_wanted({router, ap, true}) && clients > 0 && !this->guest_ &&
                       !this->switching_ && !this->scanning_;
    switch (this->lock_.update(ap_portal_core::lock_wanted(quiet, this->channel_), this->channel_, now)) {
      case ChannelLock::Action::LOCK:
        // Not lock_.channel(): in the search the device may have joined the router on a new channel and still be
        // waiting for its address. The access point is there too, a lock to the old one would cut both.
        this->radio_.apply(this->channel_);
        return ap_portal_core::router_channel() == 0;
      case ChannelLock::Action::RELEASE: {
        const bool held = this->radio_.held();
        this->radio_.release();
        return quiet && held;
      }
      default:
        return false;
    }
  }

  ap_portal_core::FallbackAp ap_;
  ap_portal_core::RebootTimer reboot_;
  ap_portal_core::ChannelLock lock_;
  ap_portal_core::RadioLock radio_;
  uint8_t channel_{0};
  uint32_t asked_{0}, try_{0}, seen_{0};
  bool switching_{false}, scanning_{false};
  bool guest_{false};  // somebody has been on the access point since the last switch
  std::atomic<bool> fresh_{false};
  std::atomic<uint16_t> answer_{0};  // how many times in a row (high byte) the router has given this reason (low byte)
  std::atomic<uint32_t> failures_{0}, lost_at_{0};
};
