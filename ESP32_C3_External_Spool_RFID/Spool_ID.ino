#define LED_BUILTIN_C3 8
#include <FS.h>
#include <Wire.h>
#include <Adafruit_PN532.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ArduinoOTA.h>
#include <LittleFS.h>
#include "src/includes.h"
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <time.h>

#define I2C_SDA 4
#define I2C_SCL 5
#define PN532_RESET 7
#define LLL_UART_RX 0
#define LLL_UART_TX 1
#define WS2812_PIN 6

WebSocketsClient k1cWs;
String k1cWsPending = "";
bool k1cWsSent = true;

Adafruit_PN532 nfc(-1, -1, &Wire);
bool hasPn532 = false;
void blinkLed(int count = 1, int onMs = 80) {
  for (int i = 0; i < count; i++) {
    if (i + 1 < count) delay(60);
  }
}

// Current display values
String dispBrand  = "Generic";
String dispType   = "PLA";
String dispSize   = "1 KG";
String dispColor  = "0000FF";
String dispMsg    = "Ready...";
String dispBaseType = "PLA";

uint8_t key[6];
uint8_t ekey[6];
WebServer webServer(80);
AES aes;
File upFile;
String upMsg;
MD5Builder md5;

IPAddress Server_IP(10, 1, 0, 1);
IPAddress Subnet_Mask(255, 255, 255, 0);
String spoolData = "AB1240276A210100100000FF016500000100000000000000";
String AP_SSID = "K1C_EXT_RFID";
String AP_PASS = "password";
String WIFI_SSID = "";
String WIFI_PASS = "";
String WIFI_HOSTNAME = "k1c-ext.local";
String PRINTER_HOSTNAME = "";
String K1C_HOST = "";
String COMPANION_HOST = "klipper-companion.local:8088";
String SPOOLMAN_HOST = "";
String SPOOLMAN_PORT = "";
bool encrypted = false;

String lastReadData = "";
String lastReadStatus = "";
unsigned long readSeq = 0;
unsigned long autoPushIntervalMs = 30000UL;
unsigned long extLastSeenMs = 0;
int extActiveSyncedSid = 0;

// RFID-Display-Guard (nur aktiv, wenn ein Tag gelesen wurde)
bool rfidTagActive = false;
int  activeRfidSid = 0;
unsigned long lastAutoPushMs = 0;


// LLL Plus UART-Filamentstatus
bool lllFilamentChanged = false;
String lllRxLine = "";

bool extSpoolEnabled = true;
bool lllPlusEnabled  = true;

bool remoteConfigLoaded = false;
unsigned long lastCfgRetryMs = 0;
unsigned long lastQueueFlushMs = 0;

void webLog(const String &msg);


String getSpoolmanBaseUrl();

void enqueueOfflineEvent(const String &line) {
  String existing = "";
  if (LittleFS.exists("/offline_q.txt")) {
    File rf = LittleFS.open("/offline_q.txt", "r");
    if (rf) {
      int lines = 0;
      while (rf.available() && lines < 20) {
        String ln = rf.readStringUntil('\n');
        ln.trim();
        if (ln.length() == 0) continue;
        // Neuere EXT-Statusmeldung ersetzt ältere ungepushte EXT-Meldung
        if (line.startsWith("EXT|") && ln.startsWith("EXT|")) continue;
        existing += ln + "\n";
        lines++;
      }
      rf.close();
    }
  }
  existing += line + "\n";
  File wf = LittleFS.open("/offline_q.txt", "w");
  if (wf) {
    wf.print(existing);
    wf.close();
  }
  webLog("[QUEUE] Saved offline: " + line.substring(0, min(48, (int)line.length())));
}

void flushOfflineQueue() {
  if (!LittleFS.exists("/offline_q.txt") || WiFi.status() != WL_CONNECTED) return;
  File rf = LittleFS.open("/offline_q.txt", "r");
  if (!rf) return;
  String remaining = "";
  int sentOk = 0;
  while (rf.available()) {
    String ln = rf.readStringUntil('\n');
    ln.trim();
    if (ln.length() == 0) continue;
    bool ok = false;
    if (ln.startsWith("EXT|") && PRINTER_HOSTNAME.length() > 0) {
      String pHost = PRINTER_HOSTNAME; pHost.trim();
      if (!pHost.startsWith("http")) pHost = "http://" + pHost;
      int portPos = pHost.indexOf(':', 7);
      if (portPos >= 0) pHost = pHost.substring(0, portPos);
      WiFiClient cl; HTTPClient http; http.setTimeout(2000);
      if (http.begin(cl, pHost + ":8088/api/ext_spool")) {
        http.addHeader("Content-Type", "application/json");
        int code = http.POST(ln.substring(4));
        http.end();
        ok = (code >= 200 && code < 300);
      }
    } else if (ln.startsWith("SM_LOC|") && SPOOLMAN_HOST.length() > 0) {
      int sep2 = ln.indexOf('|', 7);
      if (sep2 > 7) {
        String sidStr = ln.substring(7, sep2);
        String locVal = ln.substring(sep2 + 1);
        WiFiClient cl3; HTTPClient http3; http3.setTimeout(2000);
        if (http3.begin(cl3, getSpoolmanBaseUrl() + "/api/v1/spool/" + sidStr)) {
          http3.addHeader("Content-Type", "application/json");
          int code = http3.sendRequest("PATCH", "{\"location\":\"" + locVal + "\"}");
          http3.end();
          ok = (code >= 200 && code < 300);
        }
      }
    } else {
      ok = true; // ungültige/nicht anwendbare Zeile verwerfen
    }
    if (ok) {
      sentOk++;
    } else {
      remaining += ln + "\n";
    }
  }
  rf.close();
  if (remaining.length() == 0) {
    LittleFS.remove("/offline_q.txt");
  } else {
    File wf = LittleFS.open("/offline_q.txt", "w");
    if (wf) { wf.print(remaining); wf.close(); }
  }
  if (sentOk > 0) {
    webLog("[QUEUE] " + String(sentOk) + " queued event(s) resent successfully!");
  }
}

String extractJsonStringField(const String &src, const String &key, int searchFrom);
float extractJsonNumberField(const String &src, const String &key, int searchFrom);


bool extractJsonBoolField(const String &src, const String &key, bool defVal = true) {
  int kPos = src.indexOf("\"" + key + "\"");
  if (kPos < 0) return defVal;
  int colon = src.indexOf(':', kPos + key.length() + 2);
  if (colon < 0) return defVal;
  String tail = src.substring(colon + 1, min((int)src.length(), colon + 12));
  tail.trim();
  if (tail.startsWith("false") || tail.startsWith("0")) return false;
  if (tail.startsWith("true") || tail.startsWith("1")) return true;
  return defVal;
}

void applyRemoteConfigJson(const String &json) {
  if (json.indexOf("\"ok\"") < 0) return;
  String pHost = extractJsonStringField(json, "printer_host", 0);
  String kHost = extractJsonStringField(json, "k1c_host", 0);
  String sHost = extractJsonStringField(json, "spoolman_host", 0);
  String sPort = extractJsonStringField(json, "spoolman_port", 0);
  float apMs   = extractJsonNumberField(json, "auto_push_ms", 0);

  if (pHost.length() > 0) PRINTER_HOSTNAME = pHost;
  if (kHost.length() > 0) K1C_HOST = kHost;
  SPOOLMAN_HOST = sHost;
  if (sPort.length() > 0) SPOOLMAN_PORT = sPort;
  if (apMs >= 0.0f) {
    long v = (long)apMs;
    autoPushIntervalMs = (v <= 0) ? 0 : (v < 5000 ? 5000UL : (unsigned long)v);
  }
  extSpoolEnabled = extractJsonBoolField(json, "ext_spool_enabled", true);
  lllPlusEnabled  = extractJsonBoolField(json, "lll_plus_enabled", true);
}

bool fetchRemoteConfig() {
  if (WiFi.status() != WL_CONNECTED || COMPANION_HOST.length() == 0) return false;
  String url = COMPANION_HOST;
  url.trim();
  if (!url.startsWith("http://") && !url.startsWith("https://")) url = "http://" + url;
  if (url.indexOf(':', 7) < 0) url += ":8088";
  url += "/api/esp32/config";

  WiFiClient cl;
  HTTPClient http;
  http.setTimeout(2500);
  if (!http.begin(cl, url)) return false;
  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    http.end();
    applyRemoteConfigJson(body);
    File cf = LittleFS.open("/remote_cfg.json", "w");
    if (cf) { cf.print(body); cf.close(); }
    remoteConfigLoaded = true;
    webLog("[CFG] Remote config loaded: K1C=" + K1C_HOST + " SM=" + SPOOLMAN_HOST + ":" + SPOOLMAN_PORT);
    return true;
  }
  http.end();
  webLog("[CFG] Companion unreachable (" + String(code) + ") -> using cache");
  return false;
}

void saveConfig() {
  File file = LittleFS.open("/config.ini", "w");
  if (file) {
    file.print("\r\nAP_SSID=" + AP_SSID + "\r\nAP_PASS=" + AP_PASS +
               "\r\nWIFI_SSID=" + WIFI_SSID + "\r\nWIFI_PASS=" + WIFI_PASS +
               "\r\nWIFI_HOST=" + WIFI_HOSTNAME + "\r\nPRINTER_HOST=" + PRINTER_HOSTNAME +
               "\r\nK1C_HOST=" + K1C_HOST +
               "\r\nCOMPANION_HOST=" + COMPANION_HOST +
               "\r\nSPOOLMAN_HOST=" + SPOOLMAN_HOST + "\r\nSPOOLMAN_PORT=" + SPOOLMAN_PORT +
               "\r\nAUTO_PUSH_MS=" + String(autoPushIntervalMs) +
               "\r\nMODE=read\r\n");
    file.close();
  }
}

String lenToWeightCpp(String lenStr) {
  int n = lenStr.toInt();
  if (n >= 300) return "1 KG";
  if (n >= 220) return "750 G";
  if (n >= 180) return "600 G";
  if (n >= 120) return "500 G";
  return "250 G";
}


String extractJsonField(const String &chunk, const String &key) {
  int kPos = chunk.indexOf("\"" + key + "\"");
  if (kPos == -1) return "";
  int colon = chunk.indexOf(':', kPos + key.length() + 2);
  if (colon == -1) return "";
  int q1 = chunk.indexOf('"', colon + 1);
  if (q1 == -1) return "";
  int q2 = chunk.indexOf('"', q1 + 1);
  if (q2 == -1) return "";
  return chunk.substring(q1 + 1, q2);
}

