#include <WiFi.h>
#include <WiFiClient.h>
#include <PubSubClient.h>

#include <LoRa.h>
#include <SPI.h>

#include <WiFiManager.h>
#include <Preferences.h>

// ================= LoRa Pins =================
#define LORA_SS   5
#define LORA_RST  21
#define LORA_DIO0 2

// ================= Reset Button =================
#define RESET_PIN 22
#define RESET_HOLD_MS 3000  // hold 3s to wipe config

// ================= ThingsBoard params (loaded/saved) =================
String tbHost  = "";
int    tbPort  = 1883;
String tbToken = "";

const char* TELEMETRY_TOPIC = "v1/devices/me/telemetry";

// ================= Storage =================
Preferences prefs;
bool shouldSaveConfig = false;

// ================= MQTT =================
WiFiClient wifiClient;
PubSubClient client(wifiClient);

// ---------- WiFiManager save callback ----------
void saveConfigCallback() {
  shouldSaveConfig = true;
}

// ---------- Load saved TB params ----------
void loadConfig() {
  prefs.begin("appcfg", true);
  tbHost  = prefs.getString("tbHost", "");
  tbPort  = prefs.getInt("tbPort", 1883);
  tbToken = prefs.getString("tbToken", "");
  prefs.end();

  Serial.println("[CFG] Loaded:");
  Serial.print("  TB Host : "); Serial.println(tbHost);
  Serial.print("  TB Port : "); Serial.println(tbPort);
  Serial.print("  Token   : "); Serial.println(tbToken.length() ? "(set)" : "(empty)");
}

// ---------- Save TB params ----------
void saveConfig() {
  prefs.begin("appcfg", false);
  prefs.putString("tbHost", tbHost);
  prefs.putInt("tbPort", tbPort);
  prefs.putString("tbToken", tbToken);
  prefs.end();

  Serial.println("[CFG] Saved to NVS.");
}

// ---------- Wipe everything and reboot ----------
void wipeConfigAndRestart() {
  Serial.println("[RESET] Wiping WiFi + TB config...");

  // 1) Clear WiFiManager saved WiFi credentials
  WiFiManager wm;
  wm.resetSettings();

  // 2) Clear our ThingsBoard params
  prefs.begin("appcfg", false);
  prefs.clear();
  prefs.end();

  Serial.println("[RESET] Done. Restarting now...");
  delay(300);
  ESP.restart();
}

// ---------- Runtime reset button handler ----------
void handleResetButtonRuntime() {
  static uint32_t pressedAt = 0;

  if (digitalRead(RESET_PIN) == LOW) {
    if (pressedAt == 0) {
      pressedAt = millis();
      Serial.println("[RESET] Button pressed. Hold 3s to wipe config...");
    }
    if (millis() - pressedAt >= RESET_HOLD_MS) {
      wipeConfigAndRestart();
    }
  } else {
    pressedAt = 0;
  }
}

// ---------- Start captive portal if needed ----------
bool ensureWiFiAndConfig() {
  loadConfig();

  WiFi.mode(WIFI_STA);

  uint64_t chipid = ESP.getEfuseMac();
  String apName = "ESP32-Setup-" + String((uint32_t)(chipid & 0xFFFFFFFF), HEX);

  WiFiManager wm;
  wm.setDebugOutput(true);
  wm.setSaveConfigCallback(saveConfigCallback);

  // ---- Custom parameters (TB Host, Port, Token) ----
  char hostBuf[64];
  char portBuf[8];
  char tokenBuf[80];

  memset(hostBuf, 0, sizeof(hostBuf));
  memset(portBuf, 0, sizeof(portBuf));
  memset(tokenBuf, 0, sizeof(tokenBuf));

  tbHost.toCharArray(hostBuf, sizeof(hostBuf));
  String(tbPort).toCharArray(portBuf, sizeof(portBuf));
  tbToken.toCharArray(tokenBuf, sizeof(tokenBuf));

  WiFiManagerParameter p_tbHost("tbHost", "ThingsBoard Host/IP", hostBuf, 63);
  WiFiManagerParameter p_tbPort("tbPort", "ThingsBoard MQTT Port", portBuf, 7);
  WiFiManagerParameter p_tbToken("tbToken", "Device Access Token", tokenBuf, 79);

  wm.addParameter(&p_tbHost);
  wm.addParameter(&p_tbPort);
  wm.addParameter(&p_tbToken);

  wm.setConfigPortalTimeout(180);
  wm.setConnectTimeout(20);
  wm.setConnectRetries(3);

  Serial.println("[WiFi] AutoConnect...");
  bool ok = wm.autoConnect(apName.c_str()); // AP no password

  if (!ok) {
    Serial.println("[WiFi] Failed to connect or portal timed out.");
    return false;
  }

  Serial.println("[WiFi] Connected!");
  Serial.print("[WiFi] ESP32 IP: "); Serial.println(WiFi.localIP());

  // Read updated params from portal
  tbHost  = String(p_tbHost.getValue());
  tbPort  = String(p_tbPort.getValue()).toInt();
  tbToken = String(p_tbToken.getValue());

  // Minimal validation: if missing, force portal again
  if (tbHost.length() == 0 || tbToken.length() == 0 || tbPort <= 0) {
    Serial.println("[CFG] Missing TB Host/Port/Token. Opening portal again...");
    bool ok2 = wm.startConfigPortal(apName.c_str());
    if (!ok2) return false;

    tbHost  = String(p_tbHost.getValue());
    tbPort  = String(p_tbPort.getValue()).toInt();
    tbToken = String(p_tbToken.getValue());
  }

  if (shouldSaveConfig) {
    saveConfig();
    shouldSaveConfig = false;
  }

  return true;
}

