#include <BluetoothSerial.h>
#include <LoRa.h>
#include <SPI.h>

// ================= LoRa Pins =================
#define LORA_SS   5
#define LORA_RST  4
#define LORA_DIO0 2

// ================= OBD / Bluetooth =================
BluetoothSerial SerialBT;

// MAC دستگاه ELM شما:
uint8_t ELM_MAC[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xBA};
const char* PINS[] = {"1234", "0000"};

String rxBuf;

// هر 5 ثانیه یک فریم کامل
const uint32_t FRAME_INTERVAL_MS = 5000;
uint32_t lastFrame = 0;

uint32_t frameCounter = 0;

// ---------- Bluetooth helpers ----------
void btReadUntilPrompt(uint32_t timeoutMs) {
  rxBuf = "";
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    while (SerialBT.available()) {
      char c = (char)SerialBT.read();
      rxBuf += c;
      if (c == '>') return;
    }
    delay(2);
  }
}

String normalize(String s) {
  s.toUpperCase();
  s.replace("\r", "");
  s.replace("\n", "");
  s.replace(" ", "");
  s.replace(">", "");
  return s;
}

void sendCmdWait(const char* cmd, uint32_t timeoutMs = 900) {
  SerialBT.print(cmd);
  SerialBT.print("\r");
  btReadUntilPrompt(timeoutMs);
}

bool connectWithPin(const char* pin) {
  SerialBT.setPin(pin);
  delay(150);
  Serial.printf("Trying PIN %s ... ", pin);
  bool ok = SerialBT.connect(ELM_MAC);
  Serial.println(ok ? "CONNECTED" : "FAILED");
  return ok;
}

// ---------- Parse helpers ----------
bool extractPIDBytes(const String& raw, const char* pidHex, int neededBytes, uint8_t* out) {
  String s = normalize(raw);
  String key = "41";
  key += pidHex;

  int idx = s.indexOf(key);
  if (idx < 0) return false;

  int dataStart = idx + key.length();
  int requiredLen = neededBytes * 2;
  if (dataStart + requiredLen > (int)s.length()) return false;

  for (int i = 0; i < neededBytes; i++) {
    String hb = s.substring(dataStart + i*2, dataStart + i*2 + 2);
    char* endp = nullptr;
    long v = strtol(hb.c_str(), &endp, 16);
    if (endp == hb.c_str()) return false;
    out[i] = (uint8_t)v;
  }
  return true;
}

bool pid_u8(const char* pid, uint8_t &A) {
  uint8_t out[1];
  if (!extractPIDBytes(rxBuf, pid, 1, out)) return false;
  A = out[0];
  return true;
}

bool pid_u16(const char* pid, uint16_t &AB) {
  uint8_t out[2];
  if (!extractPIDBytes(rxBuf, pid, 2, out)) return false;
  AB = ((uint16_t)out[0] << 8) | out[1];
  return true;
}

bool requestPID01(const char* pidHex, uint32_t timeoutMs=900) {
  char cmd[8];
  snprintf(cmd, sizeof(cmd), "01%s", pidHex);
  sendCmdWait(cmd, timeoutMs);
  String s = normalize(rxBuf);
  String okKey = "41";
  okKey += pidHex;
  return (s.indexOf(okKey) != -1);
}

bool readVoltageATRV(float &v) {
  sendCmdWait("ATRV", 900);
  String s = rxBuf;
  s.replace(">", "");
  s.replace("\r", "");
  s.replace("\n", "");
  s.trim();
  s.replace("V", "");
  s.trim();
  v = s.toFloat();
  return (v > 0.1f);
}

