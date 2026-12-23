// The Arduino layer (src/ApPortal.h) on a computer: a pretend radio, router and clock.
#include <cstdio>
#include <cstring>

#include "../../src/ApPortal.h"

uint32_t fake_ms = 0;
FakeRadio radio;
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

// One simulated device: runs the loop every 50 ms and counts what it was told to do.
struct Device {
  ApPortal portal{30000, 60000, 15 * 60000};
  bool router{false};
  uint32_t clients{0};
  int connects{0}, connects_unlocked{0}, reboots{0}, ap_changes{0};
  bool ap{false};
  uint32_t ap_since{0}, last_connect{0}, longest_gap{0};
  Device() {
    radio = FakeRadio();
    portal.begin();
  }
  void run(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i += 50) {
      fake_ms += 50;
      radio.associated = router;
      const ApPortal::Todo t = portal.loop(router, clients);
      if (t.ap != ap) {
        ap = t.ap;
        ap_changes++;
        ap_since = fake_ms;
      }
      if (t.connect) {
        connects++;
        if (radio.country.nchan != 1)
          connects_unlocked++;
        if (last_connect && fake_ms - last_connect > longest_gap)
          longest_gap = fake_ms - last_connect;
        last_connect = fake_ms;
      }
      if (t.reboot)
        reboots++;
    }
  }
  void reset() { connects = connects_unlocked = reboots = ap_changes = 0, longest_gap = last_connect = 0; }
};

static void outage() {
  Device d;
  d.router = true;
  d.run(5000);
  CHECK(!d.ap && d.connects == 0 && radio.country_calls == 0);  // nothing happens while the router is there
  CHECK(d.portal.channel() == 6);
  d.router = false;
  d.run(29000);
  CHECK(!d.ap && !d.portal.locked());  // the first 30 s: a normal search over all channels
  d.run(2000);
  CHECK(d.ap);
  // nobody is on the access point: the attempts search all channels, the router may be back on another one
  d.reset();
  d.run(60000);
  CHECK(!d.portal.locked() && radio.country_calls == 0 && d.connects_unlocked == 4);
  // somebody is on it: attempts go on, on its channel only
  d.clients = 1;
  d.run(100);
  CHECK(d.portal.locked() && radio.country.schan == 6 && radio.country.nchan == 1);
  d.reset();
  d.run(170000);
  CHECK(d.connects >= 10 && d.connects_unlocked == 0 && d.longest_gap <= 15100);
  // every 3 minutes one search over all channels, and the attempt for it starts at once
  d.reset();
  d.run(25000);
  CHECK(d.connects_unlocked >= 1 && d.connects_unlocked <= 2);
  d.reset();
  d.run(600000);
  CHECK(d.connects_unlocked >= 2 && d.connects_unlocked <= 6 && d.reboots == 0);  // never a restart under a client
  d.run(20000);
  CHECK(d.portal.locked() && radio.country.nchan == 1);
  // the router is back
  d.router = true;
  d.run(100);
  CHECK(!d.portal.locked() && radio.country.nchan == 11 && radio.country.schan == 1 && radio.country.policy == WIFI_COUNTRY_POLICY_AUTO);
  d.run(120000);
  CHECK(d.ap);  // the client may finish
  d.clients = 0;
  d.run(59000);
  CHECK(d.ap);
  d.run(2000);
  CHECK(!d.ap && d.connects_unlocked <= 6);
}

static void no_router_at_start() {  // the channel is not known: no lock, every attempt searches everywhere
  Device d;
  d.run(120000);
  CHECK(d.ap && !d.portal.locked() && radio.country_calls == 0 && d.connects >= 7);
  d.clients = 1;
  d.reset();
  d.run(360000);
  CHECK(d.connects >= 2 && d.connects <= 4);  // rarely, because each costs the client the connection
  CHECK(d.portal.channel() == 1);
}

static void reboot_without_router() {
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.run(14 * 60000);
  CHECK(d.reboots == 0);
  d.clients = 1;
  d.run(5 * 60000);
  CHECK(d.reboots == 0);
  d.clients = 0;
  d.run(14 * 60000);
  CHECK(d.reboots == 0);
  d.run(2 * 60000);
  CHECK(d.reboots > 0);
}

static void reasons() {
  Device d;
  CHECK(!std::strcmp(d.portal.error(), "") && !d.portal.hopeless());
  d.portal.switching(true);
  WiFi.lost(WIFI_REASON_ASSOC_LEAVE);  // our own goodbye to the old router
  CHECK(!std::strcmp(d.portal.error(), "") && d.portal.failures() == 0);
  WiFi.lost(15);
  WiFi.lost(15);
  CHECK(!std::strcmp(d.portal.error(), "wrong_password") && !d.portal.hopeless());
  WiFi.lost(36);   // our own disconnect() in the middle of an attempt is no answer
  WiFi.lost(204);  // another number, the same meaning
  CHECK(d.portal.hopeless() && d.portal.failures() == 3);
  d.portal.switching(true);  // the next network starts clean
  CHECK(!d.portal.hopeless() && d.portal.failures() == 0 && !d.portal.switched());
  WiFi.lost(201);
  WiFi.lost(205);
  WiFi.lost(201);
  CHECK(!d.portal.hopeless() && !std::strcmp(d.portal.error(), "not_found"));
  WiFi.got_ip();
  CHECK(!std::strcmp(d.portal.error(), "") && d.portal.failures() == 0 && d.portal.switched());
}

