# ESP8266 WiFi Range Extender — কম্পাইল ও ফ্ল্যাশ গাইড

## এই ফার্মওয়্যার কী করে
- আপনার বিদ্যমান WiFi-তে (STA) কানেক্ট হয়ে সেটাকে NAPT দিয়ে একটা নতুন
  SoftAP-এর মাধ্যমে re-broadcast করে — প্রপার রেঞ্জ এক্সটেন্ডারের মতো।
- প্রথমবার বুট হলে একটা সেটআপ WiFi (`ESP-Extender-Setup`, পাসওয়ার্ড
  `setup1234`) চালু হয়; ফোন/ল্যাপটপ দিয়ে তাতে কানেক্ট করে ব্রাউজারে
  `192.168.4.1` খুললে একটা ফর্ম আসবে, যেখানে আপনার রাউটারের SSID/পাসওয়ার্ড
  ও নতুন এক্সটেন্ডার নেটওয়ার্কের নাম/পাসওয়ার্ড দিতে পারবেন।
- সেভ করার পর ডিভাইসটা রিস্টার্ট হয়ে ব্রিজ মোডে চলে যায়, এবং এক্সটেন্ডার
  নেটওয়ার্কে কানেক্ট থেকে `192.168.4.1`-এ একটা স্ট্যাটাস পেজ (লিংক আপ/ডাউন,
  সিগনাল, কানেক্টেড ক্লায়েন্ট সংখ্যা) দেখা যাবে, সাথে কনফিগ রিসেট বাটন।

## তৈরি .bin কোথায় পাবেন (GitHub Actions)
প্রতিটা push-এ GitHub Actions PlatformIO দিয়ে firmware build করে
**Releases**-এ `firmware.bin` প্রকাশ করে (NodeMCU v2 / ESP-12E, 4MB flash,
lwIP v2 Higher Bandwidth — NAPT-এর জন্য আবশ্যক)। Release থেকে
`firmware.bin` ডাউনলোড করে offset `0x0`-তে ফ্ল্যাশ করুন।

## কম্পাইল করার উপায় (Arduino IDE — সহজ পথ)
1. [Arduino IDE](https://www.arduino.cc/en/software) ইনস্টল করুন।
2. `File > Preferences`-এ Additional Board URL-এ এটা যোগ করুন:
   `https://arduino.esp8266.com/stable/package_esp8266com_index.json`
3. `Tools > Board > Boards Manager`-এ গিয়ে "esp8266" সার্চ করে ইনস্টল করুন।
4. Library Manager থেকে **ArduinoJson** (by Benoit Blanchon, v6.x) ইনস্টল করুন।
5. `ESP8266_RangeExtender/ESP8266_RangeExtender.ino` ফাইলটা Arduino IDE-তে খুলুন।
6. `Tools` মেনু থেকে:
   - **Board**: আপনার বোর্ড (NodeMCU 1.0 / Generic ESP8266 ইত্যাদি)
   - **Flash Size**: এমন একটা অপশন যাতে ফাইলসিস্টেমের জন্য জায়গা থাকে
     (যেমন "4MB (FS:1MB OTA:~1019KB)")
   - **lwIP Variant**: NAT/feature-সহ variant (সাধারণত "v2 Higher Bandwidth";
     কোনো "(no features)" লেখা variant বাছবেন না)
7. বোর্ড USB দিয়ে কানেক্ট করে সঠিক **Port** সিলেক্ট করুন, তারপর **Upload**।

> কম্পাইল এরর পেলে: `ip_napt_init was not declared` — এর মানে lwIP Variant
> ভুল বাছা হয়েছে। Step 6-এ ফিরে অন্য variant ট্রাই করুন। নিশ্চিত হতে
> Arduino IDE-এর `File > Examples > ESP8266WiFi > WiFiRangeExtender`
> অফিসিয়াল উদাহরণটা একবার কম্পাইল করে দেখতে পারেন — সেটা কাজ করলে এই
> sketch-ও করবে, যেহেতু একই lwIP ফিচার ব্যবহার করে।

## কম্পাইল করার উপায় (PlatformIO — বিকল্প, অ্যাডভান্সড)
`platformio.ini` ফাইলটা দেওয়া আছে। আপনার নিজের কম্পিউটারে (ইন্টারনেট সহ)
PlatformIO ইনস্টল থাকলে:
```
pio run
pio run --target upload
```
lwIP/NAPT variant সিলেক্ট করার exact build flag PlatformIO-এর espressif8266
platform ভার্সনভেদে পাল্টায়, তাই এখানে অনুমান করে ভুল flag দেওয়ার বদলে
Arduino IDE পথটাই বেশি নির্ভরযোগ্য হিসেবে সুপারিশ করছি।

## ব্যবহার
1. ফ্ল্যাশ করার পর `ESP-Extender-Setup` WiFi-তে কানেক্ট করুন, `192.168.4.1`
   খুলুন, ফর্ম পূরণ করুন।
2. রিস্টার্টের পর আপনার দেওয়া নতুন SSID-তে কানেক্ট করুন — ইন্টারনেট
   পাওয়া উচিত (আপস্ট্রিম রাউটারের মাধ্যমে, NAPT ব্রিজ করে)।
3. কনফিগ পাল্টাতে চাইলে এক্সটেন্ডার নেটওয়ার্ক থেকে `192.168.4.1`-এ গিয়ে
   "কনফিগ রিসেট করুন" চাপুন — এটা সেটআপ মোডে ফিরিয়ে দেবে।

## হার্ডওয়্যার সীমাবদ্ধতা
- একটাই রেডিও বলে AP ও STA একই চ্যানেলে থাকে (SDK নিজেই এটা হ্যান্ডেল করে)।
- থ্রুপুট একটা ডেডিকেটেড রেঞ্জ এক্সটেন্ডারের তুলনায় কম — হালকা ব্যবহারের
  জন্য উপযুক্ত, ভারী স্ট্রিমিং/অনেক ডিভাইসের জন্য নয়।