// ---------- Build JSON frame ----------
String buildOBDJsonFrame() {
  // مقادیر را خالی/پیشفرض می‌گذاریم
  float rpm = NAN, load = NAN, throttle = NAN, timing = NAN, maf = NAN, volt = NAN;
  int speed = INT32_MIN, coolant = INT32_MIN, iat = INT32_MIN, mapkpa = INT32_MIN;

  // Load (0104)
  if (requestPID01("04", 1000)) {
    uint8_t A;
    if (pid_u8("04", A)) load = (A * 100.0f) / 255.0f;
  }

  // Coolant (0105)
  if (requestPID01("05", 1000)) {
    uint8_t A;
    if (pid_u8("05", A)) coolant = (int)A - 40;
  }

  // MAP (010B)
  if (requestPID01("0B", 1000)) {
    uint8_t A;
    if (pid_u8("0B", A)) mapkpa = (int)A;
  }

  // RPM (010C)
  if (requestPID01("0C", 1000)) {
    uint16_t AB;
    if (pid_u16("0C", AB)) rpm = AB / 4.0f;
  }

  // Speed (010D)
  if (requestPID01("0D", 1000)) {
    uint8_t A;
    if (pid_u8("0D", A)) speed = (int)A;
  }

  // Timing (010E)
  if (requestPID01("0E", 1000)) {
    uint8_t A;
    if (pid_u8("0E", A)) timing = (A / 2.0f) - 64.0f;
  }

  // IAT (010F)
  if (requestPID01("0F", 1000)) {
    uint8_t A;
    if (pid_u8("0F", A)) iat = (int)A - 40;
  }

  // Throttle (0111)
  if (requestPID01("11", 1000)) {
    uint8_t A;
    if (pid_u8("11", A)) throttle = (A * 100.0f) / 255.0f;
  }

  // MAF (0110) - ممکنه NO DATA باشه
  if (requestPID01("10", 1000)) {
    uint16_t AB;
    if (pid_u16("10", AB)) maf = AB / 100.0f;
  }

  // Voltage fallback via ATRV (تقریباً همیشه جواب می‌دهد)
  readVoltageATRV(volt);

  // ساخت JSON کوتاه و سبک
  // (null برای چیزهایی که نداریم)
  String json = "{";
  json += "\"node\":\"car01\",";
  json += "\"cnt\":" + String(frameCounter++) + ",";
  json += "\"rpm\":" + (isnan(rpm) ? String("null") : String(rpm, 1)) + ",";
  json += "\"speed\":" + (speed == INT32_MIN ? String("null") : String(speed)) + ",";
  json += "\"coolant\":" + (coolant == INT32_MIN ? String("null") : String(coolant)) + ",";
  json += "\"iat\":" + (iat == INT32_MIN ? String("null") : String(iat)) + ",";
  json += "\"map\":" + (mapkpa == INT32_MIN ? String("null") : String(mapkpa)) + ",";
  json += "\"load\":" + (isnan(load) ? String("null") : String(load, 1)) + ",";
  json += "\"throttle\":" + (isnan(throttle) ? String("null") : String(throttle, 1)) + ",";
  json += "\"timing\":" + (isnan(timing) ? String("null") : String(timing, 1)) + ",";
  json += "\"maf\":" + (isnan(maf) ? String("null") : String(maf, 2)) + ",";
  json += "\"voltage\":" + (isnan(volt) ? String("null") : String(volt, 2));
  json += "}";

  return json;
}

// ---------- LoRa send ----------
void sendLoRaMessage(const String& msg) {
  LoRa.beginPacket();
  // اگر پیام طولانی شد، بهتره chunk کنیم؛ فعلاً معمولاً زیر 200B است
  LoRa.print(msg);
  LoRa.endPacket();

  Serial.print("LoRa TX: ");
  Serial.println(msg);
}

// ===================== setup / loop =====================
void setup() {
  Serial.begin(115200);
  delay(300);

  Serial.println("\n========================================");
  Serial.println(" ESP32 OBD (BT) -> LoRa Sender (5s) ");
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

  Serial.println("LoRa Initializing OK!");

  // ---- Bluetooth init ----
  if (!SerialBT.begin("ESP32_OBD_Master", true)) {
    Serial.println("BluetoothSerial begin failed!");
    while (true) delay(1000);
  }

  Serial.println("Connecting to ELM...");
  bool ok = false;
  for (auto pin : PINS) {
    if (connectWithPin(pin)) { ok = true; break; }
    delay(300);
  }
  if (!ok) {
    Serial.println("ELM connection failed.");
    while (true) delay(1000);
  }

  // ---- ELM init ----
  sendCmdWait("ATZ", 1500);
  sendCmdWait("ATE0", 900);
  sendCmdWait("ATL0", 900);
  sendCmdWait("ATS0", 900);
  sendCmdWait("ATH0", 900);
  sendCmdWait("ATAT1", 900);
  sendCmdWait("ATSP0", 1500);

  Serial.println("OBD init OK. Sending frame every 5 seconds...\n");
  lastFrame = millis();
}

void loop() {
  if (millis() - lastFrame >= FRAME_INTERVAL_MS) {
    lastFrame = millis();

    // 1) OBD JSON بساز
    String payload = buildOBDJsonFrame();

    // 2) با LoRa بفرست
    sendLoRaMessage(payload);
  }
}