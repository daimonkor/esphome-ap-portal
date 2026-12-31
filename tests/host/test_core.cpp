// Host tests for ap_portal_core.h:  make -C tests/host
#include "../../components/ap_portal/ap_portal_core.h"

#include <cstdio>
#include <cstdlib>

using namespace ap_portal_core;

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    g_checks++;                                                  \
    if (!(c)) {                                                  \
      g_fail++;                                                  \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);   \
    }                                                            \
  } while (0)

// ------------------------------------------------------------------ timers
static void test_timers() {
  CHECK(elapsed(1000, 0, 1000));
  CHECK(!elapsed(999, 0, 1000));
  // across the millis() wrap
  CHECK(elapsed(500, 0xFFFFFE00u, 1000));
  CHECK(!elapsed(100, 0xFFFFFE00u, 1000));
  CHECK(reached(10, 10));
  CHECK(!reached(9, 10));
  CHECK(reached(5, 0xFFFFFFF0u));    // deadline before the wrap, now after it
  CHECK(!reached(0xFFFFFFF0u, 5));   // deadline after the wrap, now before it
}

// ------------------------------------------------------------------ routing
static Request req(bool from_ap, const char *host, const char *path, bool get = true) {
  Request r;
  r.get = get;
  r.from_ap = from_ap;
  r.host = host;
  r.path = path;
  return r;
}

static void test_hosts() {
  CHECK(!is_foreign_host(""));
  CHECK(!is_foreign_host("100.64.4.1"));
  CHECK(!is_foreign_host("100.64.4.1:80"));
  CHECK(!is_foreign_host("192.168.1.132"));
  CHECK(!is_foreign_host("deye-battery.local"));
  CHECK(!is_foreign_host("deye-battery.local."));
  CHECK(!is_foreign_host("deye-battery.local:80"));
  CHECK(is_foreign_host("connectivitycheck.gstatic.com"));
  CHECK(is_foreign_host("captive.apple.com"));
  CHECK(is_foreign_host("local"));  // a bare word is not *.local
  CHECK(is_probe_path("/generate_204"));
  CHECK(is_probe_path("/hotspot-detect.html"));
  CHECK(!is_probe_path("/generate_204x"));
  CHECK(!is_probe_path("/"));
}

static void test_route_redirect() {
  RouteConfig c;
  // home network: never touched, not even probes
  CHECK(route(req(false, "connectivitycheck.gstatic.com", "/generate_204"), c) == Route::PASS);
  CHECK(route(req(false, "192.168.1.132", "/welcome"), c) == Route::PASS);
  // access point
  CHECK(route(req(true, "connectivitycheck.gstatic.com", "/generate_204"), c) == Route::REDIRECT);
  CHECK(route(req(true, "100.64.4.1", "/generate_204"), c) == Route::REDIRECT);
  CHECK(route(req(true, "example.com", "/anything"), c) == Route::REDIRECT);
  CHECK(route(req(true, "100.64.4.1", "/welcome"), c) == Route::LANDING);
  CHECK(route(req(true, "100.64.4.1", "/"), c) == Route::PASS);
  CHECK(route(req(true, "deye.local", "/events"), c) == Route::PASS);
  CHECK(route(req(true, "example.com", "/generate_204", false), c) == Route::PASS);  // POST
  // the device's own pages and files are never intercepted (0.2.0: no gate)
  CHECK(route(req(true, "100.64.4.1", "/history.bin"), c) == Route::PASS);
  CHECK(route(req(true, "100.64.4.1", "/0.js"), c) == Route::PASS);
}

