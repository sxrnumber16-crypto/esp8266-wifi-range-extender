/*
  =====================================================================
   ESP8266 WiFi Range Extender / Repeater  (NAPT bridge)
  =====================================================================

  এই ফার্মওয়্যার কী করে:
   1) প্রথমবার বুট হলে সেটআপ AP চালু হয় (ESP-Extender-Setup /
      setup1234)। 192.168.4.1 খুললেই চারপাশের WiFi নেটওয়ার্ক স্ক্যান
      হয়ে লিস্ট আসে — যেটা এক্সটেন্ড করবেন সেটা সিলেক্ট করে শুধু
      পাসওয়ার্ড দিলেই হবে, SSID হাতে লিখতে হয় না।
   2) এরপর ডিভাইসটা সেই WiFi-তে (STA) কানেক্ট হয়ে NAPT দিয়ে একটা
      নতুন AP-এর মাধ্যমে re-broadcast করে — প্রপার রেঞ্জ
      এক্সটেন্ডারের মতো। এক্সটেন্ডারের নাম ডিফল্টভাবে
      "<আপনার WiFi>_EXT" আর পাসওয়ার্ড রাউটারেরটাই থাকে
      (সেটআপ পেজের Advanced অপশনে বদলানো যায়)।
   3) ব্রিজ মোডে 192.168.4.1-এ লাইভ ড্যাশবোর্ড: লিংক স্ট্যাটাস,
      সিগনাল, কানেক্টেড ক্লায়েন্ট, আপটাইম, কনফিগ রিসেট।

  বিল্ড নোট: NAPT-এর জন্য lwIP v2 Higher Bandwidth variant আবশ্যক
  (platformio.ini-তে build_flags দিয়ে সেট করা আছে; Arduino IDE-তে
  Tools > lwIP Variant থেকে বাছতে হবে, "(no features)" নয়)।
  Flash layout-এ LittleFS-এর জায়গা থাকতে হবে (4MB বোর্ডে
  eagle.flash.4m2m.ld ব্যবহার করা হয়েছে)।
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
  #include "user_interface.h"   // softAP station list (MAC/IP)
}

// ---- NAPT টেবিল সাইজ (স্ট্যান্ডার্ড ডিফল্ট) ----
#define NAPT_MAX_ENTRIES   1000
#define NAPT_MAX_PORTFWD   10

// ---- কনফিগ ফাইল ----
#define CONFIG_PATH "/config.json"
#define SETUP_AP_SSID "ESP-Extender-Setup"
#define SETUP_AP_PASS "setup1234"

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
bool naptEnabled = false;
bool naptInited = false;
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
// শেয়ার্ড ডিজাইন (সেটআপ + ড্যাশবোর্ড দুটোতেই একই লুক)
// =====================================================================
const char PAGE_CSS[] PROGMEM = R"CSS(
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0;min-height:100vh;font-family:-apple-system,'Segoe UI',Roboto,'Noto Sans Bengali',sans-serif;
 background:radial-gradient(900px 500px at 85% -10%,#2b3a8f 0,transparent 60%),
            radial-gradient(700px 500px at -10% 110%,#0e5f6e 0,transparent 55%),
            linear-gradient(160deg,#0b1026,#101736 55%,#0b1026);
 color:#eef1ff;padding:22px 14px 40px}
.wrap{max-width:460px;margin:0 auto}
.brand{display:flex;align-items:center;gap:12px;margin:6px 2px 18px}
.logo{width:46px;height:46px;border-radius:14px;flex:0 0 auto;display:flex;align-items:center;justify-content:center;
 background:linear-gradient(135deg,#22d3ee,#818cf8);box-shadow:0 8px 24px rgba(56,130,246,.45)}
.logo svg{width:26px;height:26px;stroke:#fff;fill:none;stroke-width:2.2;stroke-linecap:round}
.brand h1{font-size:19px;margin:0;letter-spacing:.2px}
.brand p{margin:2px 0 0;font-size:12.5px;color:#9aa7d4}
.card{background:rgba(255,255,255,.06);border:1px solid rgba(255,255,255,.12);border-radius:20px;
 padding:18px;backdrop-filter:blur(10px);box-shadow:0 18px 40px rgba(0,0,0,.35);margin-bottom:14px}
.card h2{font-size:14px;margin:0 0 4px;color:#c7d2fe;text-transform:uppercase;letter-spacing:1.2px}
.card .sub{font-size:13px;color:#9aa7d4;margin:0 0 14px}
label{display:block;font-size:13px;color:#c7d2fe;margin:14px 0 6px}
input[type=text],input[type=password]{width:100%;padding:13px 44px 13px 14px;font-size:15px;color:#fff;
 background:rgba(0,0,0,.28);border:1.5px solid rgba(255,255,255,.16);border-radius:13px;outline:none}
input:focus{border-color:#38bdf8;box-shadow:0 0 0 3px rgba(56,189,248,.25)}
input::placeholder{color:#64748f}
.pwwrap{position:relative}
.eye{position:absolute;right:6px;top:50%;transform:translateY(-50%);background:none;border:0;color:#9aa7d4;
 font-size:12px;padding:8px;cursor:pointer}
.btn{width:100%;padding:15px;border:0;border-radius:14px;font-size:16px;font-weight:700;cursor:pointer;color:#fff;
 background:linear-gradient(135deg,#06b6d4,#6366f1);box-shadow:0 10px 26px rgba(79,70,229,.45);margin-top:18px}
.btn:active{transform:scale(.985)}
.btn:disabled{opacity:.45;box-shadow:none}
.btn.danger{background:linear-gradient(135deg,#e11d48,#9f1239);box-shadow:0 10px 26px rgba(225,29,72,.35)}
.btn.ghost{background:rgba(255,255,255,.08);border:1px solid rgba(255,255,255,.18);box-shadow:none;font-size:14px;padding:12px}
.note{font-size:12.5px;color:#8b98c4;text-align:center;margin:14px 6px 0;line-height:1.6}
)CSS";

// =====================================================================
// সেটআপ পেজ — স্ক্যান করে নেটওয়ার্ক সিলেক্ট, শুধু পাসওয়ার্ড
// =====================================================================
const char SETUP_PAGE_HEAD[] PROGMEM = R"HTML(
<!doctype html><html lang="bn"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>WiFi Extender — সেটআপ</title><style>)HTML";
const char SETUP_PAGE_BODY[] PROGMEM = R"HTML(
.net{display:flex;align-items:center;gap:12px;width:100%;text-align:left;cursor:pointer;color:#eef1ff;
 background:rgba(0,0,0,.22);border:1.5px solid rgba(255,255,255,.1);border-radius:15px;padding:13px 14px;margin:0 0 9px}
.net:hover{border-color:rgba(56,189,248,.55)}
.net.sel{border-color:#38bdf8;background:rgba(56,189,248,.14);box-shadow:0 0 0 3px rgba(56,189,248,.18)}
.net .nm{flex:1;min-width:0}
.net .nm b{display:block;font-size:15px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.net .nm span{font-size:12px;color:#8b98c4}
.bars{display:flex;align-items:flex-end;gap:2.5px;height:18px;flex:0 0 auto}
.bars i{width:4px;border-radius:2px;background:rgba(255,255,255,.18)}
.bars i.on{background:linear-gradient(180deg,#22d3ee,#818cf8)}
.bars i:nth-child(1){height:5px}.bars i:nth-child(2){height:9px}
.bars i:nth-child(3){height:13px}.bars i:nth-child(4){height:18px}
.lock{font-size:13px;color:#9aa7d4;flex:0 0 auto}
.spin{width:34px;height:34px;margin:22px auto 10px;border-radius:50%;
 border:3.5px solid rgba(255,255,255,.15);border-top-color:#38bdf8;animation:sp .8s linear infinite}
@keyframes sp{to{transform:rotate(360deg)}}
.center{text-align:center;color:#9aa7d4;font-size:14px;padding:8px 0 16px}
.rowhead{display:flex;align-items:center;justify-content:space-between}
.rescan{background:rgba(255,255,255,.08);border:1px solid rgba(255,255,255,.18);color:#c7d2fe;
 border-radius:10px;padding:7px 13px;font-size:13px;cursor:pointer}
details{margin-top:16px;border-top:1px solid rgba(255,255,255,.1);padding-top:12px}
summary{cursor:pointer;font-size:13.5px;color:#9aa7d4}
.hiddenlink{display:block;text-align:center;margin-top:14px;font-size:13px;color:#7dd3fc;cursor:pointer}
.err{display:none;background:rgba(225,29,72,.16);border:1px solid rgba(225,29,72,.5);color:#fecdd3;
 border-radius:12px;padding:11px 13px;font-size:13.5px;margin-top:14px}
</style></head><body><div class="wrap">
<div class="brand"><div class="logo"><svg viewBox="0 0 24 24" width="26" height="26"><path d="M2.5 9a15 15 0 0 1 19 0"/><path d="M5.5 12.5a10.5 10.5 0 0 1 13 0"/><path d="M8.6 16a6 6 0 0 1 6.8 0"/><circle cx="12" cy="19.4" r="1.15" fill="#fff" stroke="none"/></svg></div>
<div><h1>WiFi Range Extender</h1><p>সেটআপ — ১ মিনিটেই হয়ে যাবে</p></div></div>

<form action="/save" method="POST" id="f">
<div class="card">
 <div class="rowhead"><h2>১ · আপনার WiFi বাছুন</h2>
 <button type="button" class="rescan" id="rescan" style="display:none">↻ আবার স্ক্যান</button></div>
 <p class="sub">যেটা এক্সটেন্ড করবেন, লিস্ট থেকে সেটায় ট্যাপ করুন।</p>
 <div id="list"><div class="spin"></div><div class="center">WiFi খুঁজছি…</div></div>
 <a class="hiddenlink" id="manualToggle">নেটওয়ার্ক লিস্টে নেই? (hidden SSID) — হাতে লিখুন</a>
 <div id="manual" style="display:none">
   <label>নেটওয়ার্কের নাম (SSID)</label>
   <input type="text" id="manualSsid" maxlength="32" placeholder="SSID লিখুন" autocomplete="off">
 </div>
</div>

<div class="card" id="passCard" style="display:none">
 <h2>২ · পাসওয়ার্ড দিন</h2>
 <p class="sub" id="selName"></p>
 <label id="passLabel">WiFi পাসওয়ার্ড</label>
 <div class="pwwrap"><input type="password" name="u_pass" id="uPass" maxlength="63"
   placeholder="রাউটারের পাসওয়ার্ড" autocomplete="off">
 <button type="button" class="eye" data-t="uPass">দেখুন</button></div>
 <label>এক্সটেন্ডারের নাম — নিজের ইচ্ছামতো যেকোনো নাম দিন</label>
 <input type="text" name="a_ssid" id="aSsid" maxlength="32" autocomplete="off"
   placeholder="যেমন: Salman_Extender">
 <details><summary>Advanced — এক্সটেন্ডারের পাসওয়ার্ড বদলান</summary>
   <label>এক্সটেন্ডারের পাসওয়ার্ড (খালি রাখলে রাউটারেরটাই থাকবে)</label>
   <div class="pwwrap"><input type="password" name="a_pass" id="aPass" maxlength="63"
     placeholder="অন্তত ৮ অক্ষর" autocomplete="off">
   <button type="button" class="eye" data-t="aPass">দেখুন</button></div>
 </details>
 <div class="err" id="err"></div>
 <button class="btn" type="submit" id="go">কানেক্ট করুন →</button>
 <p class="note">সেভ হয়ে ডিভাইস রিস্টার্ট হবে। তারপর নতুন এক্সটেন্ডার
 নেটওয়ার্কে কানেক্ট করে ইন্টারনেট ব্যবহার করুন।</p>
</div>
<input type="hidden" name="u_ssid" id="uSsid">
</form></div>
<script>
var sel=null,selSecure=true;
function bars(r){var n=r>=-55?4:r>=-65?3:r>=-75?2:1,h='<span class="bars">';
 for(var i=1;i<=4;i++)h+='<i class="'+(i<=n?'on':'')+'"></i>';return h+'</span>';}
function pct(r){return Math.max(0,Math.min(100,2*(r+100)));}
function pick(ssid,secure,el){
 sel=ssid;selSecure=secure;
 var all=document.querySelectorAll('.net');
 for(var i=0;i<all.length;i++)all[i].classList.remove('sel');
 if(el)el.classList.add('sel');
 document.getElementById('uSsid').value=ssid;
 document.getElementById('selName').textContent='“'+ssid+'” — এই নেটওয়ার্কটাই এক্সটেন্ড হবে।';
 document.getElementById('aSsid').value=(ssid+'_EXT').slice(0,32);
 document.getElementById('passLabel').textContent=secure?'WiFi পাসওয়ার্ড':'এই নেটওয়ার্কে পাসওয়ার্ড নেই (open)';
 document.getElementById('uPass').placeholder=secure?'রাউটারের পাসওয়ার্ড':'খালি রাখুন';
 document.getElementById('passCard').style.display='block';
 document.getElementById('passCard').scrollIntoView({behavior:'smooth',block:'nearest'});
 if(secure)setTimeout(function(){document.getElementById('uPass').focus();},350);
}
function render(nets){
 var box=document.getElementById('list');box.innerHTML='';
 if(!nets.length){box.innerHTML='<div class="center">কোনো নেটওয়ার্ক পাওয়া যায়নি।<br>রাউটারের কাছাকাছি গিয়ে আবার স্ক্যান করুন।</div>';}
 nets.forEach(function(n){
  var b=document.createElement('button');b.type='button';b.className='net';
  var nm=document.createElement('span');nm.className='nm';
  var t=document.createElement('b');t.textContent=n.ssid;
  var s=document.createElement('span');
  s.textContent=pct(n.rssi)+'% সিগনাল · চ্যানেল '+n.channel+(n.secure?'':' · open');
  nm.appendChild(t);nm.appendChild(s);
  b.innerHTML=bars(n.rssi);b.appendChild(nm);
  var lk=document.createElement('span');lk.className='lock';lk.textContent=n.secure?'🔒':'';
  b.appendChild(lk);
  b.onclick=function(){pick(n.ssid,n.secure,b);};
  box.appendChild(b);
 });
 document.getElementById('rescan').style.display='block';
}
function scan(){
 var box=document.getElementById('list');
 box.innerHTML='<div class="spin"></div><div class="center">WiFi খুঁজছি…</div>';
 document.getElementById('rescan').style.display='none';
 (function poll(){
  fetch('/api/scan').then(function(r){return r.json();}).then(function(d){
   if(d.scanning){setTimeout(poll,900);}
   else render(d.networks||[]);
  }).catch(function(){setTimeout(poll,1200);});
 })();
}
document.getElementById('rescan').onclick=scan;
document.getElementById('manualToggle').onclick=function(){
 var m=document.getElementById('manual');
 m.style.display=m.style.display=='none'?'block':'none';
 if(m.style.display=='block')document.getElementById('manualSsid').focus();
};
document.getElementById('manualSsid').addEventListener('input',function(){
 if(this.value.trim())pick(this.value.trim(),true,null);
});
document.querySelectorAll('.eye').forEach(function(b){
 b.onclick=function(){var i=document.getElementById(b.dataset.t);
  i.type=i.type=='password'?'text':'password';
  b.textContent=i.type=='password'?'দেখুন':'লুকান';};
});
document.getElementById('f').addEventListener('submit',function(e){
 var err=document.getElementById('err');err.style.display='none';
 var up=document.getElementById('uPass').value;
 var ap=document.getElementById('aPass').value;
 function bad(m){e.preventDefault();err.textContent=m;err.style.display='block';}
 if(!sel)return bad('আগে লিস্ট থেকে আপনার WiFi নেটওয়ার্কটা বাছুন।');
 if(!document.getElementById('aSsid').value.trim())return bad('এক্সটেন্ডারের একটা নাম দিন।');
 if(selSecure&&up.length<1)return bad('WiFi পাসওয়ার্ডটা দিন।');
 if(ap&&ap.length<8)return bad('এক্সটেন্ডারের পাসওয়ার্ড অন্তত ৮ অক্ষরের হতে হবে।');
 if(!ap&&up.length<8)return bad('এক্সটেন্ডারের পাসওয়ার্ড রাউটারেরটা হবে — সেটা ৮ অক্ষরের কম। Advanced-এ গিয়ে আলাদা পাসওয়ার্ড দিন।');
 var go=document.getElementById('go');go.disabled=true;go.textContent='সেভ হচ্ছে…';
});
scan();
</script></body></html>
)HTML";

// পেজ পাঠাই টুকরো টুকরো করে সরাসরি flash থেকে (sendContent_P)।
// বড় String বানিয়ে CSS replace করতে গেলে ব্রিজ মোডে heap কম
// থাকায় replace নীরবে ব্যর্থ হচ্ছিল — ড্যাশবোর্ড style ছাড়া
// আসছিল। এই পদ্ধতিতে বড় allocation লাগে না।
void sendPage(const char* head, const char* body) {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");
  server.sendContent_P(head);
  server.sendContent_P(PAGE_CSS);
  server.sendContent_P(body);
  server.sendContent("");
}

// ছোট স্ট্যাটাস পেজ (সেভ/রিসেটের পর)
void sendMiniPage(int code, const String& title, const String& body) {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(code, "text/html", "");
  server.sendContent(F("<!doctype html><html lang=\"bn\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>"));
  server.sendContent(title);
  server.sendContent(F("</title><style>"));
  server.sendContent_P(PAGE_CSS);
  server.sendContent(F(".big{font-size:52px;text-align:center;margin:14px 0 4px}"
    ".card{text-align:center}.card h2{font-size:19px;text-transform:none;letter-spacing:0;color:#fff}"
    ".card p{color:#9aa7d4;font-size:14.5px;line-height:1.7}</style></head>"
    "<body><div class=\"wrap\"><div class=\"card\">"));
  server.sendContent(body);
  server.sendContent(F("</div></div></body></html>"));
  server.sendContent("");
}

// =====================================================================
// WiFi স্ক্যান API — async স্ক্যান, RSSI অনুযায়ী সাজানো, ডুপ্লিকেট বাদ
// =====================================================================
void handleScan() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) {
    server.send(200, "application/json", "{\"scanning\":true}");
    return;
  }
  if (n == WIFI_SCAN_FAILED) {          // এখনো স্ক্যান শুরু হয়নি
    WiFi.scanNetworks(true);            // async শুরু
    server.send(200, "application/json", "{\"scanning\":true}");
    return;
  }
  // স্ক্যান শেষ — সবচেয়ে শক্তিশালীটা রেখে SSID ডুপ্লিকেট বাদ দিই
  struct Net { String ssid; int rssi; int channel; bool secure; };
  Net nets[32]; int count = 0;
  for (int i = 0; i < n && count < 32; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;                    // hidden
    if (ssid == SETUP_AP_SSID) continue;                 // নিজের সেটআপ AP
    int rssi = WiFi.RSSI(i);
    int dup = -1;
    for (int j = 0; j < count; j++) if (nets[j].ssid == ssid) { dup = j; break; }
    if (dup >= 0) {
      if (rssi > nets[dup].rssi) {
        nets[dup].rssi = rssi;
        nets[dup].channel = WiFi.channel(i);
        nets[dup].secure = WiFi.encryptionType(i) != ENC_TYPE_NONE;
      }
      continue;
    }
    nets[count++] = { ssid, rssi, WiFi.channel(i),
                      WiFi.encryptionType(i) != ENC_TYPE_NONE };
  }
  WiFi.scanDelete();
  // RSSI বেশি থেকে কম সাজাই
  for (int i = 0; i < count; i++)
    for (int j = i + 1; j < count; j++)
      if (nets[j].rssi > nets[i].rssi) { Net t = nets[i]; nets[i] = nets[j]; nets[j] = t; }

  DynamicJsonDocument doc(4096);
  doc["scanning"] = false;
  JsonArray arr = doc.createNestedArray("networks");
  for (int i = 0; i < count; i++) {
    JsonObject o = arr.createNestedObject();
    o["ssid"] = nets[i].ssid;
    o["rssi"] = nets[i].rssi;
    o["channel"] = nets[i].channel;
    o["secure"] = nets[i].secure;
  }
  String out; serializeJson(doc, out);
  server.send(200, "application/json", out);
}

// =====================================================================
// সেটআপ মোড (প্রথমবার, বা কনফিগ না থাকলে)
// =====================================================================
void startSetupMode() {
  setupMode = true;
  WiFi.mode(WIFI_AP_STA);               // স্ক্যানের জন্য STA-ও লাগে
  WiFi.disconnect();
  WiFi.softAPConfig(IPAddress(192,168,4,1), IPAddress(192,168,4,1),
                    IPAddress(255,255,255,0));
  WiFi.softAP(SETUP_AP_SSID, SETUP_AP_PASS);

  dnsServer.start(53, "*", IPAddress(192,168,4,1)); // captive portal

  server.on("/", HTTP_GET, [](){
    sendPage(SETUP_PAGE_HEAD, SETUP_PAGE_BODY);
  });

  server.on("/api/scan", HTTP_GET, handleScan);

  server.on("/save", HTTP_POST, [](){
    cfg.upstreamSsid = server.arg("u_ssid");
    cfg.upstreamPass = server.arg("u_pass");
    cfg.apSsid       = server.arg("a_ssid");
    cfg.apPass       = server.arg("a_pass");
    if (cfg.apSsid.length() == 0)
      cfg.apSsid = (cfg.upstreamSsid + "_EXT").substring(0, 32);
    if (cfg.apPass.length() == 0) cfg.apPass = cfg.upstreamPass;

    if (cfg.upstreamSsid.length() == 0 || cfg.apPass.length() < 8) {
      sendMiniPage(400, "ভুল হয়েছে",
        "<div class=\"big\">⚠️</div><h2>কিছু একটা ঠিক নেই</h2>"
        "<p>নেটওয়ার্ক সিলেক্ট করা হয়নি, অথবা এক্সটেন্ডারের পাসওয়ার্ড "
        "৮ অক্ষরের কম।</p><a href=\"/\" style=\"color:#7dd3fc\">← আবার চেষ্টা করুন</a>");
      return;
    }
    saveConfig();
    sendMiniPage(200, "সেভ হয়েছে",
      "<div class=\"big\">✅</div><h2>সেভ হয়েছে!</h2>"
      "<p>ডিভাইস রিস্টার্ট হচ্ছে। একটু পর ফোনের WiFi লিস্টে "
      "নতুন এক্সটেন্ডার নেটওয়ার্কটা দেখতে পাবেন — তাতে কানেক্ট "
      "করলেই ইন্টারনেট চলবে।</p>");
    delay(1500);
    ESP.restart();
  });

  // captive portal detection endpoints (iOS/Android/Windows)
  server.onNotFound([](){
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  });

  server.begin();
  Serial.println(F("[SETUP] AP চালু: " SETUP_AP_SSID " → http://192.168.4.1"));
}

// =====================================================================
// ব্রিজ মোড (NAPT) — কনফিগ থাকলে এটাই মূল অপারেশন
// =====================================================================
// ফোন/ক্লায়েন্টদের আসল DNS সার্ভারটা DHCP দিয়ে জানিয়ে দিই।
// এটা না করলে DHCP ডিফল্টভাবে DNS হিসেবে 192.168.4.1 দেয়, যেখানে
// কোনো DNS সার্ভার নেই — ফোন কানেক্ট হলেও ওয়েবসাইটের ঠিকানা
// খুঁজে পায় না, ফলে "ইন্টারনেট নেই" দেখায়। (অফিসিয়াল
// WiFiRangeExtender উদাহরণের একই পদ্ধতি।)
void offerDnsToClients() {
  IPAddress dns = WiFi.dnsIP(0);
  if (dns == IPAddress(0, 0, 0, 0)) dns = IPAddress(8, 8, 8, 8);
  WiFi.softAPDhcpServer().setDns(dns);
  ip_addr_t dnsAddr;
  IP_ADDR4(&dnsAddr, dns[0], dns[1], dns[2], dns[3]);
  dns_setserver(0, &dnsAddr);
  Serial.print(F("[DNS] ক্লায়েন্টদের DNS দেওয়া হলো: "));
  Serial.println(dns);
}

bool enableNapt() {
  err_t ret = ERR_OK;
  if (!naptInited) {
    ret = ip_napt_init(NAPT_MAX_ENTRIES, NAPT_MAX_PORTFWD);
    if (ret == ERR_OK) naptInited = true;
  }
  if (ret == ERR_OK) ret = ip_napt_enable_no(SOFTAP_IF, 1);
  if (ret != ERR_OK) {
    Serial.println(F("[ERROR] NAPT চালু ব্যর্থ — lwIP variant চেক করুন"));
    naptEnabled = false;
    return false;
  }
  naptEnabled = true;
  Serial.println(F("[OK] NAPT চালু — ব্রিজ কাজ করছে"));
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
    Serial.println(F("[STA] কানেক্ট ব্যর্থ — SSID/পাসওয়ার্ড ভুল হতে পারে"));
    return false;
  }
  Serial.print(F("[STA] কানেক্টেড, IP: "));
  Serial.println(WiFi.localIP());
  return true;
}

// =====================================================================
// ড্যাশবোর্ড — লাইভ স্ট্যাটাস, পেজ রিলোড ছাড়াই আপডেট হয়
// =====================================================================
const char DASH_PAGE_HEAD[] PROGMEM = R"HTML(
<!doctype html><html lang="bn"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>WiFi Extender — ড্যাশবোর্ড</title><style>)HTML";
const char DASH_PAGE_BODY[] PROGMEM = R"HTML(
.hero{text-align:center;padding:26px 18px 20px}
.dot{width:15px;height:15px;border-radius:50%;margin:0 auto 12px;background:#64748b}
.dot.ok{background:#34d399;box-shadow:0 0 0 0 rgba(52,211,153,.55);animation:pl 2s infinite}
.dot.bad{background:#fb7185;box-shadow:0 0 0 0 rgba(251,113,133,.55);animation:pl 1.2s infinite}
@keyframes pl{70%{box-shadow:0 0 0 15px transparent}100%{box-shadow:0 0 0 0 transparent}}
.hero h2{font-size:22px;text-transform:none;letter-spacing:0;color:#fff;margin:0}
.hero p{color:#9aa7d4;font-size:14px;margin:7px 0 0;line-height:1.6}
.sig{display:flex;align-items:flex-end;justify-content:center;gap:5px;height:44px;margin:18px 0 6px}
.sig i{width:13px;border-radius:4px;background:rgba(255,255,255,.14);transition:background .4s}
.sig i.on{background:linear-gradient(180deg,#22d3ee,#818cf8)}
.sig i:nth-child(1){height:11px}.sig i:nth-child(2){height:20px}
.sig i:nth-child(3){height:30px}.sig i:nth-child(4){height:42px}
.siglabel{font-size:13px;color:#8b98c4}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:11px}
.stat{background:rgba(0,0,0,.22);border:1px solid rgba(255,255,255,.09);border-radius:16px;padding:14px}
.stat .k{font-size:11.5px;color:#8b98c4;text-transform:uppercase;letter-spacing:1px;margin-bottom:5px}
.stat .v{font-size:16.5px;font-weight:700;word-break:break-all}
.stat .v small{font-size:12.5px;color:#9aa7d4;font-weight:400}
.dev{display:flex;align-items:center;gap:11px;background:rgba(0,0,0,.22);
 border:1px solid rgba(255,255,255,.09);border-radius:14px;padding:11px 13px;margin:0 0 8px}
.dev .ic{width:34px;height:34px;border-radius:10px;flex:0 0 auto;display:flex;align-items:center;
 justify-content:center;background:linear-gradient(135deg,rgba(34,211,238,.25),rgba(129,140,248,.25));font-size:16px}
.dev b{display:block;font-size:14px;font-family:ui-monospace,Menlo,Consolas,monospace;letter-spacing:.3px}
.dev span{font-size:12.5px;color:#8b98c4}
.empty{color:#8b98c4;font-size:14px;text-align:center;padding:12px 0}
</style></head><body><div class="wrap">
<div class="brand"><div class="logo"><svg viewBox="0 0 24 24" width="26" height="26"><path d="M2.5 9a15 15 0 0 1 19 0"/><path d="M5.5 12.5a10.5 10.5 0 0 1 13 0"/><path d="M8.6 16a6 6 0 0 1 6.8 0"/><circle cx="12" cy="19.4" r="1.15" fill="#fff" stroke="none"/></svg></div>
<div><h1>WiFi Range Extender</h1><p>লাইভ ড্যাশবোর্ড</p></div></div>

<div class="card hero">
 <div class="dot" id="dot"></div>
 <h2 id="state">চেক হচ্ছে…</h2>
 <p id="stateSub"></p>
 <div class="sig" id="sig"><i></i><i></i><i></i><i></i></div>
 <div class="siglabel" id="sigLabel"></div>
</div>

<div class="card">
 <div class="grid">
  <div class="stat"><div class="k">আপস্ট্রিম WiFi</div><div class="v" id="up">—</div></div>
  <div class="stat"><div class="k">এক্সটেন্ডার নেটওয়ার্ক</div><div class="v" id="ap">—</div></div>
  <div class="stat"><div class="k">কানেক্টেড ডিভাইস</div><div class="v" id="clients">—</div></div>
  <div class="stat"><div class="k">চ্যানেল</div><div class="v" id="chan">—</div></div>
  <div class="stat"><div class="k">WAN IP</div><div class="v" id="wan">—</div></div>
  <div class="stat"><div class="k">আপটাইম</div><div class="v" id="uptime">—</div></div>
  <div class="stat"><div class="k">ইন্টারনেট ব্রিজ (NAPT)</div><div class="v" id="napt">—</div></div>
  <div class="stat"><div class="k">DNS সার্ভার</div><div class="v" id="dns">—</div></div>
 </div>
</div>

<div class="card">
 <h2>কানেক্টেড ডিভাইস</h2>
 <p class="sub">এক্সটেন্ডার নেটওয়ার্কে এখন যারা কানেক্টেড আছে (MAC ও IP)।</p>
 <div id="devlist"><div class="empty">লোড হচ্ছে…</div></div>
</div>

<div class="card">
 <h2>নাম / পাসওয়ার্ড বদলান</h2>
 <p class="sub">রিসেট ছাড়াই বদলানো যাবে — সেভ হলে ডিভাইস একবার রিস্টার্ট হবে, আপস্ট্রিম সেটিংস আগের মতোই থাকবে।</p>
 <form action="/settings" method="POST"
   onsubmit="return confirm('নতুন সেটিংস সেভ হয়ে ডিভাইস রিস্টার্ট হবে। নিশ্চিত?');">
  <label>এক্সটেন্ডারের নাম</label>
  <input type="text" name="a_ssid" id="setSsid" maxlength="32" autocomplete="off">
  <label>এক্সটেন্ডারের নতুন পাসওয়ার্ড (খালি রাখলে আগেরটাই থাকবে)</label>
  <div class="pwwrap"><input type="password" name="a_pass" maxlength="63"
    placeholder="অন্তত ৮ অক্ষর" autocomplete="off">
  <button type="button" class="eye" onclick="var i=this.previousElementSibling;i.type=i.type=='password'?'text':'password';this.textContent=i.type=='password'?'দেখুন':'লুকান';">দেখুন</button></div>
  <label>রাউটারের পাসওয়ার্ড বদলে থাকলে নতুনটা দিন (না বদলালে খালি রাখুন)</label>
  <div class="pwwrap"><input type="password" name="u_pass" maxlength="63"
    placeholder="খালি রাখুন" autocomplete="off">
  <button type="button" class="eye" onclick="var i=this.previousElementSibling;i.type=i.type=='password'?'text':'password';this.textContent=i.type=='password'?'দেখুন':'লুকান';">দেখুন</button></div>
  <button class="btn" type="submit">সেভ করুন</button>
 </form>
</div>

<div class="card">
 <h2>ডিভাইস রিস্টার্ট</h2>
 <p class="sub">কোনো সেটিংস মুছবে না — শুধু ডিভাইসটা একবার রিস্টার্ট হবে, কয়েক সেকেন্ডে আবার চালু হয়ে যাবে।</p>
 <form action="/restart" method="POST"
   onsubmit="return confirm('ডিভাইস রিস্টার্ট হবে। নিশ্চিত?');">
  <button class="btn ghost" type="submit" style="margin-top:4px">↻ এখনই রিস্টার্ট করুন</button>
 </form>
</div>

<div class="card">
 <h2>নেটওয়ার্ক বদলাবেন?</h2>
 <p class="sub">রিসেট করলে সেভ করা কনফিগ মুছে ডিভাইস আবার সেটআপ মোডে যাবে — তখন নতুন করে স্ক্যান করে নেটওয়ার্ক বাছতে পারবেন।</p>
 <form action="/reset" method="POST"
   onsubmit="return confirm('কনফিগ রিসেট করে সেটআপ মোডে যাবে। নিশ্চিত?');">
  <button class="btn danger" type="submit" style="margin-top:4px">কনফিগ রিসেট করুন</button>
 </form>
</div>
<p class="note">প্রতি ৩ সেকেন্ডে নিজে নিজে আপডেট হয়</p>
</div>
<script>
function fmtUp(s){var d=Math.floor(s/86400),h=Math.floor(s%86400/3600),
 m=Math.floor(s%3600/60),x=s%60;
 if(d)return d+' দিন '+h+' ঘণ্টা';if(h)return h+' ঘণ্টা '+m+' মিনিট';
 if(m)return m+' মিনিট '+x+' সেকেন্ড';return x+' সেকেন্ড';}
function set(id,v){document.getElementById(id).textContent=v;}
function tick(){
 fetch('/api/status').then(function(r){return r.json();}).then(function(d){
  var dot=document.getElementById('dot');
  dot.className='dot '+(d.linked?'ok':'bad');
  set('state',d.linked?'ইন্টারনেট চলছে':'আপস্ট্রিম ডিসকানেক্টেড');
  set('stateSub',d.linked
    ?'“'+d.upstream_ssid+'” থেকে ব্রিজ হয়ে “'+d.ap_ssid+'” নেটওয়ার্কে ইন্টারনেট যাচ্ছে।'
    :'রাউটারের সঙ্গে কানেকশন নেই — নিজে নিজে আবার চেষ্টা চলছে। পাসওয়ার্ড বদলে থাকলে নিচ থেকে রিসেট করুন।');
  var n=!d.linked?0:d.rssi>=-55?4:d.rssi>=-65?3:d.rssi>=-75?2:1;
  var bars=document.querySelectorAll('#sig i');
  for(var i=0;i<4;i++)bars[i].className=i<n?'on':'';
  set('sigLabel',d.linked?('সিগনাল '+Math.max(0,Math.min(100,2*(d.rssi+100)))+'% · '+d.rssi+' dBm'):'সিগনাল নেই');
  set('up',d.upstream_ssid);set('ap',d.ap_ssid);
  if(!nameFilled){document.getElementById('setSsid').value=d.ap_ssid;nameFilled=true;}
  set('clients',d.clients+' টি');set('chan',d.channel||'—');
  set('wan',d.linked?d.wan_ip:'—');set('uptime',fmtUp(d.uptime_s));
  set('napt',d.napt?'চালু ✓':'বন্ধ ✗');set('dns',d.dns||'—');
 }).catch(function(){});
}
var nameFilled=false;
function devices(){
 fetch('/api/clients').then(function(r){return r.json();}).then(function(d){
  var box=document.getElementById('devlist');box.innerHTML='';
  if(!d.devices.length){box.innerHTML='<div class="empty">এখন কোনো ডিভাইস কানেক্টেড নেই</div>';return;}
  d.devices.forEach(function(v,i){
   var row=document.createElement('div');row.className='dev';
   var ic=document.createElement('div');ic.className='ic';ic.textContent='📱';
   var tx=document.createElement('div');
   var b=document.createElement('b');b.textContent=v.mac;
   var sp=document.createElement('span');sp.textContent='ডিভাইস '+(i+1)+' · IP '+v.ip;
   tx.appendChild(b);tx.appendChild(sp);row.appendChild(ic);row.appendChild(tx);
   box.appendChild(row);
  });
 }).catch(function(){});
}
tick();devices();setInterval(function(){tick();devices();},3000);
</script></body></html>
)HTML";

void startBridgeServer() {
  server.on("/", HTTP_GET, [](){
    sendPage(DASH_PAGE_HEAD, DASH_PAGE_BODY);
  });

  server.on("/api/status", HTTP_GET, [](){
    bool linked = (WiFi.status() == WL_CONNECTED);
    StaticJsonDocument<384> d;
    d["linked"] = linked;
    d["upstream_ssid"] = cfg.upstreamSsid;
    d["ap_ssid"] = cfg.apSsid;
    d["rssi"] = linked ? WiFi.RSSI() : 0;
    d["channel"] = WiFi.channel();
    d["clients"] = WiFi.softAPgetStationNum();
    d["wan_ip"] = linked ? WiFi.localIP().toString() : "";
    d["napt"] = naptEnabled;
    d["dns"] = WiFi.dnsIP(0).toString();
    d["uptime_s"] = (millis() - bootMillis) / 1000;
    String s; serializeJson(d, s);
    server.send(200, "application/json", s);
  });

  server.on("/api/clients", HTTP_GET, [](){
    DynamicJsonDocument doc(1024);
    JsonArray arr = doc.createNestedArray("devices");
    struct station_info* st = wifi_softap_get_station_info();
    while (st) {
      char mac[18];
      snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
               st->bssid[0], st->bssid[1], st->bssid[2],
               st->bssid[3], st->bssid[4], st->bssid[5]);
      JsonObject o = arr.createNestedObject();
      o["mac"] = mac;
      o["ip"] = IPAddress(st->ip.addr).toString();
      st = STAILQ_NEXT(st, next);
    }
    wifi_softap_free_station_info();
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
  });

  server.on("/settings", HTTP_POST, [](){
    String newSsid = server.arg("a_ssid");
    String newApPass = server.arg("a_pass");
    String newUpPass = server.arg("u_pass");
    if (newSsid.length() == 0 || newSsid.length() > 32 ||
        (newApPass.length() > 0 && newApPass.length() < 8)) {
      sendMiniPage(400, "ভুল হয়েছে",
        "<div class=\"big\">⚠️</div><h2>কিছু একটা ঠিক নেই</h2>"
        "<p>নাম খালি রাখা যাবে না, আর নতুন পাসওয়ার্ড দিলে অন্তত "
        "৮ অক্ষরের হতে হবে।</p><a href=\"/\" style=\"color:#7dd3fc\">← ড্যাশবোর্ডে ফিরুন</a>");
      return;
    }
    cfg.apSsid = newSsid;
    if (newApPass.length() > 0) cfg.apPass = newApPass;
    if (newUpPass.length() > 0) cfg.upstreamPass = newUpPass;
    saveConfig();
    sendMiniPage(200, "সেভ হয়েছে",
      "<div class=\"big\">✅</div><h2>নতুন সেটিংস সেভ হয়েছে!</h2>"
      "<p>ডিভাইস রিস্টার্ট হচ্ছে। ফোনের WiFi লিস্টে নতুন নামের "
      "নেটওয়ার্কটা খুঁজে তাতে কানেক্ট করুন।</p>");
    delay(1500);
    ESP.restart();
  });

  server.on("/restart", HTTP_POST, [](){
    sendMiniPage(200, "রিস্টার্ট হচ্ছে",
      "<div class=\"big\">↻</div><h2>রিস্টার্ট হচ্ছে…</h2>"
      "<p>কয়েক সেকেন্ড পর এক্সটেন্ডার নেটওয়ার্কটা আবার ফিরে আসবে। "
      "তাতে কানেক্ট করে 192.168.4.1 খুললেই ড্যাশবোর্ড পাবেন।</p>");
    delay(1200);
    ESP.restart();
  });

  server.on("/reset", HTTP_POST, [](){
    clearConfig();
    sendMiniPage(200, "রিসেট হয়েছে",
      "<div class=\"big\">↻</div><h2>কনফিগ মুছে ফেলা হয়েছে</h2>"
      "<p>ডিভাইস রিস্টার্ট হয়ে সেটআপ মোডে যাচ্ছে। ফোন থেকে "
      "<b>" SETUP_AP_SSID "</b> নেটওয়ার্কে কানেক্ট করে (পাসওয়ার্ড "
      SETUP_AP_PASS ") 192.168.4.1 খুলুন।</p>");
    delay(1200);
    ESP.restart();
  });

  server.begin();
  Serial.println(F("[BRIDGE] ড্যাশবোর্ড: http://192.168.4.1"));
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
    // ড্যাশবোর্ড/রিসেট অ্যাক্সেস করা যায়।
    // DNS অফারটা softAP শুরুর আগেই সেট করতে হয়।
    if (staOk) offerDnsToClients();
    WiFi.softAPConfig(IPAddress(192,168,4,1), IPAddress(192,168,4,1),
                      IPAddress(255,255,255,0));
    WiFi.softAP(cfg.apSsid.c_str(), cfg.apPass.c_str());

    if (staOk) {
      enableNapt();
    } else {
      Serial.println(F("[WARN] আপস্ট্রিমে কানেক্ট হয়নি — শুধু ড্যাশবোর্ড চলবে, "
                        "লুপে আবার চেষ্টা হবে।"));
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

  // আপস্ট্রিম পরে কানেক্ট হলে (বুটের সময় রাউটার বন্ধ থাকলে বা
  // রিকানেক্টের পর) তখনই DNS অফার + NAPT চালু করে দিই
  if (WiFi.status() == WL_CONNECTED && !naptEnabled) {
    offerDnsToClients();
    enableNapt();
  }

  // আপস্ট্রিম ডিসকানেক্ট হয়ে গেলে প্রতি ৩০ সেকেন্ডে রিকানেক্ট চেষ্টা
  if (WiFi.status() != WL_CONNECTED && millis() - lastRetry > 30000) {
    lastRetry = millis();
    naptEnabled = false;
    Serial.println(F("[STA] রিকানেক্ট চেষ্টা করা হচ্ছে..."));
    WiFi.reconnect();
  }
}
