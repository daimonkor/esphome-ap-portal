// The sketch of the README on a pretend Wi-Fi driver (stubs_driver/): what its user sees in an outage.
#include <algorithm>
#include <cstdio>

#include "../../src/ApPortal.h"

uint32_t fake_ms = 0;
Driver *driver = nullptr;
FakeWiFi WiFi;

static int failed = 0, passed = 0;
#define CHECK(x) \
  do { \
    if (x) { \
      passed++; \
    } else { \
      failed++; \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); \
    } \
  } while (0)

static const std::string HOME = "home", HOME_PW = "home-password", OTHER = "other", OTHER_PW = "other-password";
static const uint32_t FOR_EVER = 30 * 60000;

// One power-on.
struct Boot {
  Driver d;
  ApPortal portal;
  std::string ssid{HOME}, password{HOME_PW};
  bool apOn{false}, restarted{false}, no_channel;

  Boot(Flash &flash, std::vector<Net> &air, uint32_t reboot_ms = 0, bool no_channel = false)
      : d(&flash, &air), portal(30000, 60000, reboot_ms), no_channel(no_channel) {
    fake_ms = 0;
    driver = &d;
    d.on_lost = [](uint8_t r) { WiFi.lost(r); };
    d.on_ip = [] { WiFi.got_ip(); };
    portal.begin();
    WiFi.begin(ssid, password);
    portal.attempt();
  }
  void loop() {
    const ApPortal::Todo t = portal.loop(WiFi.isConnected(), apOn ? WiFi.softAPgetStationNum() : 0);
    if (t.ap != apOn) {
      apOn = t.ap;
      if (!apOn)
        WiFi.softAPdisconnect();
      else if (no_channel)
        WiFi.softAP("My-Device", "device1234");
      else
        WiFi.softAP("My-Device", "device1234", portal.channel());
    }
    if (t.connect)
      WiFi.begin(ssid, password);
    if (t.reboot)
      restarted = true;
  }
  void run(uint32_t ms) {
    for (uint32_t i = 0; i < ms && !restarted; i += 10)
      fake_ms += 10, d.tick(), loop();
  }
  uint32_t until_router(uint32_t max) {  // how long it takes
    const uint32_t t0 = fake_ms;
    while (!WiFi.isConnected() && fake_ms - t0 < max)
      run(10);
    return fake_ms - t0;
  }
  void try_network(const std::string &s, const std::string &p) {
    ssid = s, password = p;
    portal.switching(true);
    WiFi.disconnect();
    WiFi.begin(ssid, password);
    portal.attempt();
  }
  void go_back() {
    portal.switching(false);
    ssid = HOME, password = HOME_PW;
    WiFi.disconnect();
    WiFi.begin(ssid, password);
    portal.attempt();
  }
  bool right_access_point() const { return d.ap && d.ap_ssid == "My-Device" && !d.ap_open; }
};

static std::vector<Net> home(uint8_t channel = 6) { return {{HOME, HOME_PW, channel, true, 1500}}; }

// The router comes back on another channel, and the device has been restarted in the outage.
static void restart_in_an_outage() {
  for (bool plug : {false, true}) {
    Flash flash;
    auto air = home();
    {
      Boot b(flash, air, plug ? 0 : 15 * 60000);
      b.run(10000);
      CHECK(WiFi.isConnected() && b.portal.channel() == 6);
      air[0].on = false;
      b.run(40000);
      b.d.clients = 1;
      b.run(20000);
      CHECK(b.portal.locked());
      if (!plug)
        b.d.clients = 0, b.run(20 * 60000);
      CHECK(b.restarted == !plug);
    }
    air[0].on = true, air[0].ch = 11;
    Boot b(flash, air);
    CHECK(b.until_router(FOR_EVER) < 10000);
  }
}

static void router_on_another_channel() {  // nobody is on the access point: found at the next attempt
  uint32_t worst = 0;
  for (uint32_t back = 35000; back < 35000 + 120000; back += 1000) {
    Flash flash;
    auto air = home();
    Boot b(flash, air);
    b.run(10000);
    air[0].on = false;
    b.run(back);
    air[0].on = true, air[0].ch = 11;
    worst = std::max(worst, b.until_router(FOR_EVER));
  }
  CHECK(worst < 20000);
}