String extractJsonStringField(const String &src, const String &key, int searchFrom = 0) {
  int kPos = src.indexOf("\"" + key + "\"", searchFrom);
  if (kPos < 0) return "";
  int colon = src.indexOf(':', kPos + key.length() + 2);
  if (colon < 0) return "";
  int q1 = src.indexOf('"', colon + 1);
  if (q1 < 0) return "";
  int q2 = src.indexOf('"', q1 + 1);
  while (q2 > 0 && src.charAt(q2 - 1) == '\\') {
    q2 = src.indexOf('"', q2 + 1);
  }
  if (q2 <= q1) return "";
  return src.substring(q1 + 1, q2);
}
String getSpoolmanBaseUrl() {
  String host = SPOOLMAN_HOST;
  host.trim();
  if (host.startsWith("http://")) host = host.substring(7);
  if (host.startsWith("https://")) host = host.substring(8);
  while (host.endsWith("/")) host.remove(host.length() - 1);
  if (host.indexOf(':') < 0) {
    String port = SPOOLMAN_PORT;
    port.trim();
    if (port.length() == 0) port = "7912";
    host += ":" + port;
  }
  return "http://" + host;
}

float extractJsonNumberField(const String &src, const String &key, int searchFrom = 0) {
  int kPos = src.indexOf("\"" + key + "\"", searchFrom);
  if (kPos < 0) return -1.0f;
  int colon = src.indexOf(':', kPos + key.length() + 2);
  if (colon < 0) return -1.0f;
  int p = colon + 1;
  while (p < (int)src.length() && (src.charAt(p) == ' ' || src.charAt(p) == '"')) p++;
  String numStr = "";
  while (p < (int)src.length()) {
    char c = src.charAt(p);
    if ((c >= '0' && c <= '9') || c == '.' || c == '-') {
      numStr += c;
      p++;
    } else {
      break;
    }
  }
  return numStr.length() > 0 ? numStr.toFloat() : -1.0f;
}

int dispSpoolId = 0;
float dispSpoolRemG = -1.0f;
String lastTagSerial = ""; String lastTagMatId = ""; String lastTagColor = "";

int lookupFactorySerialMap(const String &sn) {
  if (sn.length() != 6 || !LittleFS.exists("/factory_map.txt")) return 0;
  File f = LittleFS.open("/factory_map.txt", "r");
  if (!f) return 0; String cUp0 = (lastTagColor.length() == 6 ? lastTagColor : dispColor); cUp0.replace("#",""); cUp0.toUpperCase(); String mKey = (lastTagMatId.length() == 5 ? lastTagMatId : (spoolData.length() >= 17 ? spoolData.substring(12, 17) : "")) + "_" + cUp0 + "_" + sn;
  String pref = mKey + "=";
  int found = 0;
  while (f.available()) {
    String ln = f.readStringUntil('\n'); ln.trim();
    if (ln.startsWith(pref)) { found = ln.substring(pref.length()).toInt(); break; }
  }
  f.close();
  return found;
}

void saveFactorySerialMap(const String &sn, int sid) {
  if (sn.length() != 6 || sid <= 0) return; String cUp0 = (lastTagColor.length() == 6 ? lastTagColor : dispColor); cUp0.replace("#",""); cUp0.toUpperCase(); String mKey = (lastTagMatId.length() == 5 ? lastTagMatId : (spoolData.length() >= 17 ? spoolData.substring(12, 17) : "")) + "_" + cUp0 + "_" + sn;
  String out = "";
  if (LittleFS.exists("/factory_map.txt")) {
    File f = LittleFS.open("/factory_map.txt", "r");
    if (f) {
      String pref = mKey + "=";
      while (f.available()) {
        String ln = f.readStringUntil('\n'); ln.trim();
        if (ln.length() > 0 && !ln.startsWith(pref)) out += ln + "\n";
      }
      f.close();
    }
  }
  out += mKey + "=" + String(sid) + "\n";
  File wf = LittleFS.open("/factory_map.txt", "w");
  if (wf) { wf.print(out); wf.close(); }
}

bool lookupSpoolmanByIdCpp(int sid, bool updateNameFromSm = false) {
  if (sid <= 0 || WiFi.status() != WL_CONNECTED || SPOOLMAN_HOST.length() == 0) return false;
  WiFiClient client; HTTPClient http; http.setTimeout(2000);
  if (!http.begin(client, getSpoolmanBaseUrl() + "/api/v1/spool/" + String(sid))) return false;
  int code = http.GET();
  if (code != 200) { http.end(); return false; }
  String body = http.getString();
  http.end();
  float rem = extractJsonNumberField(body, "remaining_weight", 0);
  int filPos = body.indexOf("\"filament\"");
  int basePos = (filPos >= 0) ? filPos : 0;
  String fName = extractJsonStringField(body, "name", basePos);
  int venPos = body.indexOf("\"vendor\"", basePos);
  String vName = (venPos >= 0) ? extractJsonStringField(body, "name", venPos) : "";
  dispSpoolId = sid;
  if (rem >= 0.0f) {
    dispSpoolRemG = rem;
    String baseSize = dispSize;
    int slashIdx = baseSize.indexOf('/');
    if (slashIdx >= 0) baseSize = baseSize.substring(slashIdx + 1);
    baseSize.replace(" ", ""); baseSize.toLowerCase();
    dispSize = String((int)round(rem)) + "g / " + baseSize;
  }
  if (updateNameFromSm && fName.length() > 0) {
    if (vName.length() > 0) dispBrand = vName;
    dispType = fName;
  }
  return true;
}

bool lookupSpoolmanDirectCpp(const String &matId, bool updateNameFromSm = true) {
  dispSpoolRemG = -1.0f;
  if (dispSpoolId > 0 && lookupSpoolmanByIdCpp(dispSpoolId, updateNameFromSm)) return true;
  if (WiFi.status() != WL_CONNECTED || SPOOLMAN_HOST.length() == 0) return false;

  WiFiClient client;
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(3000);
  if (!http.begin(client, getSpoolmanBaseUrl() + "/api/v1/spool")) return false;
  int code = http.GET();
  if (code != 200) { http.end(); return false; }

  WiFiClient *stream = http.getStreamPtr();
  bool matched = false;
  String foundBrand = "Generic";
  String foundName  = "ID " + matId;
  float foundRemG   = -1.0f;
  int foundSpoolId  = 0;
  String targetHex  = dispColor;
  targetHex.replace("#", "");
  targetHex.toUpperCase();

  int depth = 0;
  bool inStr = false, esc = false;
  String obj = "";
  obj.reserve(1024);

  auto evalObj = [&]() {
    if (obj.indexOf("\"archived\":true") >= 0 || obj.indexOf("\"archived\": true") >= 0) return;
    int filPos = obj.indexOf("\"filament\"");
    if (filPos < 0) return;
    String cHex = extractJsonStringField(obj, "color_hex", filPos);
    cHex.replace("#", ""); cHex.toUpperCase();
    int cDist = 0;
    if (targetHex.length() == 6 && cHex.length() == 6) {
      long tVal = strtol(targetHex.c_str(), NULL, 16);
      long cVal = strtol(cHex.c_str(), NULL, 16);
      int dr = ((tVal >> 16) & 0xFF) - ((cVal >> 16) & 0xFF);
      int dg = ((tVal >> 8) & 0xFF) - ((cVal >> 8) & 0xFF);
      int db = (tVal & 0xFF) - (cVal & 0xFF);
      cDist = dr*dr + dg*dg + db*db;
      bool hasLot = (lastTagSerial.length() == 6 && (obj.indexOf("\"lot_nr\":\"" + lastTagSerial + "\"") >= 0 || obj.indexOf("\"lot_nr\": \"" + lastTagSerial + "\"") >= 0)); if (cDist > (hasLot ? 25000 : 3600)) return;
    }

    bool idMatch = (matId.length() == 5 && obj.indexOf(matId) >= 0);
    String vName = "";
    int venPos = obj.indexOf("\"vendor\"", filPos);
    if (venPos >= 0) vName = extractJsonStringField(obj, "name", venPos);
    bool brandMatch = (dispBrand.length() > 0 && dispBrand != "Generic" && vName.equalsIgnoreCase(dispBrand));
    if (!idMatch && !brandMatch) return;

    String preFil = obj.substring(0, filPos);
    float sidF = extractJsonNumberField(preFil, "id", 0);
    if (sidF <= 0.0f) {
      int postFil = obj.indexOf("}", filPos);
      if (venPos >= 0 && postFil >= 0) postFil = obj.indexOf("}", postFil + 1);
      if (postFil >= 0) sidF = extractJsonNumberField(obj, "id", postFil);
    }
    int candSid = (sidF > 0.0f && sidF < 100000.0f) ? (int)round(sidF) : 0;
    if (!matched || (candSid > 0 && (foundSpoolId == 0 || candSid < foundSpoolId))) {
      matched = true;
      if (candSid > 0) foundSpoolId = candSid;
      float rem = extractJsonNumberField(obj, "remaining_weight", 0);
      if (rem >= 0.0f) foundRemG = rem;
      String fName = extractJsonStringField(obj, "name", filPos);
      if (fName.length() > 0) foundName = fName;
      if (vName.length() > 0) foundBrand = vName;
    }
  };

  unsigned long startMs = millis();
  while ((http.connected() || stream->available()) && (millis() - startMs < 5000)) {
    while (stream->available()) {
      char ch = (char)stream->read();
      if (depth == 0) {
        if (ch == '{') { depth = 1; obj = "{"; inStr = false; esc = false; }
        continue;
      }
      if (obj.length() < 1600) obj += ch;
      if (esc) { esc = false; continue; }
      if (ch == '\\' && inStr) { esc = true; continue; }
      if (ch == '"') { inStr = !inStr; continue; }
      if (!inStr) {
        if (ch == '{') depth++;
        else if (ch == '}') {
          depth--;
          if (depth == 0) { evalObj(); obj = ""; }
        }
      }
    }
    if (!stream->available()) delay(5);
  }
  http.end();

  if (matched) {
    if (updateNameFromSm) {
      dispBrand = foundBrand;
      dispType  = foundName + " (" + matId + ")";
      File f = LittleFS.open("/idmap.txt", "a");
      if (f) { f.println(matId + "|" + foundBrand + "|" + foundName); f.close(); }
    }
    if (foundSpoolId > 0) {
      dispSpoolId = foundSpoolId;
      if (lastTagSerial.length() == 6) saveFactorySerialMap(lastTagSerial, foundSpoolId);
    }
    if (foundRemG >= 0.0f) {
      dispSpoolRemG = foundRemG;
      String baseSize = dispSize;
      int sIdx2 = baseSize.indexOf('/');
      if (sIdx2 >= 0) baseSize = baseSize.substring(sIdx2 + 1);
      baseSize.replace(" ", ""); baseSize.toLowerCase();
      dispSize = String((int)round(foundRemG)) + "g / " + baseSize;
    }
    Serial.println("Spoolman live match #" + String(dispSpoolId) + ": " + foundBrand + " - " + foundName + " (" + dispSize + ")");
  }
  return matched;
}