// ------------------------------------------------------------------ dns
static size_t make_query(uint8_t *b, const char *name, uint16_t qtype, uint8_t flags2 = 0x01) {
  size_t n = 0;
  const uint8_t head[12] = {0x12, 0x34, flags2, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
  std::memcpy(b, head, 12);
  n = 12;
  const char *p = name;
  while (*p) {
    const char *dot = std::strchr(p, '.');
    size_t l = dot ? (size_t) (dot - p) : std::strlen(p);
    b[n++] = (uint8_t) l;
    std::memcpy(b + n, p, l);
    n += l;
    p += l + (dot ? 1 : 0);
  }
  b[n++] = 0;
  b[n++] = (uint8_t) (qtype >> 8);
  b[n++] = (uint8_t) qtype;
  b[n++] = 0;
  b[n++] = 1;
  return n;
}

static void test_dns() {
  uint8_t q[300], out[300];
  const uint8_t ipb[4] = {100, 64, 4, 1};
  uint32_t ip_be;
  std::memcpy(&ip_be, ipb, 4);

  size_t n = make_query(q, "connectivitycheck.gstatic.com", 1);
  size_t a = dns_answer(q, n, out, sizeof(out), ip_be);
  CHECK(a == n + 16);
  CHECK(out[0] == 0x12 && out[1] == 0x34);  // same id
  CHECK(out[2] == 0x81 && out[3] == 0x80);  // response, RD kept, RA, NOERROR
  CHECK(out[7] == 1);                       // one answer
  CHECK(std::memcmp(out + 12, q + 12, n - 12) == 0);
  CHECK(out[n] == 0xC0 && out[n + 1] == 0x0C);
  CHECK(out[n + 9] == DNS_TTL_S);
  CHECK(std::memcmp(out + n + 12, ipb, 4) == 0);

  n = make_query(q, "example.com", 28);  // AAAA: empty NOERROR
  a = dns_answer(q, n, out, sizeof(out), ip_be);
  CHECK(a == n);
  CHECK(out[7] == 0 && out[3] == 0x80);

  // answer in place, as the component does
  n = make_query(q, "a.b", 1);
  a = dns_answer(q, n, q, sizeof(q), ip_be);
  CHECK(a == n + 16 && std::memcmp(q + n + 12, ipb, 4) == 0);

  // ignored
  n = make_query(q, "x.com", 1);
  CHECK(dns_answer(q, 11, out, sizeof(out), ip_be) == 0);  // too short
  q[2] = 0x81;
  CHECK(dns_answer(q, n, out, sizeof(out), ip_be) == 0);  // a response
  n = make_query(q, "x.com", 1);
  q[5] = 2;
  CHECK(dns_answer(q, n, out, sizeof(out), ip_be) == 0);  // two questions
  n = make_query(q, "x.com", 1);
  CHECK(dns_answer(q, n - 2, out, sizeof(out), ip_be) == 0);  // truncated
  n = make_query(q, "x.com", 1);
  CHECK(dns_answer(q, n, out, n + 15, ip_be) == 0);  // no room for the answer
  n = make_query(q, "x.com", 1, 0x29);                // opcode 5 (UPDATE)
  CHECK(dns_answer(q, n, out, sizeof(out), ip_be) == 0);
  n = make_query(q, "x.com", 1);
  q[12] = 0xC0;  // compression pointer in the question
  CHECK(dns_answer(q, n, out, sizeof(out), ip_be) == 0);
}

// ------------------------------------------------------------------ quiet mode
static void test_quiet() {
  CHECK(quiet_wanted({false, true, true}));    // no router, access point up — clients do not matter
  CHECK(!quiet_wanted({true, true, true}));    // router connected
  CHECK(!quiet_wanted({false, false, true}));  // access point down
  CHECK(!quiet_wanted({false, true, false}));  // just booted, ESPHome still searching
  CHECK(!quiet_wanted({false, true, true, true}));  // just lost, nobody here: ESPHome searches all channels
  CHECK(lock_allowed({false, false, true, false, true}));    // always_on: ESPHome's own portal, a phone there
  CHECK(!lock_allowed({false, false, true, false, false}));  // nobody there: the router may be on any channel
  CHECK(!lock_allowed({true, false, true, false, false}));   // the same with our own quiet mode
  CHECK(lock_allowed({true, true, true, false, true}));      // our quiet mode ends a little after the router is back
  CHECK(!lock_allowed({false, true, true, false, true}));    // router connected
  CHECK(!lock_allowed({false, false, true, true, true}));    // switching to another network
  CHECK(!lock_allowed({false, false, false, false, true}));  // no portal
  CHECK(scan_wanted(false, false, false));  // no router, nobody there: every try is a scan
  CHECK(!scan_wanted(false, true, false));  // a phone there: not while its channel is held
  CHECK(scan_wanted(false, true, true));    // ... but in the search window
  CHECK(!scan_wanted(true, false, true));
  CHECK(lock_wanted(true, 9));
  CHECK(!lock_wanted(true, 0));   // router channel unknown — no lock to a guess
  CHECK(!lock_wanted(false, 9));

  ChannelLock l;
  CHECK(l.update(false, 7, 0) == ChannelLock::Action::NONE);
  CHECK(l.update(true, 0, 1) == ChannelLock::Action::NONE);  // channel unknown yet
  CHECK(l.update(true, 7, 2) == ChannelLock::Action::LOCK);
  CHECK(l.locked() && l.channel() == 7);
  CHECK(l.update(true, 7, 2 + LOCK_WIDEN_EVERY_MS - 1) == ChannelLock::Action::NONE);
  CHECK(l.update(true, 7, 2 + LOCK_WIDEN_EVERY_MS) == ChannelLock::Action::RELEASE);
  CHECK(!l.locked() && l.widens() == 1);
  const uint32_t w = 2 + LOCK_WIDEN_EVERY_MS;
  CHECK(l.update(true, 3, w + LOCK_WIDEN_FOR_MS - 1) == ChannelLock::Action::NONE);
  CHECK(l.update(true, 3, w + LOCK_WIDEN_FOR_MS) == ChannelLock::Action::LOCK);
  CHECK(l.channel() == 7);  // still the access point's channel from the start
  CHECK(l.update(false, 7, w + LOCK_WIDEN_FOR_MS + 1) == ChannelLock::Action::RELEASE);
  CHECK(l.update(false, 7, w + LOCK_WIDEN_FOR_MS + 2) == ChannelLock::Action::NONE);
  // next outage: lock to the new channel
  CHECK(l.update(true, 1, 0x10000000u) == ChannelLock::Action::LOCK);
  CHECK(l.channel() == 1);
  // quiet mode ends during a widen window: nothing to release
  ChannelLock m;
  m.update(true, 6, 0);
  m.update(true, 6, LOCK_WIDEN_EVERY_MS);
  CHECK(m.update(false, 6, LOCK_WIDEN_EVERY_MS + 1) == ChannelLock::Action::NONE);
}

// ------------------------------------------------------------------ strings
static void test_strings() {
  const uint8_t m[6] = {0x14, 0xc1, 0x9f, 0x4f, 0xd3, 0x0c};
  CHECK(ssid_with_suffix("MoveSensorBLE", m) == "MoveSensorBLE-4FD30C");
  const std::string longbase(40, 'A');
  const std::string s = ssid_with_suffix(longbase, m);
  CHECK(s.size() == SSID_MAX);
  CHECK(s.substr(25) == "-4FD30C");
  CHECK(valid_ap_password(""));
  CHECK(!valid_ap_password("1234567"));
  CHECK(valid_ap_password("12345678"));
  CHECK(valid_ap_password(std::string(63, 'x')));
  CHECK(!valid_ap_password(std::string(64, 'x')));
  CHECK(!valid_ap_password("pass\nword"));
}

// ------------------------------------------------------------------ templates
static void test_templates() {
  const Vars v = {{"title", "Deye <Battery>"}, {"sta_ip", "10.1.30.117"}, {"empty", ""}, {"zero", "0"},
                  {"icon", "<svg/>"}};
  CHECK(render("<h1>{{title}}</h1>", v) == "<h1>Deye &lt;Battery&gt;</h1>");
  CHECK(render("{{{icon}}}", v) == "<svg/>");
  CHECK(render("{{ title }}", v) == "Deye &lt;Battery&gt;");          // spaces inside the tag
  CHECK(render("[{{nope}}]", v) == "[]");                             // unknown variable
  CHECK(render("{{#if sta_ip}}home {{sta_ip}}{{/if}}", v) == "home 10.1.30.117");
  CHECK(render("{{#if empty}}A{{else}}B{{/if}}", v) == "B");
  CHECK(render("{{#if zero}}A{{else}}B{{/if}}", v) == "B");
  CHECK(render("{{#unless empty}}A{{/unless}}", v) == "A");
  CHECK(render("{{#if sta_ip}}1{{#if empty}}2{{else}}3{{/if}}4{{/if}}", v) == "134");  // nested
  CHECK(render("{{#if empty}}1{{#if sta_ip}}2{{/if}}3{{else}}4{{/if}}", v) == "4");     // hidden parent
  CHECK(render("width:100%;a{{b", v) == "width:100%;a{{b");          // unclosed tag is text
  CHECK(render("{{title", v) == "{{title");
  CHECK(!has_template_tags("<p>static</p>"));
  CHECK(has_template_tags("<p>{{x}}</p>"));
}

// ------------------------------------------------------------------ claim
static void test_claim() {
  CHECK(claim(Route::LANDING, true, false) == Claim::OURS);
  CHECK(claim(Route::REDIRECT, true, true) == Claim::OURS);
  CHECK(claim(Route::PASS, true, false) == Claim::NONE);    // web_server answers as usual
  CHECK(claim(Route::PASS, true, true) == Claim::FORWARD);  // captive_portal must not see it
  CHECK(claim(Route::PASS, false, true) == Claim::NONE);    // POST is never captive_portal's
}
// ------------------------------------------------------------------ password reset
static void test_password_reset() {
  // four power cycles
  PowerCycleStep st = power_cycle_step(0, true, 4);
  CHECK(st.count == 1 && !st.reset);
  st = power_cycle_step(st.count, true, 4);
  st = power_cycle_step(st.count, true, 4);
  CHECK(st.count == 3 && !st.reset);
  st = power_cycle_step(st.count, true, 4);
  CHECK(st.count == 0 && st.reset);
  CHECK(!power_cycle_step(3, false, 4).reset);         // deep-sleep wake / OTA restart: not counted
  CHECK(power_cycle_step(3, false, 4).count == 0);     // ... and the series starts over
  CHECK(!power_cycle_step(9, true, 0).reset);          // off
  CHECK(power_cycle_step(200, true, 4).count == 1);    // junk in flash: a fresh series

  HoldDetector h(5000);
  CHECK(!h.update(true, 0));
  CHECK(!h.update(true, 4999));
  CHECK(h.update(true, 5000));
  CHECK(!h.update(true, 9000));   // fires once per press
  CHECK(!h.update(false, 9100));
  CHECK(!h.update(true, 10000));
  CHECK(!h.update(false, 12000));  // released too early
  CHECK(!h.update(true, 20000));
  CHECK(h.update(true, 25000));
}

// ------------------------------------------------------------------ wifi page routes
static void test_wifi_routes() {
  RouteConfig c;
  c.wifi_path = "/wifi";
  Request r;
  r.from_ap = true;
  r.path = "/wifi";
  CHECK(route(r, c) == Route::WIFI);
  r.path = "/ap_portal/networks";
  CHECK(route(r, c) == Route::API);
  r.get = false;  // POST /ap_portal/connect
  r.path = "/ap_portal/connect";
  CHECK(route(r, c) == Route::API);
  r.from_ap = false;  // home network: never
  CHECK(route(r, c) == Route::PASS);
  r.get = true;
  r.path = "/wifi";
  CHECK(route(r, c) == Route::PASS);
  r.from_ap = true;
  c.wifi_path.clear();  // page off, API on (a device with its own site)
  r.get = true;
  r.path = "/ap_portal/networks";
  CHECK(route(r, c) == Route::API);
  r.path = "/wifi";
  CHECK(route(r, c) == Route::PASS);
  c.api = false;  // both off: /ap_portal/ is just another path
  r.path = "/ap_portal/networks";
  CHECK(route(r, c) == Route::PASS);
}

static void test_wrap() {
  RouteConfig c;
  c.wrap_root = true;
  Request r;
  r.from_ap = true;
  r.path = "/";
  CHECK(route(r, c) == Route::WRAP);
  r.raw = true;  // the frame itself
  CHECK(route(r, c) == Route::PASS);
  r.raw = false;
  r.from_ap = false;  // home network: ESPHome's page untouched
  CHECK(route(r, c) == Route::PASS);
  r.from_ap = true;
  CHECK(route(r, c) == Route::WRAP);
  c.wrap_root = false;
  CHECK(route(r, c) == Route::PASS);
}

static void test_sta_errors() {
  CHECK(std::string(sta_error_kind(0)).empty());
  CHECK(std::string(sta_error_kind(8)).empty());
  CHECK(std::string(sta_error_kind(36)).empty());  // ESP-IDF 5.5: our own goodbye in the middle of an attempt
  CHECK(ap_portal_core::own_leave(8) && ap_portal_core::own_leave(36) && !ap_portal_core::own_leave(201) && !ap_portal_core::own_leave(0));
  CHECK(std::string(sta_error_kind(15)) == "wrong_password");
  CHECK(std::string(sta_error_kind(204)) == "wrong_password");
  CHECK(std::string(sta_error_kind(201)) == "not_found");
  CHECK(std::string(sta_error_kind(205)) == "failed");
  CHECK(std::string(sta_error_kind(2)) == "failed");  // no answer to the login: a weak signal
  // the network is there, but locked while there is no password for it, or open while there is one
  CHECK(std::string(sta_error_kind(210)) == "wrong_password");
  CHECK(std::string(sta_error_kind(211)) == "failed");  // a router with WEP or WPA only: neither missing nor a wrong password
  CHECK(std::string(sta_error_kind(212)) == "not_found");  // too weak
}

static void test_reboot_timer() {
  using ap_portal_core::RebootTimer;
  RebootTimer off(0);
  CHECK(!off.update(false, 0, 1000));
  CHECK(!off.update(false, 0, 10000000));
  RebootTimer t(120000);
  CHECK(!t.update(true, 0, 1000));        // router: nothing
  CHECK(!t.update(false, 0, 2000));       // no router: timer starts
  CHECK(!t.update(false, 0, 121000));     // 119 s
  CHECK(t.update(false, 0, 122001));      // > 120 s: reboot
  RebootTimer c(120000);
  CHECK(!c.update(false, 0, 1000));
  CHECK(!c.update(false, 1, 100000));     // client joined: timer reset
  CHECK(!c.update(false, 1, 500000));     // still a client: never
  CHECK(!c.update(false, 0, 500001));     // client left: starts over
  CHECK(!c.update(false, 0, 620000));
  CHECK(c.update(false, 0, 620002));
  RebootTimer r(120000);
  CHECK(!r.update(false, 0, 1000));
  CHECK(!r.update(true, 0, 100000));      // router back: reset
  CHECK(!r.update(false, 0, 110000));
  CHECK(!r.update(false, 0, 229000));
  CHECK(r.update(false, 0, 230001));
  RebootTimer w(120000);                  // millis() wrap
  CHECK(!w.update(false, 0, 0xFFFFF000u));
  CHECK(w.update(false, 0, 120000));
  RebootTimer z(120000);                  // the router is lost in the one millisecond in which the clock is 0
  CHECK(!z.update(false, 0, 0));
  CHECK(z.running());
  CHECK(!z.update(false, 0, 119000));
  CHECK(z.update(false, 0, 120000));
}

static void test_switch_hopeless() {
  using namespace ap_portal_core;
  CHECK(!switch_hopeless(2, 15));   // two wrong-password answers in a row: not yet
  CHECK(switch_hopeless(3, 15));    // three: give up, back to the old network
  CHECK(switch_hopeless(3, 202));
  CHECK(switch_hopeless(4, 201));   // network not there
  CHECK(!switch_hopeless(5, 205));  // a plain failure waits for the deadline
  CHECK(!switch_hopeless(5, 8));    // our own leave is no answer
  CHECK(!switch_hopeless(0, 0));
  // streak: only the same kind in a row counts
  uint8_t r = 0, k = 0;
  k = switch_streak(r, k, 201); r = 201;  CHECK(k == 1);
  k = switch_streak(r, k, 201); r = 201;  CHECK(k == 2);
  k = switch_streak(r, k, 15); r = 15;    CHECK(k == 1);   // not_found, not_found, wrong_password
  CHECK(!switch_hopeless(k, r));
  k = switch_streak(r, k, 202); r = 202;  CHECK(k == 2);   // 15 and 202 are both wrong_password
  k = switch_streak(r, k, 204); r = 204;  CHECK(k == 3);
  CHECK(switch_hopeless(k, r));
}

static void test_fallback_ap() {
  FallbackAp f(30000, 60000);
  CHECK(!f.update(true, 0, 1000));      // router: no access point
  CHECK(!f.update(false, 0, 2000));     // router gone, not long enough
  CHECK(!f.update(false, 0, 31999));
  CHECK(f.update(false, 0, 32000));     // 30 s without a router: up
  CHECK(f.update(true, 1, 40000));      // router back, a phone on it: stays
  CHECK(f.update(true, 1, 200000));
  CHECK(f.update(true, 0, 200001));     // the phone left: idle starts
  CHECK(f.update(true, 0, 260000));
  CHECK(!f.update(true, 0, 260001));    // 60 s idle: down
  CHECK(!f.update(false, 0, 270000));   // gone again: waits `after` again
  CHECK(f.update(false, 0, 300000));
  CHECK(f.update(true, 0, 310000));     // back, idle...
  CHECK(f.update(false, 0, 320000));    // ...gone again before idle ran out: stays up
  CHECK(f.update(true, 0, 330000));
  CHECK(!f.update(true, 0, 390000));    // idle counted from the return
  f.raise();                            // by hand: up at once, down by the same rule
  CHECK(f.on() && f.update(false, 1, 400000));
  CHECK(f.update(true, 0, 410000));
  f.raise();                            // asked for again: the 60 s start anew
  CHECK(f.update(true, 0, 465000));
  CHECK(f.update(true, 0, 524000));
  CHECK(!f.update(true, 0, 525000));
  FallbackAp g(30000, 60000);
  g.raise();
  CHECK(g.update(true, 0, 1000));
  CHECK(g.update(true, 1, 50000));      // a phone joins in the last minute...
  CHECK(g.update(true, 0, 100000));     // ...and loses the connection for a moment: 60 s from now
  CHECK(g.update(true, 0, 159999));
  CHECK(g.update(false, 0, 159999));    // the router is gone for a moment
  CHECK(g.update(true, 0, 170000));
  CHECK(g.update(true, 0, 229999));     // the 60 s count from its return
  CHECK(!g.update(true, 0, 230000));
  FallbackAp z(30000, 60000);           // the clock is 0 for one millisecond every 49.7 days
  CHECK(!z.update(false, 0, 0));
  CHECK(!z.update(false, 0, 29000));
  CHECK(z.update(false, 0, 30000));
  CHECK(z.update(true, 0, 0));
  CHECK(z.update(true, 0, 59000));
  CHECK(!z.update(true, 0, 60000));
}


static void test_csrf() {
  using ap_portal_core::post_allowed;
  using ap_portal_core::origin_host;
  CHECK(origin_host("http://10.1.30.117") == "10.1.30.117");
  CHECK(origin_host("http://Sensor.local:8080/x") == "sensor.local:8080");
  CHECK(origin_host("null") == "");
  // our page: header, same origin
  CHECK(post_allowed(true, "http://10.1.30.117", "10.1.30.117", "same-origin"));
  CHECK(post_allowed(true, "http://move-sensor.local", "Move-Sensor.local", ""));
  // no Origin / Sec-Fetch-Site (older browsers, curl with the header)
  CHECK(post_allowed(true, "", "192.168.1.118", ""));
  // a form or fetch from another site: no header
  CHECK(!post_allowed(false, "https://evil.example", "192.168.1.118", "cross-site"));
  CHECK(!post_allowed(false, "", "192.168.1.118", ""));
  // header but a foreign origin (some other page on the LAN, a rebinding name)
  CHECK(!post_allowed(true, "http://192.168.1.50", "192.168.1.118", "same-site"));
  CHECK(!post_allowed(true, "http://192.168.1.118", "attacker.example", ""));
  CHECK(!post_allowed(true, "null", "192.168.1.118", ""));
  CHECK(!post_allowed(true, "http://192.168.1.118", "192.168.1.118", "cross-site"));
  // the access point page and the sensor's own site posting to itself
  CHECK(post_allowed(true, "http://100.64.4.1", "100.64.4.1", "same-origin"));
}


static uint32_t ipbe(unsigned a, unsigned b, unsigned c, unsigned d) { return a | (b << 8) | (c << 16) | (d << 24); }

static void test_cors() {
  using ap_portal_core::cors_allowed;
  using ap_portal_core::own_origin_ip;
  const uint32_t ap = ipbe(100, 64, 4, 1), sta = ipbe(192, 168, 1, 89), prev = ipbe(10, 1, 30, 117);
  const std::string host = "move-sensor-ble-148f98";
  auto ok = [&](const char *o) { return cors_allowed(o, ap, host, sta, prev); };
  CHECK(own_origin_ip(ap) == "http://100.64.4.1");
  CHECK(own_origin_ip(0) == "");
  // the device's own pages
  CHECK(ok("http://100.64.4.1"));
  CHECK(ok("http://move-sensor-ble-148f98.local"));
  CHECK(ok("HTTP://Move-Sensor-BLE-148F98.LOCAL"));   // case does not matter
  CHECK(ok("http://192.168.1.89"));
  CHECK(ok("http://10.1.30.117"));                    // the page that switched routers, on the old address
  // attacks: other sites
  CHECK(!ok(""));
  CHECK(!ok("null"));
  CHECK(!ok("https://evil.example"));
  CHECK(!ok("http://evil.example"));
  CHECK(!ok("http://localhost"));
  CHECK(!ok("http://127.0.0.1"));
  CHECK(!ok("file://"));
  CHECK(!ok("chrome-extension://abcdef"));
  // look-alike names and addresses
  CHECK(!ok("http://move-sensor-ble-148f98.local.evil.com"));
  CHECK(!ok("http://evil-move-sensor-ble-148f98.local"));
  CHECK(!ok("http://move-sensor-ble-148f98.local."));
  CHECK(!ok("http://move-sensor-ble-148f98"));
  CHECK(!ok("http://other-device.local"));
  CHECK(!ok("http://move-sensor-ble-148f98.local@evil.com"));
  CHECK(!ok("http://evil.com#http://move-sensor-ble-148f98.local"));
  CHECK(!ok("http://192.168.1.8"));                    // prefix of ours
  CHECK(!ok("http://192.168.1.890"));
  CHECK(!ok("http://192.168.1.89.evil.com"));
  CHECK(!ok("http://192.168.1.50"));                   // another host on the LAN
  CHECK(!ok("http://100.64.4.2"));                     // another access point client
  CHECK(!ok("http://3232235865"));                     // 192.168.1.89 as a number
  CHECK(!ok("http://0xc0a80159"));
  CHECK(!ok("http://[::ffff:192.168.1.89]"));
  // scheme and port
  CHECK(!ok("https://192.168.1.89"));
  CHECK(!ok("https://move-sensor-ble-148f98.local"));
  CHECK(!ok("http://192.168.1.89:8080"));
  CHECK(!ok("http://192.168.1.89:80"));                // browsers never send :80; exact match only
  CHECK(!ok("ws://192.168.1.89"));
  CHECK(!ok(" http://192.168.1.89"));
  CHECK(!ok("http://192.168.1.89 "));
  CHECK(!ok("http://192.168.1.89/"));
  CHECK(!cors_allowed(std::string("http://192.168.1.89\0.evil", 25), ap, host, sta, prev));
  CHECK(!ok(("http://" + std::string(100, 'a') + ".local").c_str()));
  // unknown addresses never match: no router, no previous one, no access point
  CHECK(!cors_allowed("http://0.0.0.0", ap, host, 0, 0));
  CHECK(!cors_allowed("http://0.0.0.0", 0, host, 0, 0));
  CHECK(!cors_allowed("http://.local", ap, "", sta, prev));
  CHECK(!cors_allowed("http://192.168.1.89", ap, host, 0, 0));   // not the router address any more
  CHECK(cors_allowed("http://192.168.1.89", 0, host, sta, 0));
}


static void test_api_busy() {
  using ap_portal_core::api_busy;
  using A = ap_portal_core::ApiAction;
  // idle: everything goes
  for (A a : {A::SCAN, A::CONNECT, A::APPLY, A::AP_PASSWORD, A::CANCEL})
    CHECK(!api_busy(a, false, false, false));
  // scanning: no connect / apply / password; a second scan is the same scan
  CHECK(!api_busy(A::SCAN, true, false, false));
  CHECK(api_busy(A::CONNECT, true, false, false));
  CHECK(api_busy(A::APPLY, true, false, false));
  CHECK(api_busy(A::AP_PASSWORD, true, false, false));
  // switching: nothing but cancel
  CHECK(api_busy(A::SCAN, false, true, false));
  CHECK(api_busy(A::CONNECT, false, true, false));
  CHECK(api_busy(A::APPLY, false, true, false));
  CHECK(api_busy(A::AP_PASSWORD, false, true, false));
  CHECK(!api_busy(A::CANCEL, true, true, true));
  // access point password being applied: the access point restarts, wait
  CHECK(api_busy(A::SCAN, false, false, true));
  CHECK(api_busy(A::CONNECT, false, false, true));
  CHECK(api_busy(A::AP_PASSWORD, false, false, true));
}


static void test_dns_qname() {
  using ap_portal_core::dns_qname;
  // captive.apple.com, type A
  const uint8_t q[] = {0x12,0x34, 0x01,0x00, 0,1, 0,0, 0,0, 0,0,
                       7,'c','a','p','t','i','v','e', 5,'a','p','p','l','e', 3,'c','o','m', 0, 0,1, 0,1};
  char name[64]; uint16_t t = 0;
  CHECK(dns_qname(q, sizeof(q), name, sizeof(name), &t));
  CHECK(std::string(name) == "captive.apple.com" && t == 1);
  // HTTPS (65)
  uint8_t h[sizeof(q)]; std::memcpy(h, q, sizeof(q)); h[sizeof(q) - 3] = 65;
  CHECK(dns_qname(h, sizeof(h), name, sizeof(name), &t) && t == 65);
  // truncated / compressed / tiny buffer stay safe
  CHECK(!dns_qname(q, 20, name, sizeof(name), &t));
  uint8_t c[sizeof(q)]; std::memcpy(c, q, sizeof(q)); c[12] = 0xC0;
  CHECK(!dns_qname(c, sizeof(c), name, sizeof(name), &t));
  char small[6];
  CHECK(dns_qname(q, sizeof(q), small, sizeof(small), &t) && std::strlen(small) == 5);
  CHECK(std::string(ap_portal_core::route_name(ap_portal_core::Route::REDIRECT)) == "redirect");
}


static void test_reboot_timer_armed() {
  ap_portal_core::RebootTimer t(15u * 60u * 1000u);
  // no router network set / Wi-Fi off: never fires, never even counts
  CHECK(!t.update(false, 0, 1000, false));
  CHECK(!t.running());
  CHECK(!t.update(false, 0, 1000 + 20u * 60u * 1000u, false));
  CHECK(!t.running());
  // armed: counts and fires after 15 min, a client stops it, the router stops it
  CHECK(!t.update(false, 0, 2000, true));
  CHECK(t.running());
  CHECK(!t.update(false, 1, 2000 + 10u * 60u * 1000u, true));
  CHECK(!t.running());
  CHECK(!t.update(false, 0, 3000, true));
  CHECK(t.update(false, 0, 3000 + 15u * 60u * 1000u, true));
  // disarmed in the middle (Wi-Fi switched off): the count starts over
  ap_portal_core::RebootTimer u(60000);
  CHECK(!u.update(false, 0, 100, true));
  CHECK(!u.update(false, 0, 50000, false));
  CHECK(!u.update(false, 0, 60000, true));
  CHECK(!u.update(false, 0, 110000, true));
  CHECK(u.update(false, 0, 120001, true));
}

static void test_fallback_network() {
  NetCred last{"Guest", "guestpass1"};
  // ESPHome has a network selected: that one
  NetCred sel{"Keenetic", "homepass12"};
  CHECK(fallback_network(sel, last).ssid == "Keenetic");
  CHECK(fallback_network(sel, last).psk == "homepass12");
  // router outage / scan: nothing selected -> the last network the device was on
  NetCred none{};
  CHECK(fallback_network(none, last).ssid == "Guest");
  CHECK(fallback_network(none, last).psk == "guestpass1");
  // a fresh device that never connected: nothing to fall back to
  CHECK(fallback_network(none, NetCred{}).ssid.empty());
  // an open network (empty password) is still a network
  CHECK(fallback_network(none, NetCred{"Open", ""}).ssid == "Open");
}

// always_on + fast_connect: the access point waits for the first connect after boot
static void test_first_connect_hold() {
  using ap_portal_core::first_connect_over;
  using ap_portal_core::FirstConnect;
  using ap_portal_core::FIRST_CONNECT_HOLD_MS;
  // {fast_connect, has_network, wifi_off, router_connected, ap_up}
  const FirstConnect trying{true, true, false, false, false};
  CHECK(!first_connect_over(trying, 1000, 1000));
  CHECK(!first_connect_over(trying, 1013, 1000));                             // here ESPHome used to raise it
  CHECK(!first_connect_over(trying, 1000 + FIRST_CONNECT_HOLD_MS - 1, 1000)); // a slow join is left alone
  CHECK(first_connect_over(trying, 1000 + FIRST_CONNECT_HOLD_MS, 1000));      // no router: it comes up anyway
  CHECK(first_connect_over({true, true, false, true, false}, 1200, 1000));    // router connected: at once
  // nothing to wait for
  CHECK(first_connect_over({false, true, false, false, false}, 1000, 1000));  // no fast_connect: as before
  CHECK(first_connect_over({true, false, false, false, false}, 1000, 1000));  // no router network set
  CHECK(first_connect_over({true, true, true, false, false}, 1000, 1000));    // Wi-Fi off
  CHECK(first_connect_over({true, true, false, false, true}, 6000, 1000));    // a short ap_timeout raised it already
  // long enough for a refused attempt, a scan and a join, and over before quiet mode may start
  CHECK(FIRST_CONNECT_HOLD_MS >= 8000 && FIRST_CONNECT_HOLD_MS < ap_portal_core::QUIET_BOOT_GRACE_MS);
  // the clock wraps
  CHECK(!first_connect_over(trying, 100, 0xFFFFFF00u));
  CHECK(first_connect_over(trying, FIRST_CONNECT_HOLD_MS, 0xFFFFFF00u));
}

int main() {
  test_first_connect_hold();
  test_reboot_timer_armed();
  test_dns_qname();
  test_api_busy();
  test_cors();
  test_csrf();
  test_timers();
  test_hosts();
  test_route_redirect();
  test_dns();
  test_quiet();
  test_strings();
  test_templates();
  test_claim();
  test_password_reset();
  test_wifi_routes();
  test_wrap();
  test_sta_errors();
  test_fallback_ap();
  test_switch_hopeless();
  test_reboot_timer();
  test_fallback_network();
  std::printf("%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
