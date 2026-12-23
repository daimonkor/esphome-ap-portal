// The device's own access point next to the router connection, on Arduino (esp32 core 3.x).
//
//  * no router for 30 s: the access point comes up, a phone that joins it gets the "Sign in to network" window
//    with the page of the device;
//  * while a phone is on the access point the attempts to reach the router stay on its channel, so the phone keeps
//    its connection. That needs the router's channel, known after the first connection since the start;
//  * the router is back and nobody has been on the access point for 60 s: it goes away.
#include <ApPortal.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>

const char *ROUTER = "my-router", *ROUTER_PASSWORD = "router-password";
const char *AP_NAME = "My-Device", *AP_PASSWORD = "device1234";  // your own password, 8 to 63 characters
const IPAddress AP_IP(100, 64, 4, 1);  // not a private address: with one Android shows no sign-in window

ApPortal portal;
DNSServer dns;
WebServer server(80);
bool apOn = false;

void startAp() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
  if (!WiFi.softAP(AP_NAME, AP_PASSWORD, portal.channel())) {  // the password is too short
    WiFi.softAPdisconnect(true);  // or the driver leaves its own open network ESP_XXXXXX on air
    Serial.println("Access point refused: check its name and password");
    return;
  }
  dns.start(53, "*", AP_IP);  // every name leads to the device
  Serial.println("Access point on");
}

void stopAp() {
  dns.stop();
  WiFi.softAPdisconnect(true);
  Serial.println("Access point off");
}

void page() {
  String s = "Router: ";
  if (WiFi.isConnected())
    s += WiFi.localIP().toString();
  else
    s += String("no connection ") + portal.error();  // wrong_password, not_found, failed
  server.send(200, "text/plain", s);
}

void notFound() {
  if (server.client().localIP() != AP_IP) {  // the home network gets a plain answer
    server.send(404, "text/plain", "Not found");
    return;
  }
  // the phone asks whether there is internet: here is the page
  server.sendHeader("Location", "http://" + AP_IP.toString() + "/");
  server.send(302, "text/plain", "");
}

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  portal.begin();
  WiFi.begin(ROUTER, ROUTER_PASSWORD);
  portal.attempt();
  server.on("/", page);
  server.onNotFound(notFound);
  server.begin();
}

void loop() {
  const ApPortal::Todo t = portal.loop(WiFi.isConnected(), apOn ? WiFi.softAPgetStationNum() : 0);
  if (t.ap != apOn) {
    apOn = t.ap;
    if (apOn)
      startAp();
    else
      stopAp();
  }
  if (t.connect)
    WiFi.begin(ROUTER, ROUTER_PASSWORD);
  if (apOn)
    dns.processNextRequest();
  server.handleClient();
  delay(1);
}
