#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <DNSServer.h>
#include <SPI.h>
#include <MFRC522.h>

#define RST_PIN  0   // D3  (GPIO0)
#define SS_PIN   15  // D8  (GPIO15)

// WiFi AP config
const char* AP_SSID     = "#";
const char* AP_PASSWORD = "12345678";        // >= 8 chars
IPAddress   AP_IP(192,168,4,1);
IPAddress   AP_GW(192,168,4,1);
IPAddress   AP_MASK(255,255,255,0);

// Web/DNS
ESP8266WebServer server(80);
DNSServer dnsServer;               
const byte DNS_PORT = 53;

// RFID
MFRC522 mfrc522(SS_PIN, RST_PIN);

// State
String lastRFID = "No tag yet";
unsigned long lastDetection = 0;

struct TagEntry {
  String uid;
  unsigned long seenAt;
};
const uint8_t MAX_HISTORY = 10;
TagEntry historyBuf[MAX_HISTORY];
uint8_t historyCount = 0;

// ===== Helper functions =====
String uidToHex(const MFRC522::Uid &uid) {
  String out;
  for (byte i = 0; i < uid.size; i++) {
    if (uid.uidByte[i] < 0x10) out += "0";
    out += String(uid.uidByte[i], HEX);
  }
  out.toUpperCase();
  return out;
}

void pushHistory(const String& uid, unsigned long t) {
  for (int i = min<int>(historyCount, MAX_HISTORY-1); i > 0; --i) {
    historyBuf[i] = historyBuf[i-1];
  }
  historyBuf[0] = { uid, t };
  if (historyCount < MAX_HISTORY) historyCount++;
}

// ===== HTML Page Builder =====
String htmlIndex() {
  String ip = WiFi.softAPIP().toString();
  String page = R"====(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP8266 RFID Reader</title>
<style>
body{font-family:Arial,Helvetica,sans-serif;background:#0e1116;color:#eee;margin:0;padding:20px;text-align:center}
.card{max-width:700px;margin:auto;background:#151a21;padding:20px;border-radius:12px;box-shadow:0 5px 15px rgba(0,0,0,.4)}
h1{margin:0 0 12px}
.rfid{font-size:28px;font-weight:bold;color:#3aa675;margin:10px 0}
.time{color:#bbb;font-size:13px}
.list{margin-top:15px;text-align:left}
.item{background:#1b212a;margin:6px 0;padding:10px;border-radius:8px;display:flex;justify-content:space-between}
button{margin:8px;padding:10px 14px;border:none;border-radius:8px;cursor:pointer;font-weight:bold}
.btn{background:#3aa675;color:#fff}
.btn:active{transform:translateY(1px)}
.btn.ghost{background:#2a313d;color:#eee}
</style>
</head>
<body>
<div class="card">
  <h1>ESP8266 RFID Reader</h1>
  <div class="rfid" id="currentUID">—</div>
  <div class="time" id="lastSeen">Waiting for a tag…</div>
  <p id="ipBadge">IP: )====";

  page += ip;

  page += R"====(</p>
  <button class="btn" onclick="clearHistory()">Clear History</button>
  <button class="btn ghost" onclick="copyIP()">Copy IP</button>
  <h2>Recent Tags</h2>
  <div class="list" id="history"></div>
</div>

<script>
async function fetchStatus(){
  try{
    const r = await fetch('/api/status');
    const j = await r.json();

    document.getElementById('currentUID').textContent = j.current.uid;
    document.getElementById('lastSeen').textContent   = j.current.since;
    document.getElementById('history').innerHTML = '';

    j.history.forEach(item=>{
      let div=document.createElement('div');
      div.className='item';
      div.innerHTML='<span>'+item.uid+'</span><span>'+item.when+'</span>';
      document.getElementById('history').appendChild(div);
    });
  }catch(e){}
}
async function clearHistory(){
  await fetch('/api/clear',{method:'POST'});
  fetchStatus();
}
function copyIP(){
  const ip=document.getElementById('ipBadge').textContent.replace('IP: ','').trim();
  navigator.clipboard.writeText(ip);
}
fetchStatus();
setInterval(fetchStatus,1000);
</script>
</body>
</html>
)====";
  return page;
}

// ===== JSON API =====
String jsonStatus() {
  String since = "No detection yet";
  if (lastDetection > 0) {
    unsigned long secs = (millis() - lastDetection) / 1000UL;
    since = "Detected " + String(secs) + "s ago";
  }

  String json = "{";
  json += "\"current\":{";
  json +=   "\"uid\":\"" + lastRFID + "\",";
  json +=   "\"since\":\"" + since + "\"";
  json += "},";
  json += "\"history\":[";
  for (uint8_t i = 0; i < historyCount; i++) {
    if (i) json += ",";
    unsigned long secs = (millis() - historyBuf[i].seenAt) / 1000UL;
    json += "{\"uid\":\"" + historyBuf[i].uid + "\",\"when\":\"" + String(secs) + "s ago\"}";
  }
  json += "]}";
  return json;
}

// ===== Handlers =====
void handleRoot() { server.send(200, "text/html", htmlIndex()); }
void handleApiStatus() { server.send(200, "application/json", jsonStatus()); }
void handleClear() { historyCount = 0; server.send(200, "text/plain", "OK"); }
void handleNotFound() { server.send(404, "text/plain", "404 Not Found"); }

// ===== Setup =====
void setupAP() {
  WiFi.mode(WIFI_OFF);
  delay(50);
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_GW, AP_MASK);
  WiFi.softAP(AP_SSID, AP_PASSWORD, 6, false, 4);
}

void setupWeb() {
  dnsServer.start(DNS_PORT, "*", AP_IP);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleApiStatus);
  server.on("/api/clear", HTTP_POST, handleClear);
  server.onNotFound(handleNotFound);
  server.begin();
}

void setupRFID() {
  SPI.begin();
  mfrc522.PCD_Init();
  mfrc522.PCD_SetAntennaGain(mfrc522.RxGain_max);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  setupAP();
  setupWeb();
  setupRFID();
  Serial.println("ESP8266 RFID Reader Ready");
  Serial.print("AP SSID: "); Serial.println(AP_SSID);
  Serial.print("AP IP: "); Serial.println(WiFi.softAPIP());
}

// ===== Loop =====
void loop() {
  dnsServer.processNextRequest();
  server.handleClient();

  if (mfrc522.PICC_IsNewCardPresent()) {
    if (mfrc522.PICC_ReadCardSerial()) {
      String uid = uidToHex(mfrc522.uid);

      static String lastUid = "";
      static unsigned long lastHit = 0;
      unsigned long now = millis();

      if (uid != lastUid || (now - lastHit) > 300UL) {
        lastRFID = uid;
        lastDetection = now;
        pushHistory(uid, now);
        Serial.println("RFID: " + uid);
        lastUid = uid;
        lastHit = now;
      }

      mfrc522.PICC_HaltA();
      mfrc522.PCD_StopCrypto1();
    }
  }
  delay(2);
}