void lookupMaterialInDb(const String &matId) {
  if (LittleFS.exists("/idmap.txt")) {
    File f = LittleFS.open("/idmap.txt", "r");
    if (f) {
      String prefix = matId + "|";
      while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.startsWith(prefix)) {
          int sep1 = line.indexOf('|');
          int sep2 = line.indexOf('|', sep1 + 1);
          int sep3 = line.indexOf('|', sep2 + 1);
          if (sep1 != -1 && sep2 != -1) {
            dispBrand = line.substring(sep1 + 1, sep2);
            if (sep3 != -1) {
              dispType     = line.substring(sep2 + 1, sep3) + " (" + matId + ")";
              dispBaseType = line.substring(sep3 + 1);
              dispBaseType.trim();
            } else {
              dispType     = line.substring(sep2 + 1) + " (" + matId + ")";
              dispBaseType = "PLA";
            }
            f.close();
            lookupSpoolmanDirectCpp(matId, false); // Fetch remaining weight live from Spoolman
            return;
          }
        }
      }
      f.close();
    }
  }

  // Not found in /idmap.txt -> look it up live in Spoolman
  if (!lookupSpoolmanDirectCpp(matId, true)) {
    dispBrand    = "Unknown";
    dispType     = "ID: " + matId;
    dispBaseType = "";
  }
}

bool lllFilamentPresent = false;
bool lllOutletPresent = false;
bool lllPrevPresent = false;
bool lllPrevOutlet = false;
bool lllRefScanActive = false;
bool lllTagReadDone = false;
bool pn532Listening = false;
unsigned long lllScanUntilMs = 0;
String lllLastUartLine = "";
String lllUartRxBuf = "";

void setStatusRgb(uint8_t r, uint8_t g, uint8_t b) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  rgbLedWrite(WS2812_PIN, r, g, b);
#else
  neopixelWrite(WS2812_PIN, r, g, b);
#endif
}

String sendLllUartCommand(const String &cmd, unsigned long waitMs = 250) {
  while (Serial1.available()) Serial1.read();
  Serial1.print("\n" + cmd + "\n");
  Serial1.flush();
  String resp = "";
  unsigned long t0 = millis();
  while (millis() - t0 < waitMs) {
    while (Serial1.available()) {
      char c = (char)Serial1.read();
      resp += c;
    }
    delay(5);
  }
  resp.trim();
  if (resp.length() > 0) lllLastUartLine = resp;
  return resp;
}

void pollLllUart() {
  while (Serial1.available()) {
    char c = (char)Serial1.read();
    if (c == '\n') {
      lllUartRxBuf.trim();
      if (lllUartRxBuf.length() > 0) {
        lllLastUartLine = lllUartRxBuf;
        webLog("[LLL-UART] " + lllLastUartLine);
        if (lllLastUartLine == "filament_present=1") {
          lllFilamentPresent = true;
        } else if (lllLastUartLine == "filament_present=0") {
          lllFilamentPresent = false;
        } else if (lllLastUartLine == "outlet_present=1") {
          lllOutletPresent = true;
        } else if (lllLastUartLine == "outlet_present=0") {
          lllOutletPresent = false;
        } else if (lllLastUartLine == "ref_scan=1") {
          lllRefScanActive = true;
        } else if (lllLastUartLine == "ref_scan=0") {
          lllRefScanActive = false;
        }
      }
      lllUartRxBuf = "";
    } else if (c != '\r' && lllUartRxBuf.length() < 240) {
      lllUartRxBuf += c;
    }
  }
}

File lllUpFile;
String lllUpMsg = "";

bool stm32WaitAck(unsigned long timeoutMs = 1000) {
  unsigned long t0 = millis();
  while (millis() - t0 < timeoutMs) {
    if (Serial1.available()) {
      uint8_t b = (uint8_t)Serial1.read();
      if (b == 0x79) return true;
      if (b == 0x1F) return false;
    }
    delay(1);
  }
  return false;
}

bool flashStm32FromLittleFs(const char *path, String &statusOut) {
  File f = LittleFS.open(path, "r");
  if (!f || f.size() == 0) {
    statusOut = "Error: firmware.bin empty";
    return false;
  }

  size_t codeLen = f.size();
  // DFU-Suffix (16 Bytes am Ende, falls von PlatformIO angehängt) abschneiden
  if (codeLen > 16) {
    f.seek(codeLen - 16);
    uint8_t tail[16];
    f.read(tail, 16);
    if (tail[8] == 'U' && tail[9] == 'F' && tail[10] == 'D') codeLen -= 16;
    f.seek(0);
  }

  if (codeLen > (0x0800F800UL - 0x08003000UL)) {
    f.close();
    statusOut = "Error: File too large (" + String(codeLen) + " B)";
    return false;
  }

  // 1. LLL Plus in den PB10/PB11-Bootloader schicken (115200 8N1 bleibt durchgehend aktiv)
  Serial1.print("\nreboot_dfu\n");
  Serial1.flush();
  delay(250);

  // 2. Sync mit 0xA0 -> erwartet 0x79
  bool synced = false;
  for (int i = 0; i < 20 && !synced; i++) {
    while (Serial1.available()) Serial1.read();
    Serial1.write((uint8_t)0xA0);
    Serial1.flush();
    if (stm32WaitAck(150)) synced = true;
  }
  if (!synced) {
    f.close();
    statusOut = "Error: No ACK from PB10/PB11 bootloader";
    return false;
  }

  // 3. Erase (löscht nur 0x08003000..0x0800F7FF, lässt Bootloader & Config in Ruhe)
  Serial1.write((uint8_t)0xA1);
  Serial1.flush();
  if (!stm32WaitAck(8000)) {
    f.close();
    statusOut = "Error: Erase failed";
    return false;
  }

  // 4. Write in 64-Byte-Blöcken ab 0x08003000
  uint8_t chunk[64];
  uint32_t addr = 0x08003000UL;
  size_t written = 0;
  while (written < codeLen) {
    memset(chunk, 0xFF, sizeof(chunk));
    size_t toRead = min((size_t)64, codeLen - written);
    f.read(chunk, toRead);
    uint8_t len = (uint8_t)((toRead + 1) & ~1U); // gerade für Half-Word

    uint8_t hdr[5] = {
      (uint8_t)(addr >> 24), (uint8_t)(addr >> 16),
      (uint8_t)(addr >> 8),  (uint8_t)addr, len
    };
    uint8_t csum = 0;
    for (int i = 0; i < 5; i++) csum ^= hdr[i];
    for (uint8_t i = 0; i < len; i++) csum ^= chunk[i];

    Serial1.write((uint8_t)0xA2);
    Serial1.write(hdr, 5);
    Serial1.write(chunk, len);
    Serial1.write(csum);
    Serial1.flush();

    if (!stm32WaitAck(1000)) {
      f.close();
      statusOut = "Error: Write at 0x" + String(addr, HEX);
      return false;
    }
    addr += len;
    written += toRead;
  }
  f.close();

  // 5. Bootloader beenden & neue App bei 0x08003000 starten
  Serial1.write((uint8_t)0xA3);
  Serial1.flush();
  stm32WaitAck(500);

  statusOut = "OK: " + String(codeLen) + " bytes flashed via PB10/PB11!";
  return true;
}

#define WEB_LOG_LINES 35
String webLogBuf[WEB_LOG_LINES];
int webLogIdx = 0;

void webLog(const String &msg) {
  Serial.println(msg);
  String ts;
  struct tm ti;
  if (getLocalTime(&ti, 5)) {
    char buf[16];
    snprintf(buf, sizeof(buf), "[%02d:%02d:%02d] ", ti.tm_hour, ti.tm_min, ti.tm_sec);
    ts = String(buf);
  } else {
    ts = "[" + String(millis() / 1000) + "s] ";
  }
  String line = ts + msg;
  webLogBuf[webLogIdx] = line;
  webLogIdx = (webLogIdx + 1) % WEB_LOG_LINES;
}