static void router_on_channel_12_13(uint8_t channel) {  // no access point is allowed there without the router
  Flash flash;
  auto air = home(channel);
  Boot b(flash, air);
  b.run(15000);
  CHECK(WiFi.isConnected());
  air[0].on = false;
  b.run(35000);
  CHECK(b.right_access_point() && b.d.home == 1 && !b.portal.locked());
  b.d.clients = 1;
  b.d.wide_scans = 0;
  b.run(10 * 60000);
  CHECK(b.d.clients == 1 && b.d.wide_scans >= 4 && b.d.wide_scans <= 6);  // each costs the phone its connection
  air[0].on = true;
  CHECK(b.until_router(FOR_EVER) < 130000);
}

static void own_channel() {  // the author has forgotten portal.channel()
  Flash flash;
  auto air = home();
  Boot b(flash, air, 0, true);
  b.run(10000);
  air[0].on = false;
  b.run(35000);
  CHECK(b.right_access_point());
  b.d.clients = 1;  // the lock moves the access point to the right channel: the phone joins it twice
  b.run(1000);
  b.d.clients = 1;
  b.run(60000);
  CHECK(b.right_access_point() && b.portal.locked() && b.d.home == 6 && b.d.clients == 1);
}

static void phone_enters_a_wrong_password() {  // for a network on another channel, while the router is off
  Flash flash;
  auto air = home();
  air.push_back({OTHER, OTHER_PW, 11, true, 1500});
  Boot b(flash, air);
  b.run(10000);
  air[0].on = false;
  b.run(40000);
  b.d.clients = 1;
  b.run(10000);
  CHECK(b.portal.locked() && b.d.home == 6);
  b.try_network(OTHER, "a wrong one");
  const uint32_t t0 = fake_ms;
  while (!b.portal.hopeless() && fake_ms - t0 < 60000)
    b.run(10);
  CHECK(fake_ms - t0 < 15000 && !std::strcmp(b.portal.error(), "wrong_password"));
  b.go_back();
  b.run(60000);
  CHECK(b.d.clients == 1 && b.d.thrown_off == 0);  // the phone is still there and reads why
  b.d.clients = 0;                                 // it leaves
  b.run(1000);
  b.d.clients = 1;  // the next one: back to the quiet mode, on the channel of the old router
  b.run(1000);
  b.d.clients = 1;
  b.run(60000);
  CHECK(b.portal.locked() && b.d.home == 6 && b.right_access_point() && b.d.clients == 1);
}

static void network_without_an_address() {  // the other network takes the device, but gives no address
  Flash flash;
  auto air = home();
  air.push_back({OTHER, OTHER_PW, 11, true, 100000000});
  Boot b(flash, air);
  b.run(20000);
  b.try_network(OTHER, OTHER_PW);
  b.run(45000);
  CHECK(!b.portal.switched() && !b.portal.hopeless() && b.apOn);
  b.go_back();
  CHECK(b.until_router(FOR_EVER) < 6000);
}

static void slow_router() {  // it gives the address some seconds after its Wi-Fi: the lock must not cut that
  for (uint32_t dhcp_ms : {2000u, 8000u}) {
    int cut = 0;
    for (uint32_t back = 40000; back < 40000 + 200000; back += 1000) {
      Flash flash;
      auto air = home();
      Boot b(flash, air);
      b.run(10000);
      air[0].on = false;
      b.run(back);
      air[0].on = true, air[0].ch = 11, air[0].dhcp_ms = dhcp_ms;
      b.d.cut = 0;
      b.d.clients = 1;
      b.until_router(FOR_EVER);
      cut += b.d.cut != 0;
    }
    CHECK(cut == 0);
  }
}

static void asked_for_again() {  // raised() while the access point is about to go away
  Flash flash;
  auto air = home();
  Boot b(flash, air);
  b.run(10000);
  air[0].on = false;
  b.run(35000);
  air[0].on = true;
  b.until_router(60000);
  b.run(55000);
  CHECK(b.apOn);
  b.portal.raised();
  b.run(59000);
  CHECK(b.apOn);
  b.run(2000);
  CHECK(!b.apOn);
}