// ---------- MQTT connect ----------
bool connectMQTT(uint32_t timeoutMs = 15000) {
  if (tbHost.length() == 0 || tbToken.length() == 0 || tbPort <= 0) {
    Serial.println("[MQTT] Missing TB config (host/token/port).");
    return false;
  }

  client.setServer(tbHost.c_str(), tbPort);
  client.setKeepAlive(60);

  Serial.print("[MQTT] Connecting to ");
  Serial.print(tbHost);
  Serial.print(":");
  Serial.println(tbPort);

  uint32_t start = millis();
  while (!client.connected() && (millis() - start) < timeoutMs) {
    String clientId = "esp32-lora-rx-" + String((uint32_t)ESP.getEfuseMac(), HEX);

    if (client.connect(clientId.c_str(), tbToken.c_str(), NULL)) {
      Serial.println("[MQTT] Connected!");
      return true;
    } else {
      Serial.print("[MQTT] Failed, state=");
      Serial.println(client.state());
      delay(1000);
    }
  }

  Serial.println("[MQTT] Timeout connect.");
  return false;
}

// ---------- helper: publish JSON safely ----------
bool publishTelemetryJson(const String& json) {
  String s = json;
  s.trim();
  if (s.length() < 2 || s[0] != '{' || s[s.length() - 1] != '}') {
    Serial.println("[WARN] Invalid JSON payload, skip.");
    return false;
  }

  bool ok = client.publish(TELEMETRY_TOPIC, s.c_str());
  Serial.print("[MQTT] publish: ");
  Serial.println(ok ? "OK" : "FAILED");
  return ok;
}

void setup() {
  Serial.begin(115200);
  delay(400);

  pinMode(RESET_PIN, INPUT_PULLUP);

  Serial.println("\n========================================");
  Serial.println(" ESP32 LoRa Receiver -> ThingsBoard MQTT ");
  Serial.println("  + Config Portal + Runtime Reset Button ");
  Serial.println("========================================");

  // ---- LoRa init ----
  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);

  while (!LoRa.begin(433E6)) {
    Serial.println("LoRa init failed, retry...");
    delay(500);
  }

  LoRa.setSpreadingFactor(7);
  LoRa.setSignalBandwidth(125E3);
  LoRa.setCodingRate4(8);
  LoRa.setTxPower(20);
  LoRa.setSyncWord(0x12);

  Serial.println("[LoRa] Initializing OK!");

  // ---- WiFi + Config portal ----
  if (!ensureWiFiAndConfig()) {
    Serial.println("[BOOT] Could not get WiFi/config. Rebooting in 3s...");
    delay(3000);
    ESP.restart();
  }

  // ---- MQTT ----
  connectMQTT();

  Serial.println("Ready. Waiting for LoRa packets...\n");
}

void loop() {
  // ✅ Reset works anytime (no power cut needed)
  handleResetButtonRuntime();

  // WiFi reconnect
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WiFi] Lost. Reconnecting...");
    if (!ensureWiFiAndConfig()) {
      delay(2000);
      return;
    }
  }

  // MQTT reconnect
  if (!client.connected()) {
    connectMQTT();
  }
  client.loop();

  // ---- LoRa receive ----
  int packetSize = LoRa.parsePacket();
  if (!packetSize) return;

  String msg = "";
  while (LoRa.available()) {
    msg += (char)LoRa.read();
  }
  int rssi = LoRa.packetRssi();

  Serial.print("[LoRa RX] ");
  Serial.print(msg);
  Serial.print(" | RSSI: ");
  Serial.println(rssi);

  // add RSSI into JSON
  String payload = msg;
  payload.trim();

  if (payload.endsWith("}")) {
    payload.remove(payload.length() - 1); // remove }
    payload += ",\"rssi\":" + String(rssi) + "}";
    publishTelemetryJson(payload);
  } else {
    Serial.println("[WARN] LoRa payload not ending with '}', skip.");
  }
}
