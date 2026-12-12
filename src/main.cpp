/*
  =====================================================================
   ESP8266 WiFi Range Extender / Repeater  (NAPT bridge)
  =====================================================================

  এই ফার্মওয়্যার কী করে:
   1) আপনার বিদ্যমান WiFi রাউটারে (STA মোডে) কানেক্ট হয়
   2) সেই কানেকশনটা NAPT (Network Address/Port Translation) দিয়ে একটা
      নতুন AP (SoftAP)-এর মধ্য দিয়ে re-broadcast করে — অর্থাৎ extender-এর
      নতুন WiFi-তে যেসব ডিভাইস কানেক্ট হবে, তারা স্বাভাবিকভাবে ইন্টারনেট
      পাবে, ঠিক যেমন একটা হার্ডওয়্যার রেঞ্জ এক্সটেন্ডার/রিপিটার দেয়।
   3) প্রথমবার ফ্ল্যাশ করার পর (বা কনফিগ না থাকলে) একটা সেটআপ AP চালু
      করে, যেখানে ব্রাউজারে গিয়ে আপনি নিজের রাউটারের SSID/পাসওয়ার্ড ও
      extender-এর নতুন SSID/পাসওয়ার্ড বসিয়ে দিতে পারবেন।
   4) কনফিগ সেভ হয়ে যাওয়ার পর থেকে extender-এর AP গেটওয়ে (192.168.4.1)-তে
      একটা স্ট্যাটাস পেজ পাওয়া যাবে — লিংক স্ট্যাটাস, সিগনাল, কানেক্টেড
      ক্লায়েন্ট সংখ্যা, এবং চাইলে কনফিগ রিসেট করার বাটন।

  =====================================================================
   জরুরি Arduino IDE বোর্ড সেটিং (NAPT কাজ করার জন্য আবশ্যক)
  =====================================================================
   Tools > lwIP Variant  →  এমন একটা variant বাছুন যেটাতে NAT/IP-forward
   সাপোর্ট আছে (সাধারণত "v2 Higher Bandwidth" — কোনো "(no features)"
   লেখা variant এ NAPT কাজ করবে না)। যদি কম্পাইল করার সময়
   "ip_napt_init was not declared" এই ধরনের এরর পান, তাহলে lwIP variant
   পাল্টে আবার ট্রাই করুন।

   এটা যাচাই করার সবচেয়ে ভালো রেফারেন্স: Arduino IDE-তে
     File > Examples > ESP8266WiFi > WiFiRangeExtender
   — এই অফিসিয়াল উদাহরণটাই দেখিয়ে দেবে আপনার core ভার্সনে ঠিক কোন
   মেনু-অপশনের নাম কী।

   Tools > Flash Size → এমন একটা অপশন বাছুন যেখানে ফাইলসিস্টেমের জন্য
   জায়গা আছে, যেমন "4MB (FS:1MB OTA:~1019KB)" (কনফিগ সেভ করতে LittleFS
   লাগে, তাই অন্তত কিছুটা FS স্পেস দরকার)।

  =====================================================================
   হার্ডওয়্যার সীমাবদ্ধতা (এটা জেনে রাখা ভালো)
  =====================================================================
   - ESP8266-এর একটাই রেডিও, তাই AP ও STA দুটোকেই একই WiFi চ্যানেলে থাকতে
     হয় — SDK নিজে থেকেই AP-কে STA-এর চ্যানেলে সিঙ্ক করে দেয়, এটা নিয়ে
     আলাদা কোড লেখার দরকার নেই।
   - থ্রুপুট ডেডিকেটেড রেঞ্জ এক্সটেন্ডার হার্ডওয়্যারের তুলনায় কম হবে
     (একক-কোর, কম RAM) — হালকা ব্রাউজিং/IoT ডিভাইসের জন্য ঠিক আছে,
     ভারী স্ট্রিমিং/একাধিক ডিভাইসের জন্য প্রত্যাশা কম রাখুন।
  =====================================================================
*/

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <DNSServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>

extern "C" {
  #include "lwip/napt.h"
  #include "lwip/dns.h"
}

// ---- NAPT টেবিল সাইজ (স্ট্যান্ডার্ড ডিফল্ট) ----
#define NAPT_MAX_ENTRIES   1000
#define NAPT_MAX_PORTFWD   10