void setup() {
  pinMode(LED_BUILTIN_C3, OUTPUT);
  digitalWrite(LED_BUILTIN_C3, HIGH);
  Serial.begin(115200);
  Serial1.begin(115200, SERIAL_8N1, LLL_UART_RX, LLL_UART_TX);
  delay(100);
  Serial1.print("\nquery\n");
  webLog("[BOOT] LLL-Trigger=UART1 | RX=" + String(LLL_UART_RX) + " TX=" + String(LLL_UART_TX));
  delay(1500);
  Serial.println("\n=== ESP32-C3 External Spool RFID Reader (Read-Only) ===");

  if (!LittleFS.begin(false)) {
    Serial.println("LittleFS mount failed!");
  }
  loadConfig();

  // 3. Hardware-Reset des PN532 über GPIO 7, dann I2C (4, 5) & PN532 starten
  pinMode(PN532_RESET, OUTPUT);
  digitalWrite(PN532_RESET, LOW);
  delay(20);
  digitalWrite(PN532_RESET, HIGH);
  delay(100);

  Wire.begin(4, 5);
  Wire.setClock(100000);
  Wire.setTimeOut(500);
  nfc.begin();

  uint32_t versiondata = nfc.getFirmwareVersion();
  if (!versiondata) {
    delay(100);
    versiondata = nfc.getFirmwareVersion();
  }

  if (!versiondata) {
    hasPn532 = false;
    webLog("PN532 not found! Check wiring/DIP.");
  } else {
    hasPn532 = true;
    webLog("PN532 found (chip PN532)");
    nfc.SAMConfig();
  }
  memset(key, 0xFF, 6);
  if (AP_SSID == "" || AP_PASS == "") {
    AP_SSID = "K2_RFID";
    AP_PASS = "password";
  }

  bool connectedToHome = false;
  if (WIFI_SSID != "" && WIFI_PASS != "") {
    WiFi.mode(WIFI_STA);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.hostname(WIFI_HOSTNAME);
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    Serial.print("Connecting to WiFi: " + WIFI_SSID);
    WiFi.begin(WIFI_SSID.c_str(), WIFI_PASS.c_str());
    unsigned long startAttempt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 30000) {
      delay(500);
      Serial.print(".");
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      connectedToHome = true;
      configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "fritz.box", "pool.ntp.org", "time.nist.gov");
      Serial.print("ESP32 home network IP: ");
      Serial.println(WiFi.localIP());
      Serial.printf("Wi-Fi signal strength (RSSI): %d dBm\n", WiFi.RSSI());
      fetchRemoteConfig();
    }
  }

  if (!connectedToHome) {
    WiFi.mode(WIFI_AP);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    WiFi.setSleep(false);
    WiFi.softAPConfig(Server_IP, Server_IP, Subnet_Mask);
    bool apStarted = WiFi.softAP(AP_SSID.c_str(), AP_PASS.c_str());
    Serial.printf("AP fallback started: %s | Name: %s | IP: %s\n", apStarted ? "yes" : "no", AP_SSID.c_str(), WiFi.softAPIP().toString().c_str());
  }

  if (WIFI_HOSTNAME != "") {
    String mdnsHost = WIFI_HOSTNAME;
    mdnsHost.replace(".local", "");
    MDNS.begin(mdnsHost.c_str());
  }
  webServer.on("/config/reload", HTTP_POST, []() {
    bool ok = fetchRemoteConfig();
    webServer.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
  });
  webServer.on("/factory_map", HTTP_GET, []() { String res = "ACTIVE=" + String(dispSpoolId) + "\n"; if (LittleFS.exists("/factory_map.txt")) { File f = LittleFS.open("/factory_map.txt", "r"); if (f) { res += f.readString(); f.close(); } } webServer.send(200, "text/plain", res); });
  webServer.on("/mode", HTTP_GET, []() {
    String json = "{\"mode\":\"read\",\"setupMode\":\"read\",\"hwPressed\":false,\"bat\":-1,\"seq\":" + String(readSeq) + ",\"status\":\"" + lastReadStatus + "\",\"data\":\"" + lastReadData + "\"}";
    webServer.send(200, "application/json", json);
  });
  webServer.on("/config", HTTP_GET, handleConfig);
  webServer.on("/index.html", HTTP_GET, handleIndex);
  webServer.on("/", HTTP_GET, handleIndex);
  webServer.on("/material_database.json", HTTP_GET, handleDb);
  webServer.on("/spoolman", HTTP_GET, handleSpoolman);
  webServer.on("/spoolman/add", HTTP_POST, handleSpoolmanAdd);
  webServer.on("/config", HTTP_POST, handleConfigP);
  webServer.on("/spooldata", HTTP_POST, handleSpoolData);
  webServer.on("/display", HTTP_POST, handleDisplayUpdate);
  webServer.on("/idmap", HTTP_POST, []() {
    if (webServer.hasArg("map")) {
      File f = LittleFS.open("/idmap.txt", "w");
      if (f) {
        f.print(webServer.arg("map"));
        f.close();
      }
      webServer.send(200, "text/plain", "OK");
    } else {
      webServer.send(400, "text/plain", "Missing map");
    }
  });
  webServer.on("/favicon.ico", HTTP_GET, []() { webServer.send(204); });
  webServer.on("/update.html", HTTP_POST, []() {
  webServer.send(200, "text/plain", upMsg);
    delay(1000);
    ESP.restart();
  }, []() { handleFwUpdate(); });
  webServer.on("/updatedb.html", HTTP_POST, []() {
    webServer.send(200, "text/plain", upMsg);
  }, []() { handleDbUpdate(); });
    webServer.on("/resetdb", HTTP_POST, []() {
    if (LittleFS.exists("/matdb.gz")) LittleFS.remove("/matdb.gz");
    if (LittleFS.exists("/idmap.txt")) LittleFS.remove("/idmap.txt");
    webServer.send(200, "text/plain", "Database reset to factory default!");
  });
  webServer.onNotFound(handle404);
  webServer.on("/lll/status", HTTP_GET, []() {
    String escUart = lllLastUartLine;
    escUart.replace("\"", "'");
    escUart.replace("\n", " | ");

    String b = dispBrand; b.replace("\"", "'");
    String m = dispType;  m.replace("\"", "'");
    String c = dispColor; c.replace("\"", "");
    String s = "";
    if (lllLastUartLine.startsWith("status=")) {
      s = lllLastUartLine.substring(7);
      s.trim();
      s.toUpperCase();
    }

    String json = "{";
    json += "\"present\":" + String(lllFilamentPresent ? "true" : "false") + ",";
    json += "\"outletPresent\":" + String(lllOutletPresent ? "true" : "false") + ",";
    json += "\"scanActive\":" + String(millis() < lllScanUntilMs ? "true" : "false") + ",";
    json += "\"activeSpoolId\":" + String(extActiveSyncedSid) + ",";
    json += "\"brand\":\"" + b + "\",";
    json += "\"material\":\"" + m + "\",";
    json += "\"color\":\"" + c + "\",";
    json += "\"state\":\"" + s + "\",";
    json += "\"lastUart\":\"" + escUart + "\"}";
    webServer.send(200, "application/json", json);
  });
  webServer.on("/lll/cmd", HTTP_POST, []() {
    if (!webServer.hasArg("cmd")) {
      webServer.send(400, "text/plain", "Missing cmd");
      return;
    }
    String cmd = webServer.arg("cmd");
    cmd.trim();
    if (cmd == "ref_scan") {
      lllRefScanActive = true;
      lllTagReadDone = false;
      lllScanUntilMs = millis() + 30000UL;
    }
    String resp = sendLllUartCommand(cmd, 300);
    webServer.send(200, "text/plain", resp.length() > 0 ? resp : "OK");
  });
  webServer.on("/lll/dfu", HTTP_POST, []() {
    String resp = sendLllUartCommand("reboot_dfu", 200);
    webServer.send(200, "text/plain", resp.length() > 0 ? resp : "mode=dfu");
  });
  webServer.on("/lll/fwupdate", HTTP_POST, []() {
    webServer.send(200, "text/plain", lllUpMsg);
  }, []() {
    HTTPUpload &up = webServer.upload();
    if (up.status == UPLOAD_FILE_START) {
      lllUpMsg = "";
      if (LittleFS.exists("/lll_fw.bin")) LittleFS.remove("/lll_fw.bin");
      lllUpFile = LittleFS.open("/lll_fw.bin", "w");
    } else if (up.status == UPLOAD_FILE_WRITE) {
      if (lllUpFile) lllUpFile.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
      if (lllUpFile) lllUpFile.close();
      flashStm32FromLittleFs("/lll_fw.bin", lllUpMsg);
      if (LittleFS.exists("/lll_fw.bin")) LittleFS.remove("/lll_fw.bin");
    }
  });
  webServer.on("/lll/autopush", HTTP_GET, []() {
    webServer.send(200, "application/json", "{\"ms\":" + String(autoPushIntervalMs) + "}");
  });
  webServer.on("/lll/autopush", HTTP_POST, []() {
    if (!webServer.hasArg("ms")) {
      webServer.send(400, "text/plain", "Missing ms");
      return;
    }
    long v = webServer.arg("ms").toInt();
    if (v < 0) v = 0;
    if (v > 0 && v < 5000) v = 5000;
    autoPushIntervalMs = (unsigned long)v;
    lastAutoPushMs = millis();
    saveConfig();
    webServer.send(200, "text/plain", "OK " + String(autoPushIntervalMs));
  });

  ArduinoOTA.setHostname("k1c-ext");
  ArduinoOTA.onStart([]() {
    hasPn532 = false;
    lllScanUntilMs = 0;
    // PN532 vor dem OTA-Neustart sauber in PowerDown (0x16) schicken, damit er beim Reboot nicht blockiert
    const uint8_t pdFrame[9] = { 0x00, 0x00, 0xFF, 0x02, 0xFE, 0xD4, 0x16, 0x16, 0x00 };
    Wire.beginTransmission(0x24);
    Wire.write(pdFrame, sizeof(pdFrame));
    Wire.endTransmission();
    delay(50);
    Serial.println("[OTA] Starting Wi-Fi firmware update (PN532 PowerDown)...");
  });
  ArduinoOTA.onEnd([]() {
    webServer.stop();
    delay(200);
    Serial.println("\n[OTA] Update complete, rebooting...");
    ESP.restart();
  });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("[OTA] Error[%u]\n", error);
  });
  ArduinoOTA.begin();
  webServer.on("/log.txt", HTTP_GET, []() {
    String out = "";
    for (int i = 0; i < WEB_LOG_LINES; i++) {
      int idx = (webLogIdx + i) % WEB_LOG_LINES;
      if (webLogBuf[idx].length() > 0) out += webLogBuf[idx] + "\n";
    }
    webServer.send(200, "text/plain; charset=utf-8", out);
  });
  webServer.on("/log/clear", HTTP_POST, []() {
    for (int i = 0; i < WEB_LOG_LINES; i++) webLogBuf[i] = "";
    webServer.send(200, "text/plain", "OK");
  });
  webServer.on("/log", HTTP_GET, []() {
    String page = F("<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>ESP32-C3 Live Log</title>"
      "<style>body{background:#111;color:#81D4FA;font-family:monospace;padding:12px;margin:0}button{background:#37474F;color:#fff;border:0;padding:6px 12px;border-radius:4px;cursor:pointer;margin-right:6px}"
      "pre{background:#000;border:1px solid #333;padding:10px;border-radius:6px;height:80vh;overflow-y:auto;white-space:pre-wrap;word-break:break-word}</style></head><body>"
      "<div style='margin-bottom:8px'><b>ESP32-C3 Live Console</b> &nbsp; <button onclick=\"fetch('/log/clear',{method:'POST'}).then(load)\">Clear</button><button onclick=\"location.href='/'\">Home</button></div>"
      "<pre id='p'>Loading...</pre><script>async function load(){const r=await fetch('/log.txt');const t=await r.text();const p=document.getElementById('p');const atEnd=p.scrollTop+p.clientHeight>=p.scrollHeight-20;p.textContent=t||'(no entries)';if(atEnd)p.scrollTop=p.scrollHeight;}load();setInterval(load,1000);</script></body></html>");
    webServer.send(200, "text/html; charset=utf-8", page);
  });
  webServer.begin();
}




String readWsReplySnippet(WiFiClient &ws, unsigned long timeoutMs = 400) {
  unsigned long t0 = millis();
  uint8_t hdr[2];
  while (ws.connected() && (millis() - t0) < timeoutMs) {
    if (ws.available() >= 2) {
      ws.readBytes(hdr, 2);
      uint8_t opcode = hdr[0] & 0x0F;
      bool masked = (hdr[1] & 0x80) != 0;
      uint64_t payLen = hdr[1] & 0x7F;
      if (payLen == 126) {
        if (ws.available() < 2) return "ws_hdr_short_126";
        uint8_t ext[2];
        ws.readBytes(ext, 2);
        payLen = ((uint16_t)ext[0] << 8) | ext[1];
      } else if (payLen == 127) {
        return "ws_frame_too_long";
      }
      uint8_t maskKey[4] = {0};
      if (masked) {
        if (ws.available() < 4) return "ws_mask_short";
        ws.readBytes(maskKey, 4);
      }
      String out = "";
      uint64_t readCnt = 0;
      unsigned long r0 = millis();
      while (readCnt < payLen && (millis() - r0) < 250) {
        if (ws.available()) {
          uint8_t b = (uint8_t)ws.read();
          if (masked) b ^= maskKey[readCnt % 4];
          if (out.length() < 160 && b >= 32 && b <= 126) out += (char)b;
          readCnt++;
        } else {
          delay(2);
        }
      }
      if (opcode == 0x8) {
        // WebSocket Close -> sauber mit Close-Frame antworten
        const uint8_t closeFrame[6] = {0x88, 0x80, 0x12, 0x34, 0x56, 0x78};
        ws.write(closeFrame, sizeof(closeFrame));
        ws.flush();
        return "CLOSE:" + out;
      }
      if (opcode == 0x9) {
        return "PING";
      }
      return "OP" + String(opcode) + ":" + out;
    }
    delay(5);
  }
  return "NO_REPLY";
}