static void first_setup_with_a_typing_error() {  // no network to go back to: the access point must stay usable
  Flash flash;
  std::vector<Net> air;
  Boot b(flash, air);
  b.run(35000);
  b.d.clients = 1;
  b.try_network("hmoe", HOME_PW);
  b.d.wide_scans = 0;
  b.run(15000);
  CHECK(b.portal.hopeless() && !std::strcmp(b.portal.error(), "not_found"));
  b.run(30000);
  CHECK(b.d.wide_scans <= 6);
}

static void search_right_after_a_switch() {  // it cuts the attempt to the old network, the next one must not wait
  Flash flash;
  auto air = home();
  Boot b(flash, air);
  b.run(10000);
  b.try_network("hmoe", HOME_PW);
  b.run(40000);
  b.d.clients = 1;
  b.go_back();
  b.run(50);
  b.portal.scanning(true);
  WiFi.disconnect();
  b.run(3000);
  CHECK(!WiFi.isConnected());
  b.portal.scanning(false);
  CHECK(b.until_router(FOR_EVER) < 4000);
}

static void weak_signal() {  // no answer to the login three times: that is not "wrong password"
  Flash flash;
  std::vector<Net> air;
  Boot b(flash, air);
  b.try_network(OTHER, OTHER_PW);
  for (int i = 0; i < 3; i++)
    b.d.st = Driver::IDLE, WiFi.lost(2);
  CHECK(!b.portal.hopeless() && !std::strcmp(b.portal.error(), "failed"));
}

static void failed_switch_in_an_outage() {  // the other network takes the device and gives no address: then back to the old channel
  Flash flash;
  auto air = home();
  air.push_back({OTHER, OTHER_PW, 11, true, 100000000});
  Boot b(flash, air);
  b.run(10000);
  air[0].on = false;
  b.run(40000);
  b.d.clients = 1;
  b.run(1000);
  b.try_network(OTHER, OTHER_PW);
  b.run(20000);
  b.go_back();
  b.d.clients = 0;  // the phone leaves
  b.run(1000);
  b.d.clients = 1;  // the next one: quiet mode, on the channel of the old router
  b.run(1000);
  b.d.clients = 1;
  b.run(1000);
  CHECK(b.portal.locked() && b.d.home == 6 && b.portal.channel() == 6);
  air[0].on = true;
  CHECK(b.until_router(FOR_EVER) < 20000);
}

static void phone_joins_again_while_the_other_network_is_tried() {
  Flash flash;
  auto air = home();
  air.push_back({OTHER, OTHER_PW, 11, true, 8000});
  Boot b(flash, air);
  b.run(10000);
  air[0].on = false;
  b.run(40000);
  b.d.clients = 1;
  b.run(1000);
  b.try_network(OTHER, OTHER_PW);
  b.d.cut = 0;
  b.run(3000);      // the access point is on channel 11 now
  b.d.clients = 0;  // the phone has lost it...
  b.run(1000);
  b.d.clients = 1;  // ...and joins it again
  CHECK(b.until_router(60000) < 10000 && b.d.cut == 0 && b.portal.switched());
}

static void quiet_means_quiet() {  // under the lock no attempt leaves the channel of the access point
  Flash flash;
  auto air = home();
  Boot b(flash, air);
  b.run(10000);
  air[0].on = false;
  b.run(40000);
  b.d.clients = 1;
  b.run(1000);
  b.d.wide_scans = 0;
  b.run(170000);
  CHECK(b.portal.locked() && b.d.wide_scans == 0 && b.d.clients == 1);
}

int main() {
  restart_in_an_outage();
  router_on_another_channel();
  router_on_channel_12_13(12);
  router_on_channel_12_13(13);
  own_channel();
  phone_enters_a_wrong_password();
  network_without_an_address();
  slow_router();
  asked_for_again();
  first_setup_with_a_typing_error();
  search_right_after_a_switch();
  weak_signal();
  failed_switch_in_an_outage();
  phone_joins_again_while_the_other_network_is_tried();
  quiet_means_quiet();
  std::printf("sketch on a pretend driver: %d passed, %d failed\n", passed, failed);
  return failed != 0;
}