// ---- কনফিগ ফাইল ----
#define CONFIG_PATH "/config.json"

struct Config {
  String upstreamSsid;
  String upstreamPass;
  String apSsid;
  String apPass;
  bool valid = false;
} cfg;

ESP8266WebServer server(80);
DNSServer dnsServer;
bool setupMode = false;
unsigned long bootMillis = 0;

// =====================================================================
// কনফিগ লোড/সেভ/রিসেট
// =====================================================================
bool loadConfig() {
  if (!LittleFS.exists(CONFIG_PATH)) return false;
  File f = LittleFS.open(CONFIG_PATH, "r");
  if (!f) return false;
  StaticJsonDocument<512> doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) return false;

  cfg.upstreamSsid = doc["upstream_ssid"].as<String>();
  cfg.upstreamPass = doc["upstream_pass"].as<String>();
  cfg.apSsid       = doc["ap_ssid"].as<String>();
  cfg.apPass       = doc["ap_pass"].as<String>();
  cfg.valid = cfg.upstreamSsid.length() > 0 && cfg.apSsid.length() > 0;
  return cfg.valid;
}

void saveConfig() {
  StaticJsonDocument<512> doc;
  doc["upstream_ssid"] = cfg.upstreamSsid;
  doc["upstream_pass"] = cfg.upstreamPass;
  doc["ap_ssid"]       = cfg.apSsid;
  doc["ap_pass"]       = cfg.apPass;
  File f = LittleFS.open(CONFIG_PATH, "w");
  serializeJson(doc, f);
  f.close();
}

void clearConfig() {
  if (LittleFS.exists(CONFIG_PATH)) LittleFS.remove(CONFIG_PATH);
}