bool sendK1cModifyMaterialRaw(const String &host, uint16_t port, const String &jsonPayload) {
  webLog("[K1C-TX] port=" + String(port) + " len=" + String(jsonPayload.length()) + " payload=" + jsonPayload);
  WiFiClient ws;
  ws.setTimeout(2000);
  if (!ws.connect(host.c_str(), port)) {
    webLog("[K1C-WS] TCP connect failed: " + host + ":" + String(port));
    return false;
  }

  String req = "GET / HTTP/1.1\r\n"
               "Host: " + host + ":" + String(port) + "\r\n"
               "Upgrade: websocket\r\n"
               "Connection: Upgrade\r\n"
               "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
               "Sec-WebSocket-Version: 13\r\n\r\n";
  ws.print(req);

  unsigned long t0 = millis();
  String resp = "";
  while (ws.connected() && millis() - t0 < 2000) {
    while (ws.available()) {
      resp += (char)ws.read();
    }
    if (resp.indexOf("\r\n\r\n") >= 0) break;
    delay(5);
  }

  if (resp.indexOf("101") < 0) {
    String firstLine = resp.substring(0, resp.indexOf('\r'));
    webLog("[K1C-WS] Handshake failed: " + firstLine);
    ws.stop();
    return false;
  }

  size_t len = jsonPayload.length();
  uint8_t mask[4] = { 0x12, 0x34, 0x56, 0x78 };
  ws.write((uint8_t)0x81);
  if (len < 126) {
    ws.write((uint8_t)(0x80 | len));
  } else {
    ws.write((uint8_t)(0x80 | 126));
    ws.write((uint8_t)((len >> 8) & 0xFF));
    ws.write((uint8_t)(len & 0xFF));
  }
  ws.write(mask, 4);
  for (size_t i = 0; i < len; i++) {
    ws.write((uint8_t)(jsonPayload[i] ^ mask[i % 4]));
  }
  ws.flush();

  String rx = readWsReplySnippet(ws, 450);
  ws.stop();
  webLog("[K1C-WS] modifyMaterial sent (" + String(len) + " B) | RX=" + rx);
  return !rx.startsWith("CLOSE:");
}

void syncExternalSpoolToPrinter(int sid) {
  if (!extSpoolEnabled) return;
  webLog("[K1C-DBG] sync called: sid=" + String(sid) + " WiFi=" + String(WiFi.status()) + " Host='" + PRINTER_HOSTNAME + "'");
  if (WiFi.status() != WL_CONNECTED || PRINTER_HOSTNAME.length() == 0) return;
  String pHost = PRINTER_HOSTNAME; pHost.trim();
  if (!pHost.startsWith("http")) pHost = "http://" + pHost;
  int portPos = pHost.indexOf(':', 7);
  if (portPos >= 0) pHost = pHost.substring(0, portPos);

  String cleanType = dispType;
  int pIdx = cleanType.indexOf(" (");
  if (pIdx > 0) cleanType = cleanType.substring(0, pIdx);
  String col = dispColor; col.replace("#", ""); col.toUpperCase();

  // 1. Bestehender Sync an Port 8088 (mit Offline-Queue-Fallback)
  String body = "{\"spool_id\":" + String(sid) + ",\"brand\":\"" + dispBrand + "\",\"type\":\"" + cleanType + "\",\"color\":\"" + col + "\",\"rem_g\":" + String(dispSpoolRemG > 0 ? dispSpoolRemG : 0, 1) + "}";
  bool extPostOk = false;
  WiFiClient cl; HTTPClient http; http.setTimeout(2500);
  if (http.begin(cl, pHost + ":8088/api/ext_spool")) {
    http.addHeader("Content-Type", "application/json");
    int code = http.POST(body);
    http.end();
    extPostOk = (code >= 200 && code < 300);
  }
  if (!extPostOk) {
    enqueueOfflineEvent("EXT|" + body);
  }

  // 2. Live-Sync an K1C vectorp (Port 8443) für DB + sofortiges Display-Update
  String k1cHostOnly = K1C_HOST;
  k1cHostOnly.trim();
  k1cHostOnly.replace("http://", "");
  k1cHostOnly.replace("https://", "");
  int k1cPortPos = k1cHostOnly.indexOf(':');
  if (k1cPortPos >= 0) k1cHostOnly = k1cHostOnly.substring(0, k1cPortPos);

  if (k1cHostOnly.length() > 0) {
    String k1cType   = (sid != 0) ? dispBaseType : "";
    String k1cVendor = (sid != 0) ? dispBrand : "";
    String k1cName   = (sid != 0) ? cleanType : "";
    String k1cRfid   = (sid != 0 && lastTagMatId.length() == 5) ? lastTagMatId : "00000";
    String k1cColor = (sid != 0 && col.length() == 6) ? ("#" + col) : "";

    uint32_t reqId = (esp_random() & 0x7FFFFFFFUL) + 1000000UL;
    StaticJsonDocument<448> doc;
    doc["method"] = "set";
    doc["reqid"]  = reqId;
    JsonObject mat = doc["params"]["modifyMaterial"].to<JsonObject>();
    mat["boxId"]    = 0;
    mat["id"]       = 0;
    mat["rfid"]     = k1cRfid;
    mat["type"]     = k1cType;
    mat["vendor"]   = k1cVendor;
    mat["name"]     = k1cName;
    mat["color"]    = k1cColor;
    mat["minTemp"]  = 195.0;
    mat["maxTemp"]  = 230.0;
    mat["pressure"] = "0.04";

    k1cWsPending = "";
    serializeJson(doc, k1cWsPending);
    sendK1cModifyMaterialRaw(k1cHostOnly, 8443, k1cWsPending);
  } else {
    webLog("[K1C-WS] K1C_HOST is empty - live sync skipped");
  }
  k1cWsSent = true;

  extActiveSyncedSid = sid;
  digitalWrite(LED_BUILTIN_C3, sid > 0 ? LOW : HIGH);
  Serial.println(sid > 0 ? ("ExtSpool staged on K1C: #" + String(sid) + " (" + cleanType + ")") : "ExtSpool cleared on K1C");
}