static void switching() {  // while another network is tried the radio is free, and a failed attempt is repeated soon
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.clients = 1;
  d.run(40000);
  CHECK(d.portal.locked());
  d.portal.switching(true);
  CHECK(!d.portal.locked() && radio.country.nchan == 11);  // at once: the sketch calls WiFi.begin() right after this
  d.portal.attempt();
  d.reset();
  d.run(14500);
  CHECK(d.connects == 0 && radio.country.nchan == 11 && d.ap);  // no answer yet
  d.run(1000);
  CHECK(d.connects == 1);
  d.run(5000);
  WiFi.lost(15);
  CHECK(d.connects == 1);
  d.run(500);
  CHECK(d.connects == 2);  // the answer was no: again at once, not after 15 s
  d.run(5000);
  CHECK(d.connects == 2);  // one attempt for one answer
  WiFi.lost(15);
  d.run(2000);
  WiFi.lost(15);
  CHECK(d.connects == 3 && d.portal.hopeless());
  d.portal.switching(false);
  CHECK(!d.portal.hopeless() && !std::strcmp(d.portal.error(), ""));  // that was about the other network
  d.run(500);
  CHECK(!d.portal.locked());  // the phone that asked for the switch is still there: a lock could throw it off
  d.clients = 0;
  d.run(500);
  d.clients = 1;
  d.run(500);
  CHECK(d.portal.locked());
  // the next switch starts from zero
  d.portal.switching(true);
  d.portal.attempt();
  d.reset();
  d.run(10000);
  CHECK(d.connects == 0 && !d.portal.hopeless());
}

static void scanning() {  // a search for networks needs all channels, and no attempt may cut into it
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.clients = 1;
  d.run(40000);
  CHECK(d.portal.locked());
  d.portal.scanning(true);
  CHECK(radio.country.nchan == 11);  // at once: the sketch starts the search right after this
  d.reset();
  d.run(20000);
  CHECK(d.connects == 0 && radio.country.nchan == 11);
  d.portal.scanning(false);
  d.run(100);
  CHECK(d.portal.locked() && radio.country.nchan == 1 && d.connects == 1 && d.connects_unlocked == 0);
}

static void raised_by_hand() {  // no router network yet: the sketch raises the access point itself, a phone sets the network
  Device d;
  d.portal.raised();
  d.ap = true;
  d.clients = 1;
  d.run(5000);
  CHECK(d.ap);  // not taken away because the 30 s are not over
  d.portal.switching(true);
  d.portal.attempt();
  d.run(3000);
  d.router = true;
  d.portal.switching(false);
  d.run(120000);
  CHECK(d.ap);  // the phone still reads the page
  d.clients = 0;
  d.run(59000);
  CHECK(d.ap);
  d.run(2000);
  CHECK(!d.ap && d.ap_changes == 1);
}

static void driver_calls() {  // the loop of a sketch may run thousands of times a second
  Device d;
  d.router = true;
  d.run(1000);
  radio.info_calls = 0;
  d.run(60000);
  CHECK(radio.info_calls >= 55 && radio.info_calls <= 65);
  CHECK(!WiFi.auto_reconnect);  // the attempts are ours
  radio.router_channel = 11;    // the router has moved
  d.run(1100);
  CHECK(d.portal.channel() == 11);
}

static void lock_ends_with_a_restart() {  // the driver keeps the country setting in flash: a lock in there would stay for good
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.clients = 1;
  d.run(40000);
  CHECK(d.portal.locked() && radio.country.nchan == 1);
  CHECK(radio.flash.schan == 1 && radio.flash.nchan == 11);
  d.router = true;
  d.run(1000);
  CHECK(!d.portal.locked() && radio.flash.schan == 1 && radio.flash.nchan == 11);
}

static void router_on_channel_12_13(uint8_t channel) {  // the station finds it, but an access point or a lock there is refused
  Device d;
  d.router = true;
  radio.router_channel = channel;
  d.run(5000);
  d.router = false;
  d.run(40000);
  CHECK(d.ap && d.portal.channel() == 1);  // not 13: WiFi.softAP() would fail
  CHECK(!d.portal.locked() && radio.country.schan == 1 && radio.country.nchan == 11);
  d.clients = 1;
  d.reset();
  d.run(600000);
  CHECK(d.connects >= 4 && d.connects <= 6);  // no lock: every attempt costs the client the connection, so rarely
}

static void clock_wrap() {  // millis() starts again after 49 days
  Device d;
  fake_ms = 0xFFFFFFFFu - 60000;
  d.router = true;
  d.run(20000);
  d.router = false;
  d.clients = 1;
  d.run(120000);
  CHECK(d.ap && d.ap_changes == 1 && d.connects >= 6 && d.connects <= 11 && d.portal.locked());
}