// =====================================================================
// HTML পেজ (PROGMEM, কোনো আলাদা LittleFS ফাইল লাগবে না)
// =====================================================================
const char SETUP_PAGE[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>WiFi Extender Setup</title>
<style>
body{font-family:sans-serif;background:#f4f6f8;margin:0;padding:20px}
.card{background:#fff;max-width:420px;margin:0 auto;padding:22px;border-radius:10px;
      box-shadow:0 2px 8px rgba(0,0,0,.1)}
h2{margin-top:0;color:#1a73e8}
label{display:block;margin:12px 0 4px;font-size:14px;color:#333}
input{width:100%;padding:9px;border:1px solid #ccc;border-radius:6px;box-sizing:border-box;font-size:14px}
button{margin-top:18px;width:100%;padding:11px;background:#1a73e8;color:#fff;border:0;
       border-radius:6px;font-size:15px;cursor:pointer}
button:hover{background:#1558b0}
small{color:#777}
</style></head><body>
<div class="card">
<h2>WiFi Range Extender — সেটআপ</h2>
<form action="/save" method="POST">
  <label>যে WiFi নেটওয়ার্ক এক্সটেন্ড করবেন (SSID)</label>
  <input name="u_ssid" required>
  <label>সেই নেটওয়ার্কের পাসওয়ার্ড</label>
  <input name="u_pass" type="password">
  <label>এক্সটেন্ডারের নতুন নেটওয়ার্কের নাম (SSID)</label>
  <input name="a_ssid" required value="MyExtender">
  <label>এক্সটেন্ডারের নতুন নেটওয়ার্কের পাসওয়ার্ড (অন্তত ৮ অক্ষর)</label>
  <input name="a_pass" type="password" minlength="8" required>
  <button type="submit">সেভ করে রিস্টার্ট করুন</button>
</form>
<p><small>রিস্টার্টের পর আপনার ফোন/ল্যাপটপ থেকে নতুন SSID-তে কানেক্ট করুন।</small></p>
</div></body></html>
)HTML";

// =====================================================================
// সেটআপ মোড (প্রথমবার, বা কনফিগ না থাকলে)
// =====================================================================
void startSetupMode() {
  setupMode = true;
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(IPAddress(192,168,4,1), IPAddress(192,168,4,1), IPAddress(255,255,255,0));
  WiFi.softAP("ESP-Extender-Setup", "setup1234"); // সেটআপ AP-এর নিজস্ব পাসওয়ার্ড

  dnsServer.start(53, "*", IPAddress(192,168,4,1)); // captive portal redirect

  server.on("/", HTTP_GET, [](){
    server.send(200, "text/html", SETUP_PAGE);
  });

  server.on("/save", HTTP_POST, [](){
    cfg.upstreamSsid = server.arg("u_ssid");
    cfg.upstreamPass = server.arg("u_pass");
    cfg.apSsid       = server.arg("a_ssid");
    cfg.apPass       = server.arg("a_pass");
    saveConfig();
    server.send(200, "text/html",
      "<html><body style='font-family:sans-serif;text-align:center;padding-top:40px'>"
      "<h3>সেভ হয়েছে। ৩ সেকেন্ডে রিস্টার্ট হচ্ছে...</h3></body></html>");
    delay(1500);
    ESP.restart();
  });

  // captive portal detection endpoints (iOS/Android/Windows)
  server.onNotFound([](){
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  });

  server.begin();
  Serial.println(F("[SETUP] AP চালু: ESP-Extender-Setup  →  http://192.168.4.1"));
}

// =====================================================================
// ব্রিজ মোড (NAPT) — কনফিগ থাকলে এটাই মূল অপারেশন
// =====================================================================
bool enableNapt() {
  err_t ret = ip_napt_init(NAPT_MAX_ENTRIES, NAPT_MAX_PORTFWD);
  if (ret == ERR_OK) {
    ret = ip_napt_enable_no(SOFTAP_IF, 1);   // SoftAP ইন্টারফেসে NAPT চালু
    if (ret == ERR_OK) {
      dns_setserver(0, (ip_addr_t*)WiFi.dnsIP(0));
    }
  }
  if (ret != ERR_OK) {
    Serial.println(F("[ERROR] NAPT init ব্যর্থ হয়েছে — lwIP Variant ঠিক আছে কিনা চেক করুন "
                      "(Tools > lwIP Variant > NAT/feature সহ variant বাছুন)।"));
    return false;
  }
  Serial.println(F("[OK] NAPT চালু হয়েছে — ব্রিজ এখন কাজ করছে"));
  return true;
}

bool connectUpstream() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(cfg.upstreamSsid.c_str(), cfg.upstreamPass.c_str());
  Serial.printf("[STA] কানেক্ট হচ্ছে: %s", cfg.upstreamSsid.c_str());

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(400);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println(F("[STA] কানেক্ট ব্যর্থ — আপস্ট্রিম SSID/পাসওয়ার্ড ভুল হতে পারে।"));
    return false;
  }
  Serial.print(F("[STA] কানেক্টেড, IP: "));
  Serial.println(WiFi.localIP());
  return true;
}

const char STATUS_PAGE_TOP[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="refresh" content="5">
<title>Extender Status</title>
<style>
body{font-family:sans-serif;background:#f4f6f8;margin:0;padding:20px}
.card{background:#fff;max-width:420px;margin:0 auto;padding:22px;border-radius:10px;
      box-shadow:0 2px 8px rgba(0,0,0,.1)}
h2{margin-top:0;color:#1a73e8}
.row{display:flex;justify-content:space-between;padding:7px 0;border-bottom:1px solid #eee;font-size:14px}
.ok{color:#188038;font-weight:600}
.bad{color:#d93025;font-weight:600}
button{margin-top:18px;width:100%;padding:11px;background:#d93025;color:#fff;border:0;
       border-radius:6px;font-size:15px;cursor:pointer}
</style></head><body><div class="card">
<h2>WiFi Range Extender</h2>
)HTML";

void handleStatus() {
  String html = FPSTR(STATUS_PAGE_TOP);
  bool linked = (WiFi.status() == WL_CONNECTED);

  html += "<div class='row'><span>আপস্ট্রিম নেটওয়ার্ক</span><span>" + cfg.upstreamSsid + "</span></div>";
  html += "<div class='row'><span>স্ট্যাটাস</span><span class='" + String(linked?"ok":"bad") + "'>" +
          (linked ? "কানেক্টেড ✓" : "ডিসকানেক্টেড ✗") + "</span></div>";
  if (linked) {
    html += "<div class='row'><span>সিগনাল (RSSI)</span><span>" + String(WiFi.RSSI()) + " dBm</span></div>";
    html += "<div class='row'><span>WAN IP</span><span>" + WiFi.localIP().toString() + "</span></div>";
  }
  html += "<div class='row'><span>এক্সটেন্ডার SSID</span><span>" + cfg.apSsid + "</span></div>";
  html += "<div class='row'><span>কানেক্টেড ক্লায়েন্ট</span><span>" + String(WiFi.softAPgetStationNum()) + "</span></div>";
  html += "<div class='row'><span>আপটাইম</span><span>" + String((millis()-bootMillis)/1000) + "s</span></div>";

  html += "<form action='/reset' method='POST' onsubmit=\"return confirm('কনফিগ রিসেট করে সেটআপ মোডে যাবে। নিশ্চিত?');\">"
          "<button type='submit'>কনফিগ রিসেট করুন</button></form>";
  html += "</div></body></html>";

  server.send(200, "text/html", html);
}

void startBridgeServer() {
  server.on("/", HTTP_GET, handleStatus);

  server.on("/api/status", HTTP_GET, [](){
    StaticJsonDocument<256> d;
    d["linked"]  = (WiFi.status() == WL_CONNECTED);
    d["rssi"]    = WiFi.RSSI();
    d["clients"] = WiFi.softAPgetStationNum();
    d["ap_ssid"] = cfg.apSsid;
    d["uptime_s"] = (millis()-bootMillis)/1000;
    String s; serializeJson(d, s);
    server.send(200, "application/json", s);
  });

  server.on("/reset", HTTP_POST, [](){
    clearConfig();
    server.send(200, "text/html",
      "<html><body style='font-family:sans-serif;text-align:center;padding-top:40px'>"
      "<h3>কনফিগ মুছে ফেলা হয়েছে। রিস্টার্ট হচ্ছে...</h3></body></html>");
    delay(1200);
    ESP.restart();
  });

  server.begin();
  Serial.println(F("[BRIDGE] স্ট্যাটাস পেজ: http://192.168.4.1 (extender নেটওয়ার্ক থেকে)"));
}

// =====================================================================
// setup() / loop()
// =====================================================================
void setup() {
  Serial.begin(115200);
  delay(200);
  bootMillis = millis();

  if (!LittleFS.begin()) {
    Serial.println(F("[WARN] LittleFS mount ব্যর্থ — ফরম্যাট করা হচ্ছে..."));
    LittleFS.format();
    LittleFS.begin();
  }

  if (loadConfig()) {
    Serial.println(F("[BOOT] কনফিগ পাওয়া গেছে — ব্রিজ মোডে যাচ্ছে।"));

    bool staOk = connectUpstream();

    // AP সবসময় চালু রাখি, যাতে আপস্ট্রিম সাময়িক ডাউন থাকলেও
    // স্ট্যাটাস পেজ/রিসেট অ্যাক্সেস করা যায়
    WiFi.softAPConfig(IPAddress(192,168,4,1), IPAddress(192,168,4,1), IPAddress(255,255,255,0));
    WiFi.softAP(cfg.apSsid.c_str(), cfg.apPass.c_str());

    if (staOk) {
      enableNapt();
    } else {
      Serial.println(F("[WARN] আপস্ট্রিমে কানেক্ট না হওয়ায় শুধু স্ট্যাটাস/রিসেট পেজ চালু থাকবে, "
                        "ইন্টারনেট ব্রিজ হবে না। লুপে আবার ট্রাই করা হবে।"));
    }

    startBridgeServer();
    setupMode = false;
  } else {
    Serial.println(F("[BOOT] কোনো কনফিগ নেই — সেটআপ মোডে যাচ্ছে।"));
    startSetupMode();
  }
}

unsigned long lastRetry = 0;

void loop() {
  if (setupMode) {
    dnsServer.processNextRequest();
    server.handleClient();
    return;
  }

  server.handleClient();

  // আপস্ট্রিম ডিসকানেক্ট হয়ে গেলে প্রতি ৩০ সেকেন্ডে রিকানেক্ট চেষ্টা
  if (WiFi.status() != WL_CONNECTED && millis() - lastRetry > 30000) {
    lastRetry = millis();
    Serial.println(F("[STA] রিকানেক্ট চেষ্টা করা হচ্ছে..."));
    WiFi.reconnect();
  }
}