void loop() {
  pollLllUart();
  if (!k1cWsSent) {
    k1cWs.loop();
  }

  static bool initialStateSynced = false;
  bool anyPresent = (lllFilamentPresent || lllOutletPresent);
  if (!initialStateSynced) {
    initialStateSynced = true;
    lllPrevPresent = anyPresent;
    lllPrevOutlet = lllOutletPresent;
    if (anyPresent) {
      setStatusRgb(0, 35, 60);
      webLog("[BOOT] Spool already inserted - reference scan");
    }
  }
  if (anyPresent && !lllPrevPresent) {
    lllPrevPresent = true;
    lllTagReadDone = false;
    pn532Listening = false;
    lllScanUntilMs = millis() + 30000UL;
    setStatusRgb(0, 35, 60);
    webLog("[LLL-TRIG] Filament INSERTED ([SW1-LLL-IN]) -> checking [SW3-DXC-EXT] for reference scan...");

        bool k1cOnline = false;
    bool dxcBusy = true; // Fail-Safe: im Zweifel NICHT fahren
    String kHost = K1C_HOST; kHost.trim();
    kHost.replace("http://", ""); kHost.replace("https://", "");
    int cPos = kHost.indexOf(':'); if (cPos >= 0) kHost = kHost.substring(0, cPos);
    if (WiFi.status() == WL_CONNECTED && kHost.length() > 0) {
      WiFiClient cl; HTTPClient http; http.setTimeout(1500);
      if (http.begin(cl, "http://" + kHost + ":7125/printer/objects/query?filament_switch_sensor%20filament_sensor")) {
        int code = http.GET();
        if (code == 200) {
          String b = http.getString();
          if (b.indexOf("\"filament_detected\":false") >= 0 || b.indexOf("\"filament_detected\": false") >= 0) {
            k1cOnline = true;
            dxcBusy = false;
          } else if (b.indexOf("\"filament_detected\":true") >= 0 || b.indexOf("\"filament_detected\": true") >= 0) {
            k1cOnline = true;
            dxcBusy = true;
          }
        }
        http.end();
      }
    }

    if (k1cOnline && !dxcBusy) {
      lllRefScanActive = true;
      sendLllUartCommand("ref_scan", 150);
      webLog("[LLL-REF] K1C online & [SW3-DXC-EXT] clear -> Reference scan (ref_scan) started!");
    } else if (!k1cOnline) {
      webLog("[LLL-REF] K1C offline/unreachable -> Reference scan blocked!");
    } else {
      webLog("[LLL-REF] [SW3-DXC-EXT]/CFS busy -> Reference scan blocked!");
    }
  } else if (!anyPresent && lllPrevPresent) {
    lllPrevPresent = false;
    lllPrevOutlet = false;
    lllTagReadDone = false;
    pn532Listening = false;
    lllScanUntilMs = 0;
    rfidTagActive = false;
    activeRfidSid = 0;
    setStatusRgb(0, 0, 0);
    if (extActiveSyncedSid != 0) {
      int prevSid = extActiveSyncedSid;
      extLastSeenMs = 0;
      syncExternalSpoolToPrinter(0);
      if (SPOOLMAN_HOST.length() > 0 && prevSid > 0) {
        bool smPatchOk = false;
        if (WiFi.status() == WL_CONNECTED) {
          WiFiClient cl3; HTTPClient http3; http3.setTimeout(2500);
          if (http3.begin(cl3, getSpoolmanBaseUrl() + "/api/v1/spool/" + String(prevSid))) {
            http3.addHeader("Content-Type", "application/json");
            int code = http3.sendRequest("PATCH", "{\"location\":\"Regal\"}");
            http3.end();
            smPatchOk = (code >= 200 && code < 300);
          }
        }
        if (!smPatchOk) {
          enqueueOfflineEvent("SM_LOC|" + String(prevSid) + "|Regal");
        }
      }
    }
    webLog("[LLL] Filament completely removed -> K1C spool cleared");
  }

  if (lllOutletPresent && !lllPrevOutlet) {
    lllPrevOutlet = true;
    if (!lllTagReadDone) {
      lllScanUntilMs = millis() + 30000UL;
      webLog("[LLL-TRIG] Outlet ([SW2-LLL-OUT / PA5]) reached -> RFID scan extended by 30s");
    }
  } else if (!lllOutletPresent) {
    lllPrevOutlet = false;
  }

  static unsigned long lastRefDxcCheckMs = 0;
  if (lllRefScanActive && WiFi.status() == WL_CONNECTED && (millis() - lastRefDxcCheckMs >= 300)) {
    lastRefDxcCheckMs = millis();
    String kHost = K1C_HOST; kHost.trim();
    kHost.replace("http://", ""); kHost.replace("https://", "");
    int cPos = kHost.indexOf(':'); if (cPos >= 0) kHost = kHost.substring(0, cPos);
    if (kHost.length() > 0) {
      WiFiClient cl; HTTPClient http; http.setTimeout(600);
      if (http.begin(cl, "http://" + kHost + ":7125/printer/objects/query?filament_switch_sensor%20filament_sensor")) {
        if (http.GET() == 200) {
          String b = http.getString();
          if (b.indexOf("\"filament_detected\":true") >= 0 || b.indexOf("\"filament_detected\": true") >= 0) {
            lllRefScanActive = false;
            sendLllUartCommand("rfid_ok", 150);
            webLog("[LLL-REF] [SW3-DXC-EXT] triggered -> rfid_ok sent");
          }
        }
        http.end();
      }
    }
  }

  ArduinoOTA.handle();
  webServer.handleClient();

  if (WiFi.status() == WL_CONNECTED) {
    if (!remoteConfigLoaded && (millis() - lastCfgRetryMs >= 30000UL)) {
      lastCfgRetryMs = millis();
      fetchRemoteConfig();
    }
    if (millis() - lastQueueFlushMs >= 15000UL) {
      lastQueueFlushMs = millis();
      flushOfflineQueue();
    }
  } else {
    static unsigned long lastWifiHealMs = 0;
    if (WIFI_SSID != "" && (millis() - lastWifiHealMs >= 60000UL)) {
      lastWifiHealMs = millis();
      webLog("[WIFI] Not connected -> retrying connection to " + WIFI_SSID);
      WiFi.mode(WIFI_AP_STA);
      WiFi.begin(WIFI_SSID.c_str(), WIFI_PASS.c_str());
    }
  }

  if (rfidTagActive && WiFi.status() == WL_CONNECTED && (millis() - lastAutoPushMs >= autoPushIntervalMs)) {
    lastAutoPushMs = millis();
    extActiveSyncedSid = -999; // erzwingt einmaligen Re-Push an :8443
    syncExternalSpoolToPrinter(activeRfidSid);
    webLog("[LCD-GUARD] Re-push for RFID sid=" + String(activeRfidSid));
  }

  // =========================================================================
  // 2. NFC TAG DETECTION & AUTHENTICATION (fast polling + retry)
  // =========================================================================
  static unsigned long lastNfcCheck = 0;
  static unsigned long lastTagTime = 0;
  if (millis() - lastTagTime < 1500) {
    return; // 1.5s cooldown after completed operation
  }

  if (!hasPn532) { return; }
  if (!anyPresent || lllTagReadDone) {
    pn532Listening = false;
    return;
  }
  if (millis() - lastNfcCheck < 400) {
    return; // 400ms Pause hält Web-IF flüssig, während readPassiveTargetID sauber abschließt
  }
  lastNfcCheck = millis();

  uint8_t uid[7] = {0};
  uint8_t uidLength = 0;
  if (!nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, 250)) {
    return;
  }

  String uidHex = "";
  for (uint8_t i = 0; i < uidLength; i++) {
    if (uid[i] < 0x10) uidHex += "0";
    uidHex += String(uid[i], HEX);
  }
  uidHex.toUpperCase();
  webLog("[NFC-RAW] Card detected: UID=" + uidHex + " (Len=" + String(uidLength) + ")");

  if (uidLength != 4) {
    webLog("[NFC] Not a 4-byte Mifare Classic tag (possibly NTAG)");
    lastTagTime = millis();
    return;
  }

  encrypted = false;
  createKey(uid);

  // Authentication with 2 attempts (standard key & Creality key)
  bool authOk = false;
  for (int attempt = 0; attempt < 2 && !authOk; attempt++) {
    if (attempt > 0) {
      nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength);
    }
    webLog("[NFC-DBG] Starting auth block 7..."); if (nfc.mifareclassic_AuthenticateBlock(uid, uidLength, 7, 0, key)) {
      authOk = true;
      encrypted = false;
    } else {
      if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength) &&
          nfc.mifareclassic_AuthenticateBlock(uid, uidLength, 7, 0, ekey)) {
        authOk = true;
        encrypted = true;
      }
    }
  }

  static uint8_t authFailStreak = 0;
  if (!authOk) {
    authFailStreak++;
    if (authFailStreak < 3) {
      return; // Briefly wait while approaching until the tag is steady on the antenna
    }
    authFailStreak = 0;
    webLog("[NFC] Tag detected (UID), but auth failed (not a Creality tag?)");
    if (!false) {
      lastReadData = "";
      lastReadStatus = "AUTH_FAIL";
      readSeq++;
    }
    delay(200);
    lastTagTime = millis();
    return;
  }
  authFailStreak = 0;

  // =========================================================================
  // 3. READ MODE WITH BLOCK RETRY
  // =========================================================================
  if (true) {

    String tagStr = "";
    bool readOk = true;
    for (uint8_t blockID = 4; blockID < 7; blockID++) {
      uint8_t buffer[16];
      bool blkOk = false;
      for (int r = 0; r < 3; r++) { // Up to 3 read attempts per block
        if (nfc.mifareclassic_ReadDataBlock(blockID, buffer)) {
          blkOk = true;
          break;
        }
        delay(10);
      }
      if (!blkOk) {
        readOk = false;
        break;
      }
      byte decData[16];
      if (encrypted) {
        aes.decrypt(1, buffer, decData);
      } else {
        memcpy(decData, buffer, 16);
      }
      for (int i = 0; i < 16; i++) {
        if (decData[i] >= 32 && decData[i] <= 126) tagStr += (char)decData[i];
      }
    }
    lastReadData = readOk ? tagStr : "";
    lastReadStatus = readOk ? "OK" : "READ_FAIL";
    readSeq++;
    Serial.println("Read Tag: " + lastReadData + " (" + lastReadStatus + ")");

  if (readOk && tagStr.length() >= 28) {
      String matId = tagStr.substring(12, 17);
      lastTagMatId = matId;
      dispColor = tagStr.substring(18, 24);
      lastTagColor = dispColor;
      lastTagColor.replace("#", "");
      lastTagColor.toUpperCase();
      dispSize = lenToWeightCpp(tagStr.substring(24, 28));
      lastTagSerial = (tagStr.length() >= 34) ? tagStr.substring(28, 34) : "";
      String tagRes = (tagStr.length() >= 40) ? tagStr.substring(34, 40) : "";
      int tagSid = lastTagSerial.toInt();

      spoolData = tagStr;
      int mappedSid = lookupFactorySerialMap(lastTagSerial);
      if (mappedSid > 0) {
        dispSpoolId = mappedSid;
      } else if (tagRes == "534D00" && tagSid > 0 && tagSid < 100000) {
        dispSpoolId = tagSid;
      } else if (tagSid > 1 && tagSid < 100000) {
        dispSpoolId = tagSid;
      } else {
        dispSpoolId = 0;
      }

      dispSpoolRemG = -1.0f;
      lookupMaterialInDb(matId);
      spoolData = tagStr;
      dispMsg = "Read OK (" + matId + ")";
      extLastSeenMs = millis();
            lllTagReadDone = true;
      if (lllRefScanActive) {
        lllRefScanActive = false;
        sendLllUartCommand("rfid_ok", 150);
      webLog("[LLL-REF] RFID detected -> rfid_ok sent (retracting behind [SW2-LLL-OUT / PA5])");
      }
      
      webLog("[NFC] Tag read: MatID=" + matId + " | " + dispBrand + " " + dispType + " #" + dispColor + " (SM:" + String(dispSpoolId) + ")");

      long rgbVal = strtol(lastTagColor.c_str(), NULL, 16);
      setStatusRgb(((rgbVal >> 16) & 0xFF) / 4, ((rgbVal >> 8) & 0xFF) / 4, (rgbVal & 0xFF) / 4);

      int sendSid = (dispSpoolId > 0) ? dispSpoolId : -1;
      rfidTagActive = true;
      activeRfidSid = sendSid;
      lastAutoPushMs = millis();
      if (sendSid != extActiveSyncedSid) {
        syncExternalSpoolToPrinter(sendSid);
      }
    } else {
      dispMsg = "Read FAILED!";
      webLog("[NFC] Block read failed (Read FAILED)");
    }
  }

  lastTagTime = millis();
}

void createKey(uint8_t *uid4) {
  int x = 0;
  byte uid[16];
  byte bufOut[16];
  for (int i = 0; i < 16; i++) {
    if (x >= 4) x = 0;
    uid[i] = uid4[x];
    x++;
  }
  aes.encrypt(0, uid, bufOut);
  for (int i = 0; i < 6; i++) {
    ekey[i] = bufOut[i];
  }
}

void handleDisplayUpdate() {
  if (webServer.hasArg("brand")) dispBrand = webServer.arg("brand");
  if (webServer.hasArg("type"))  dispType  = webServer.arg("type");
  if (webServer.hasArg("size"))  dispSize  = webServer.arg("size");
  if (webServer.hasArg("color")) dispColor = webServer.arg("color");
  if (webServer.hasArg("msg")) {
    dispMsg = webServer.arg("msg");
  }
  webServer.send(200, "text/plain", "OK");
}

void handleIndex() {
  webServer.send_P(200, "text/html; charset=utf-8", indexData);
}

void handle404() {
  webServer.send(404, "text/plain", "Not Found");
}

void handleConfig() {
  String htmStr = AP_SSID + "|-|" + WIFI_SSID + "|-|" + WIFI_HOSTNAME + "|-|" + PRINTER_HOSTNAME + "|-|" + SPOOLMAN_HOST + "|-|" + SPOOLMAN_PORT + "|-|" + K1C_HOST + "|-|" + COMPANION_HOST;
  webServer.setContentLength(htmStr.length());
  webServer.send(200, "text/plain", htmStr);
}

