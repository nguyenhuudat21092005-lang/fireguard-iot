#ifndef WIFI_CONFIG_H
#define WIFI_CONFIG_H
#include <EEPROM.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WebServer.h>
WebServer webServer(80);
String ssid, password;
int wifiMode = 0; // 0=portal cấu hình, 1=đã kết nối, 2=đang/mất kết nối
bool wifiPortalStarted = false;
unsigned long wifiButtonStart = 0, wifiBlinkTime = 0;
bool wifiButtonWasDown = false;
#define WIFI_STATUS_LED -1  // Tắt LED trạng thái để không xung đột GPIO2 của mạch
#define WIFI_RESET_BUTTON 0
#define WIFI_RESET_HOLD_MS 5000UL

const char wifiConfigHtml[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Cấu hình Wi-Fi ESP32</title>
<style>body{font-family:Arial;max-width:420px;margin:30px auto;padding:0 16px}select,input,button{width:100%;box-sizing:border-box;margin:8px 0;padding:10px}button{cursor:pointer}</style></head><body>
<h2>Cấu hình Wi-Fi ESP32-S3</h2><p id="status">Đang quét mạng Wi-Fi...</p><label>Tên Wi-Fi</label><select id="ssid"><option value="">Chọn Wi-Fi</option></select>
<label>Mật khẩu Wi-Fi</label><input id="pass" type="password"><button onclick="saveWifi()">Lưu Wi-Fi</button><button onclick="restartESP()">Khởi động lại ESP32</button>
<script>
async function scan(){try{let r=await fetch('/scanWifi');let a=await r.json();let s=document.getElementById('ssid');s.innerHTML='<option value="">Chọn Wi-Fi</option>';a.forEach(n=>s.add(new Option(n,n)));document.getElementById('status').textContent='Đã quét xong. Chọn mạng Wi-Fi.'}catch(e){document.getElementById('status').textContent='Không quét được Wi-Fi. Tải lại trang.'}}
async function saveWifi(){let s=document.getElementById('ssid').value,p=document.getElementById('pass').value;if(!s){alert('Vui lòng chọn Wi-Fi');return}let r=await fetch('/saveWifi?ssid='+encodeURIComponent(s)+'&pass='+encodeURIComponent(p));alert(await r.text())}
async function restartESP(){let r=await fetch('/reStart');alert(await r.text())}scan();</script></body></html>
)HTML";

void wifiConfigEvent(WiFiEvent_t event) {
#if ESP_ARDUINO_VERSION_MAJOR >= 2
  if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
#else
  if (event == SYSTEM_EVENT_STA_GOT_IP) {
#endif
    wifiMode = 1; Serial.println("Wi-Fi connected"); Serial.print("ESP32 IP: "); Serial.println(WiFi.localIP());
  }
#if ESP_ARDUINO_VERSION_MAJOR >= 2
  else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
#else
  else if (event == SYSTEM_EVENT_STA_DISCONNECTED) {
#endif
    wifiMode = 2; Serial.println("Wi-Fi disconnected; retrying");
  }
}

void wifiStartWebServer() {
  webServer.on("/", HTTP_GET, [](){ webServer.send(200, "text/html; charset=utf-8", wifiConfigHtml); });
  webServer.on("/scanWifi", HTTP_GET, [](){
    int n = WiFi.scanNetworks(false, true); DynamicJsonDocument doc(2048);
    for (int i = 0; i < n; i++) doc.add(WiFi.SSID(i));
    String out; serializeJson(doc, out); webServer.send(200, "application/json", out); WiFi.scanDelete();
  });
  webServer.on("/saveWifi", HTTP_GET, [](){
    String s = webServer.arg("ssid"), p = webServer.arg("pass");
    if (!s.length() || s.length() > 31 || p.length() > 63) { webServer.send(400, "text/plain", "Tên Wi-Fi/mật khẩu không hợp lệ"); return; }
    EEPROM.writeString(0, s); EEPROM.writeString(40, p); EEPROM.commit();
    webServer.send(200, "text/plain; charset=utf-8", "Đã lưu Wi-Fi. Nhấn Khởi động lại ESP32.");
  });
  webServer.on("/reStart", HTTP_GET, [](){ webServer.send(200, "text/plain; charset=utf-8", "ESP32 đang khởi động lại..."); delay(400); ESP.restart(); });
  webServer.begin();
}

class Config {
public:
  void begin() {
    if (WIFI_STATUS_LED >= 0) pinMode(WIFI_STATUS_LED, OUTPUT); pinMode(WIFI_RESET_BUTTON, INPUT_PULLUP);
    EEPROM.begin(128);
    char savedSsid[40] = {0}, savedPass[64] = {0};
    EEPROM.readString(0, savedSsid, sizeof(savedSsid)); EEPROM.readString(40, savedPass, sizeof(savedPass));
    ssid = String(savedSsid); password = String(savedPass);
    WiFi.onEvent(wifiConfigEvent);
    if (!ssid.length()) {
      WiFi.mode(WIFI_AP_STA); uint8_t mac[6]; WiFi.softAPmacAddress(mac); char apName[24];
      snprintf(apName, sizeof(apName), "ESP32-%02X%02X", mac[4], mac[5]); WiFi.softAP(apName);
      wifiMode = 0; wifiPortalStarted = true; wifiStartWebServer();
      Serial.print("Wi-Fi cấu hình: "); Serial.println(apName); Serial.print("Mở trình duyệt: http://"); Serial.println(WiFi.softAPIP());
    } else {
      WiFi.mode(WIFI_STA); WiFi.begin(ssid.c_str(), password.c_str()); wifiMode = 2;
      Serial.print("Đang kết nối Wi-Fi: "); Serial.println(ssid);
    }
  }
  void run() {
    if (wifiPortalStarted) webServer.handleClient();
    bool down = digitalRead(WIFI_RESET_BUTTON) == LOW;
    if (down && !wifiButtonWasDown) { wifiButtonStart = millis(); wifiButtonWasDown = true; }
    if (!down) wifiButtonWasDown = false;
    if (down && millis() - wifiButtonStart >= WIFI_RESET_HOLD_MS) {
      for (int i=0; i<128; i++) EEPROM.write(i, 0); EEPROM.commit();
      Serial.println("Đã xóa Wi-Fi, khởi động lại..."); delay(300); ESP.restart();
    }
    unsigned long interval = wifiMode == 1 ? 1500 : wifiMode == 0 ? 150 : 350;
    if (WIFI_STATUS_LED >= 0 && millis() - wifiBlinkTime >= interval) { digitalWrite(WIFI_STATUS_LED, !digitalRead(WIFI_STATUS_LED)); wifiBlinkTime = millis(); }
  }
};
Config wifiConfig;
#endif