static void router_is_there() {  // nothing to do for hours: no restart, no attempt
  Device d;
  d.router = true;
  d.run(60 * 60000);
  CHECK(d.reboots == 0 && d.connects == 0 && !d.ap);
}

static void not_armed() {  // no router network yet: never a restart for it
  Device d;
  for (uint32_t i = 0; i < 60 * 60000; i += 50) {
    fake_ms += 50;
    d.reboots += d.portal.loop(false, 0, false).reboot;
  }
  CHECK(d.reboots == 0);
}

static void lock_is_complete() {
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.clients = 1;
  d.run(40000);
  // with the policy AUTO the driver lets the station search the channels 1 to 14 in spite of the lock
  CHECK(d.portal.locked() && radio.country.policy == WIFI_COUNTRY_POLICY_MANUAL);
  CHECK(radio.country.cc[0] == '0' && radio.country.cc[1] == '1' && radio.country.max_tx_power == 20);
  CHECK(d.portal.channel() == 6);  // the sketch may start its access point anew right now (another password)
}

static void phone_joins_again_in_a_switch() {  // the attempt moves the access point to another channel: still no lock
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.clients = 1;
  d.run(40000);
  d.portal.switching(true);
  d.portal.attempt();
  d.clients = 0;
  d.run(500);
  d.clients = 1;
  d.run(5000);
  CHECK(!d.portal.locked() && radio.country.nchan == 11);
}

static void switch_without_an_address() {  // the other network (channel 11) takes the device and gives no address
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.portal.switching(true);
  d.portal.attempt();
  radio.router_channel = 11;
  for (int i = 0; i < 100; i++) {
    fake_ms += 50;
    radio.associated = true;
    d.portal.loop(false, 1);
  }
  d.portal.switching(false);
  CHECK(d.portal.channel() == 6);  // the one to go back to
}

static void outage_after_a_switch() {  // the phone that has set the new network is still there when that router goes
  Device d;
  d.portal.raised();
  d.clients = 1;
  d.run(1000);
  d.portal.switching(true);
  d.portal.attempt();
  d.router = true;
  d.run(1000);
  d.portal.switching(false);
  d.run(5000);
  d.router = false;
  d.run(1000);
  CHECK(d.portal.locked());
}

static void search_with_nobody_there() {
  Device d;
  d.run(40000);
  d.portal.scanning(true);
  d.reset();
  d.run(20000);
  CHECK(d.connects == 0);  // without a client the next attempt would come after 15 s
  d.portal.scanning(false);
  d.run(50);
  CHECK(d.connects == 1);
  for (int i = 0; i < 100; i++)  // a sketch may say it in every loop
    d.portal.scanning(false), d.run(50);
  CHECK(d.connects == 1);
}

static void lock_waits_for_the_address() {  // associated, the address is on its way: the lock comes without an attempt
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.run(40000);
  d.reset();
  while (d.connects == 0)
    d.run(50);
  fake_ms += 50;
  radio.associated = true;
  const ApPortal::Todo t = d.portal.loop(false, 1);
  CHECK(d.portal.locked() && !t.connect);
}

static void new_channel_in_the_search() {  // the router is back on channel 11, its address comes only after the 20 s of the search
  Device d;
  d.router = true;
  d.run(1000);
  d.router = false;
  d.clients = 1;
  d.run(40000);
  while (d.portal.locked())
    d.run(50);
  radio.router_channel = 11;
  for (int i = 0; i < 500; i++) {
    fake_ms += 50;
    radio.associated = true;
    d.portal.loop(false, 1);
  }
  CHECK(d.portal.locked() && radio.country.schan == 11);  // the access point has moved there too, back to 6 would cut both
}

static void defaults() {  // ApPortal portal; as in the README
  radio = FakeRadio();
  ApPortal p;
  p.begin();
  uint32_t up = 0, down = 0;
  bool reboot = false;
  const uint32_t t0 = fake_ms;
  for (uint32_t i = 0; i < 60 * 60000; i += 50) {
    fake_ms += 50;
    const ApPortal::Todo t = p.loop(i >= 40 * 60000, 0);
    if (t.ap && !up)
      up = fake_ms - t0;
    if (!t.ap && up && !down)
      down = fake_ms - t0 - 40 * 60000;
    reboot |= t.reboot;
  }
  CHECK(up >= 30000 && up <= 30100 && down >= 60000 && down <= 60100 && !reboot);
}

int main() {
  outage();
  no_router_at_start();
  reboot_without_router();
  reasons();
  switching();
  scanning();
  raised_by_hand();
  driver_calls();
  lock_ends_with_a_restart();
  router_on_channel_12_13(12);
  router_on_channel_12_13(13);
  clock_wrap();
  router_is_there();
  not_armed();
  lock_is_complete();
  phone_joins_again_in_a_switch();
  switch_without_an_address();
  outage_after_a_switch();
  search_with_nobody_there();
  lock_waits_for_the_address();
  new_channel_in_the_search();
  defaults();
  std::printf("arduino layer: %d passed, %d failed\n", passed, failed);
  return failed != 0;
}