void handleConfigP() {
  if (webServer.hasArg("ap_ssid") && webServer.hasArg("ap_pass") && webServer.hasArg("wifi_ssid") && webServer.hasArg("wifi_pass") && webServer.hasArg("wifi_host")) {
    AP_SSID = webServer.arg("ap_ssid");
    if (!webServer.arg("ap_pass").equals("********")) AP_PASS = webServer.arg("ap_pass");
    WIFI_SSID = webServer.arg("wifi_ssid");
    if (!webServer.arg("wifi_pass").equals("********")) WIFI_PASS = webServer.arg("wifi_pass");
    WIFI_HOSTNAME = webServer.arg("wifi_host");
    if (webServer.hasArg("companion_host")) {
      COMPANION_HOST = webServer.arg("companion_host");
      COMPANION_HOST.trim();
    }
    if (webServer.hasArg("printer_host") && webServer.arg("printer_host").length() > 0) {
      PRINTER_HOSTNAME = webServer.arg("printer_host");
    }
    if (webServer.hasArg("k1c_host") && webServer.arg("k1c_host").length() > 0) {
      K1C_HOST = webServer.arg("k1c_host");
      K1C_HOST.trim();
    }
    if (webServer.hasArg("spoolman_host") && webServer.arg("spoolman_host").length() > 0) {
      SPOOLMAN_HOST = webServer.arg("spoolman_host");
      SPOOLMAN_HOST.trim();
    }
    if (webServer.hasArg("spoolman_port") && webServer.arg("spoolman_port").length() > 0) {
      SPOOLMAN_PORT = webServer.arg("spoolman_port");
      SPOOLMAN_PORT.trim();
    }
    saveConfig();
    String htmStr = "OK";
    webServer.setContentLength(htmStr.length());
    webServer.send(200, "text/plain", htmStr);
    delay(1000);
    ESP.restart();
  } else {
    webServer.send(417, "text/plain", "Expectation Failed");
  }
}

void handleSpoolman() {
  if (SPOOLMAN_HOST == "") {
    webServer.send(400, "application/json", "{\"error\":\"Spoolman host not configured\"}");
    return;
  }
  String baseUrl = getSpoolmanBaseUrl();

  HTTPClient http;

  http.setTimeout(5000);
  if (!http.begin(baseUrl + "/api/v1/spool")) {
    webServer.send(500, "application/json", "{\"error\":\"Invalid Spoolman URL\"}");
    return;
  }
  int httpCode = http.GET();
  if (httpCode == 200) {
    webServer.send(200, "application/json", http.getString());
  } else {
    webServer.send(502, "application/json", "{\"error\":\"Spoolman HTTP " + String(httpCode) + "\"}");
  }
  http.end(); 
}

int findJsonIdByName(const String &json, const String &targetName, int reqVendorId = -1) {
  String lJson = json; lJson.toLowerCase();
  String needle = "\"name\":\"" + targetName + "\""; needle.toLowerCase();
  int pos = 0;
  while (true) {
    int nPos = lJson.indexOf(needle, pos);
    if (nPos == -1) {
      needle = "\"name\": \"" + targetName + "\""; needle.toLowerCase();
      nPos = lJson.indexOf(needle, pos);
      if (nPos == -1) return -1;
    }
    int objStart = json.lastIndexOf('{', nPos);
    int idKey = json.indexOf("\"id\":", objStart);
    if (objStart != -1 && idKey != -1 && idKey < nPos + 200) {
      int p = idKey + 5;
      while (p < (int)json.length() && (json[p] == ' ' || json[p] == ':')) p++;
      int e = p;
      while (e < (int)json.length() && isDigit(json[e])) e++;
      int foundId = json.substring(p, e).toInt();
      if (reqVendorId == -1) return foundId;
      String slice = json.substring(objStart, min((int)json.length(), nPos + 350));
      if (slice.indexOf("\"vendor\":{\"id\":" + String(reqVendorId) + ",") != -1 ||
          slice.indexOf("\"vendor\": {\"id\": " + String(reqVendorId) + ",") != -1) return foundId;
    }
    pos = nPos + needle.length();
  }
}

int extractFirstId(const String &json) {
  int idKey = json.indexOf("\"id\":");
  if (idKey == -1) return -1;
  int p = idKey + 5;
  while (p < (int)json.length() && (json[p] == ' ' || json[p] == ':')) p++;
  int e = p;
  while (e < (int)json.length() && isDigit(json[e])) e++;
  return json.substring(p, e).toInt();
}

void handleSpoolmanAdd() {
  if (SPOOLMAN_HOST == "") { webServer.send(400, "text/plain", "Spoolman host not configured"); return; }
  String baseUrl = getSpoolmanBaseUrl() + "/api/v1";
  String vendor = webServer.arg("vendor"); vendor.trim(); if (vendor == "") vendor = "Generic";
  String fName = webServer.arg("filamentName"); fName.trim(); if (fName == "") fName = "PLA";
  String matId = webServer.arg("materialId");
  String hex = webServer.arg("colorHex"); hex.replace("#", "");
  String cName = webServer.arg("colorName"); cName.trim(); if (cName == "") cName = hex;
  int weight = webServer.arg("weight").toInt(); if (weight <= 0) weight = 1000;
  String mat = webServer.arg("material"); if (mat == "") mat = "PLA";
  float dia = webServer.arg("diameter").toFloat(); if (dia <= 0) dia = 1.75;
  int nTemp = webServer.arg("nozzleTemp").toInt();
  int bTemp = webServer.arg("bedTemp").toInt();
  float dens = webServer.arg("density").toFloat();
  String fullFName = fName;

  HTTPClient http; http.setTimeout(5000);
  int vendorId = -1;
  if (http.begin(baseUrl + "/vendor")) {
    if (http.GET() == 200) vendorId = findJsonIdByName(http.getString(), vendor);
    http.end();
  }
  if (vendorId == -1 && http.begin(baseUrl + "/vendor")) {
    http.addHeader("Content-Type", "application/json");
    if (http.POST("{\"name\":\"" + vendor + "\",\"comment\":\"Created by: K2 RFID\"}") > 0) vendorId = extractFirstId(http.getString());
    http.end();
  }
  if (vendorId == -1) { webServer.send(500, "text/plain", "Vendor error"); return; }

  int filamentId = -1;
  if (http.begin(baseUrl + "/filament")) {
    if (http.GET() == 200) { String fJson = http.getString(); int candF = findJsonIdByName(fJson, fullFName, vendorId); if (candF > 0) { String hLow = hex; hLow.toLowerCase(); String fLow = fJson; fLow.toLowerCase(); int fPos = fLow.indexOf("\"id\": " + String(candF) + ","); if (fPos < 0) fPos = fLow.indexOf("\"id\":" + String(candF) + ","); String fSlice = (fPos >= 0) ? fLow.substring(fPos, min((int)fLow.length(), fPos + 450)) : ""; if (fSlice.indexOf(hLow) >= 0) filamentId = candF; } }
    http.end();
  }
  if (filamentId == -1 && http.begin(baseUrl + "/filament")) {
    http.addHeader("Content-Type", "application/json");
    if (mat.length() > 16) mat = mat.substring(0, 16);
    String fBody = "{\"name\":\"" + fullFName + "\",\"vendor_id\":" + String(vendorId) + ",\"material\":\"" + mat + "\",\"diameter\":" + String(dia, 2) + ",\"color_hex\":\"" + hex + "\"";
    if (nTemp > 0) fBody += ",\"settings_extruder_temp\":" + String(nTemp);
    if (bTemp > 0) fBody += ",\"settings_bed_temp\":" + String(bTemp);
    if (dens > 0) fBody += ",\"density\":" + String(dens, 2);
    fBody += ",\"comment\":\"Created by: K2 RFID | Creality DB ID: " + matId + "\"}";
    int c = http.POST(fBody);
    String resp = http.getString();
    http.end();
    if (c == 200 || c == 201) {
      filamentId = extractFirstId(resp);
    } else {
      Serial.println("Spoolman Filament POST failed (" + String(c) + "): " + resp);
      webServer.send(500, "text/plain", "Filament error (" + String(c) + "): " + resp);
      return;
    }
  }
  if (filamentId == -1) { webServer.send(500, "text/plain", "Filament error"); return; }

  if (http.begin(baseUrl + "/spool")) {
    http.addHeader("Content-Type", "application/json");
    String lotPart = (lastTagSerial.length() == 6) ? (",\"lot_nr\":\"" + lastTagSerial + "\"") : ""; String sBody = "{\"filament_id\":" + String(filamentId) + ",\"initial_weight\":" + String(weight) + ",\"remaining_weight\":" + String(weight) + lotPart + ",\"comment\":\"RFID tagged for K2 (Creality DB ID: " + matId + ")\"}";
    int c = http.POST(sBody);
    String sResp = http.getString();
    http.end();
    if (c == 200 || c == 201) {
      int regP = sResp.indexOf("\"registered\""); int idP = (regP >= 0) ? sResp.lastIndexOf("\"id\"", regP) : 0; int newSpoolId = (idP >= 0) ? (int)round(extractJsonNumberField(sResp, "id", idP)) : extractFirstId(sResp);
      if (newSpoolId > 0) {
        dispSpoolId = newSpoolId; dispSpoolRemG = weight; if (lastTagSerial.length() == 6) saveFactorySerialMap(lastTagSerial, newSpoolId);
        dispMsg = "Spool #" + String(newSpoolId) + " (" + String(weight) + "g)";
        webServer.send(200, "text/plain", "Spool #" + String(newSpoolId) + " created: " + fullFName);
      } else {
        webServer.send(200, "text/plain", "Spool created: " + fullFName);
      }
      return;
    }
  }
  webServer.send(502, "text/plain", "Failed to create spool");
}

void handleDb() {
  if (LittleFS.exists("/matdb.gz")) {
    File dataFile = LittleFS.open("/matdb.gz", "r");
    if (dataFile) {
      webServer.streamFile(dataFile, "application/json");
      dataFile.close();
      return;
    }
  }
  webServer.sendHeader("Content-Encoding", "gzip");
  webServer.send_P(200, "application/json", material_database, sizeof(material_database));
}

void handleDbUpdate() {
  upMsg = "";
  if (webServer.uri() != "/updatedb.html") { upMsg = "Error"; return; }
  HTTPUpload &upload = webServer.upload();
  if (upload.filename != "material_database.json") { upMsg = "Invalid database file<br><br>" + upload.filename; return; }
  if (upload.status == UPLOAD_FILE_START) {
    if (LittleFS.exists("/matdb.gz")) LittleFS.remove("/matdb.gz");
    upFile = LittleFS.open("/matdb.gz", "w");
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (upFile) upFile.write(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_END) {
    if (upFile) { upFile.close(); upMsg = "Database update complete, Rebooting"; }
  }
}

void handleFwUpdate() {
  upMsg = "";
  if (webServer.uri() != "/update.html") { upMsg = "Error"; return; }
  HTTPUpload &upload = webServer.upload();
  if (!upload.filename.endsWith(".bin")) { upMsg = "Invalid update file<br><br>" + upload.filename; return; }
  if (upload.status == UPLOAD_FILE_START) {
    if (LittleFS.exists("/update.bin")) LittleFS.remove("/update.bin");
    upFile = LittleFS.open("/update.bin", "w");
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (upFile) upFile.write(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_END) {
    if (upFile) upFile.close();
    updateFw();
  }
}

void updateFw() {
  if (LittleFS.exists("/update.bin")) {
    File updateFile = LittleFS.open("/update.bin", "r");
    if (updateFile) {
      size_t updateSize = updateFile.size();
      if (updateSize > 0) {
        md5.begin();
        md5.addStream(updateFile, updateSize);
        md5.calculate();
        String md5Hash = md5.toString();
        updateFile.close();
        updateFile = LittleFS.open("/update.bin", "r");
        if (updateFile) {
          size_t fwLen = updateFile.size();
          if (!Update.begin(fwLen, U_FLASH)) {
            updateFile.close();
            LittleFS.remove("/update.bin");
            upMsg = "Update failed<br><br>" + errorMsg(Update.getError());
            return;
          }
          char md5Buf[md5Hash.length() + 1];
          md5Hash.toCharArray(md5Buf, sizeof(md5Buf));
          Update.setMD5(md5Buf);
          uint8_t buf[1024];
          while (updateFile.available()) {
            size_t n = updateFile.read(buf, sizeof(buf));
            if (n > 0) Update.write(buf, n);
          }
          updateFile.close();
          LittleFS.remove("/update.bin");
          if (Update.end(true)) {
            String uHash = md5Hash.substring(0, 10); uHash.toUpperCase();
            String iHash = Update.md5String().substring(0, 10); iHash.toUpperCase();
            upMsg = "Uploaded:&nbsp; " + uHash + "<br>Installed: " + iHash + "<br><br>Update complete, Rebooting";
          } else {
            upMsg = "Update failed";
          }
        }
      } else {
        updateFile.close();
        LittleFS.remove("/update.bin");
        upMsg = "Error, file is invalid";
      }
    }
  } else {
    upMsg = "No update file found";
  }
}

void handleSpoolData() {
  if (webServer.hasArg("materialColor") && webServer.hasArg("materialType") && webServer.hasArg("materialWeight")) {
    String materialColor = webServer.arg("materialColor");
    materialColor.replace("#", "");
    String filamentId = "1" + webServer.arg("materialType");
    String vendorId = "0276";
    String color = "0" + materialColor;
    String filamentLen = GetMaterialLength(webServer.arg("materialWeight"));
    int linkedSpoolId = webServer.hasArg("spoolId") ? webServer.arg("spoolId").toInt() : 0;
    String serialNum = String(random(100000, 999999));
    if (linkedSpoolId > 0 && linkedSpoolId < 100000) {
      char sBuf[8];
      snprintf(sBuf, sizeof(sBuf), "%06d", linkedSpoolId);
      serialNum = String(sBuf);
    }
    String reserve = (linkedSpoolId > 0 && linkedSpoolId < 100000) ? "534D00" : "000000";
    spoolData = "AB124" + vendorId + "A2" + filamentId + color + filamentLen + serialNum + reserve + "00000000";
    File file = LittleFS.open("/spool.ini", "w");
    if (file) { file.print(spoolData); file.close(); }

    dispSpoolId = (linkedSpoolId > 0 && linkedSpoolId < 100000) ? linkedSpoolId : 0; String snUse = (lastTagSerial.length() == 6) ? lastTagSerial : (spoolData.length() >= 34 ? spoolData.substring(28, 34) : ""); if (dispSpoolId > 0 && snUse.length() == 6) saveFactorySerialMap(snUse, dispSpoolId); dispSpoolRemG = -1.0f; if (webServer.hasArg("materialBrand")) dispBrand = webServer.arg("materialBrand");
    dispType = webServer.hasArg("materialTypeName") ? webServer.arg("materialTypeName") : ("ID: " + webServer.arg("materialType"));
    dispSize = webServer.arg("materialWeight");
    dispColor = materialColor;
    dispMsg = (linkedSpoolId > 0) ? ("Spool #" + String(linkedSpoolId) + " ready") : "Spool settings saved";
    lookupSpoolmanDirectCpp(webServer.arg("materialType"), false);

    webServer.send(200, "text/plain", "OK");
  } else {
    webServer.send(417, "text/plain", "Expectation Failed");
  }
}

String GetMaterialLength(String materialWeight) {
  if (materialWeight == "1 KG") return "0330";
  if (materialWeight == "750 G") return "0247";
  if (materialWeight == "600 G") return "0198";
  if (materialWeight == "500 G") return "0165";
  if (materialWeight == "250 G") return "0082";
  return "0330";
}

String errorMsg(int errnum) {
  if (errnum == UPDATE_ERROR_OK) return "No Error";
  if (errnum == UPDATE_ERROR_WRITE) return "Flash Write Failed";
  if (errnum == UPDATE_ERROR_ERASE) return "Flash Erase Failed";
  if (errnum == UPDATE_ERROR_READ) return "Flash Read Failed";
  if (errnum == UPDATE_ERROR_SPACE) return "Not Enough Space";
  if (errnum == UPDATE_ERROR_SIZE) return "Bad Size Given";
  if (errnum == UPDATE_ERROR_STREAM) return "Stream Read Timeout";
  if (errnum == UPDATE_ERROR_MD5) return "MD5 Check Failed";
  if (errnum == UPDATE_ERROR_MAGIC_BYTE) return "Magic byte is wrong, not 0xE9";
  return "UNKNOWN";
}

void loadConfig() {
  if (LittleFS.exists("/config.ini")) {
    File file = LittleFS.open("/config.ini", "r");
    if (file) {
      String iniData;
      while (file.available()) iniData += (char)file.read();
      file.close();
      if (instr(iniData, "AP_SSID=")) { AP_SSID = split(iniData, "AP_SSID=", "\r\n"); AP_SSID.trim(); }
      if (instr(iniData, "AP_PASS=")) { AP_PASS = split(iniData, "AP_PASS=", "\r\n"); AP_PASS.trim(); }
      if (instr(iniData, "WIFI_SSID=")) { WIFI_SSID = split(iniData, "WIFI_SSID=", "\r\n"); WIFI_SSID.trim(); }
      if (instr(iniData, "WIFI_PASS=")) { WIFI_PASS = split(iniData, "WIFI_PASS=", "\r\n"); WIFI_PASS.trim(); }
      if (instr(iniData, "WIFI_HOST=")) { WIFI_HOSTNAME = split(iniData, "WIFI_HOST=", "\r\n"); WIFI_HOSTNAME.trim(); }
      if (instr(iniData, "PRINTER_HOST=")) { PRINTER_HOSTNAME = split(iniData, "PRINTER_HOST=", "\r\n"); PRINTER_HOSTNAME.trim(); }
      if (instr(iniData, "K1C_HOST=")) { K1C_HOST = split(iniData, "K1C_HOST=", "\r\n"); K1C_HOST.trim(); }
      if (instr(iniData, "COMPANION_HOST=")) { COMPANION_HOST = split(iniData, "COMPANION_HOST=", "\r\n"); COMPANION_HOST.trim(); }
      if (instr(iniData, "SPOOLMAN_HOST=")) { SPOOLMAN_HOST = split(iniData, "SPOOLMAN_HOST=", "\r\n"); SPOOLMAN_HOST.trim(); }
      if (instr(iniData, "SPOOLMAN_PORT=")) { SPOOLMAN_PORT = split(iniData, "SPOOLMAN_PORT=", "\r\n"); SPOOLMAN_PORT.trim(); }
      if (instr(iniData, "AUTO_PUSH_MS=")) {
        String apStr = split(iniData, "AUTO_PUSH_MS=", "\r\n");
        apStr.trim();
        long apVal = apStr.toInt();
        if (apVal <= 0) {
          autoPushIntervalMs = 0;
        } else if (apVal < 5000) {
          autoPushIntervalMs = 5000UL;
        } else {
          autoPushIntervalMs = (unsigned long)apVal;
        }
      }
      if (instr(iniData, "MODE=")) {
        iniData.toLowerCase();
      }
    }
  } else {
    saveConfig();
  }
  if (LittleFS.exists("/remote_cfg.json")) {
    File rf = LittleFS.open("/remote_cfg.json", "r");
    if (rf) { applyRemoteConfigJson(rf.readString()); rf.close(); }
  }
  if (LittleFS.exists("/spool.ini")) {
    File file = LittleFS.open("/spool.ini", "r");
    if (file) {
      String iniData;
      while (file.available()) iniData += (char)file.read();
      file.close();
      spoolData = iniData;
      if (spoolData.length() >= 34) {
        String bMatId = spoolData.substring(12, 17);
        dispColor = spoolData.substring(18, 24);
        dispSize  = lenToWeightCpp(spoolData.substring(24, 28));
        int bSid  = spoolData.substring(28, 34).toInt();
        dispSpoolId = (bSid > 0 && bSid < 100000) ? bSid : 0;
        dispType = "ID: " + bMatId;
        if (LittleFS.exists("/idmap.txt")) {
          File mf = LittleFS.open("/idmap.txt", "r");
          if (mf) {
            String pref = bMatId + "|";
            while (mf.available()) {
              String ln = mf.readStringUntil('\n'); ln.trim();
              if (ln.startsWith(pref)) {
                int p2 = ln.indexOf('|', pref.length());
                int p3 = (p2 > 0) ? ln.indexOf('|', p2 + 1) : -1;
                if (p2 > 0) {
                  dispBrand = ln.substring(pref.length(), p2);
                  if (p3 > 0) {
                    dispType     = ln.substring(p2 + 1, p3) + " (" + bMatId + ")";
                    dispBaseType = ln.substring(p3 + 1);
                    dispBaseType.trim();
                  } else {
                    dispType     = ln.substring(p2 + 1) + " (" + bMatId + ")";
                    dispBaseType = "PLA";
                  }
                }
                break;
              }
            }
            mf.close();
          }
        }
      }
    }
  } else {
    File file = LittleFS.open("/spool.ini", "w");
    if (file) { file.print(spoolData); file.close(); }
  }
}


String split(String str, String from, String to) {
  String tmpstr = str; tmpstr.toLowerCase(); from.toLowerCase(); to.toLowerCase();
  int pos1 = tmpstr.indexOf(from);
  int pos2 = tmpstr.indexOf(to, pos1 + from.length());
  return str.substring(pos1 + from.length(), pos2);
}

bool instr(String str, String search) {
  return str.indexOf(search) != -1;
}