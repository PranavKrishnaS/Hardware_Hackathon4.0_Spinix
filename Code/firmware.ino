/*
  Glyph C5 Monitor - WiFi + WebSocket firmware
  Keeps: MPU6050 FFT, BMP280 temperature, HW-040 RPM,
         threshold configuration, Preferences, LEDs, shutdown output.
  Removes: BLE / NimBLE and BLE command queue.

  Libraries:
    ArduinoJson v7
    arduinoFFT v2.x
    Adafruit BMP280 Library
    WebSockets by Markus Sattler (Links2004)

  Board: ESP32C5 Dev Module
*/

#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include <arduinoFFT.h>
#include <Adafruit_BMP280.h>
#include <WebSocketsServer.h>

// -------- WiFi settings --------
const char* WIFI_SSID = "user";
const char* WIFI_PASS = "phoneix7";
const char* AP_SSID = "Glyph-C5";
const char* AP_PASS = "glyphc5pass";

// -------- Pins --------
// Preserves the original wiring: SCL=GPIO4, SDA=GPIO5.
#define PIN_SCL 4
#define PIN_SDA 5
#define PIN_ENC_A 9
#define PIN_ENC_B 10
#define PIN_LED_A 15
#define PIN_LED_B 8
#define PIN_SHUTDOWN 7

#define ENC_COUNTS_PER_REV 80
#define MPU_ADDR 0x68
#define BMP_ADDR 0x77
#define FFT_N 512
#define MAXTH 5

struct Threshold {
  float value;
  String message, level;
  bool shutdown;
};

Threshold thresholds[3][MAXTH];
int thresholdCount[3] = {0, 0, 0};
const char* KEYS[3] = {"vib", "temp", "rpm"};

float fsHz = 1000, fMin = 5, fMax = 400;
const char* DEFAULT_CFG =
  "{\"fs\":1000,\"fmin\":5,\"fmax\":400,\"s\":{"
  "\"vib\":[{\"v\":20,\"l\":\"info\",\"m\":\"Slight vibration\",\"sd\":false},{\"v\":60,\"l\":\"warn\",\"m\":\"High vibration\",\"sd\":false},{\"v\":120,\"l\":\"crit\",\"m\":\"Critical vibration!\",\"sd\":true}],"
  "\"temp\":[{\"v\":40,\"l\":\"info\",\"m\":\"Warming up\",\"sd\":false},{\"v\":60,\"l\":\"warn\",\"m\":\"Running hot\",\"sd\":false},{\"v\":80,\"l\":\"crit\",\"m\":\"Overheating!\",\"sd\":true}],"
  "\"rpm\":[{\"v\":1500,\"l\":\"warn\",\"m\":\"Speed high\",\"sd\":false},{\"v\":2500,\"l\":\"crit\",\"m\":\"Overspeed!\",\"sd\":true}]}}";

Preferences prefs;
Adafruit_BMP280 bmp;
WebSocketsServer ws(81);
SemaphoreHandle_t i2cMutex;

bool bmpOk = false, mpuOk = false, shutdownActive = false;
volatile float gFreq = 0, gAmp = 0;
volatile float gTemp = 0;
float gRpm = 0;
int gDir = 0;

// -------- Encoder --------
volatile long encCount = 0;
volatile uint8_t encPrev = 0;

void IRAM_ATTR encISR() {
  static const int8_t table[16] =
    {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
  encPrev = ((encPrev << 2) |
    (digitalRead(PIN_ENC_A) << 1) |
    digitalRead(PIN_ENC_B)) & 0x0F;
  encCount += table[encPrev];
}

// -------- Configuration --------
void applyCfg(JsonDocument& d) {
  if (d["fs"].is<float>()) fsHz = constrain((float)d["fs"], 100.f, 2000.f);
  if (d["fmin"].is<float>()) fMin = max(0.f, (float)d["fmin"]);
  if (d["fmax"].is<float>()) fMax = (float)d["fmax"];
  fMax = min(fMax, fsHz / 2);
  if (fMin >= fMax) fMin = 0;

  if (!d["s"].is<JsonObject>()) return;

  for (int k = 0; k < 3; k++) {
    if (!d["s"][KEYS[k]].is<JsonArray>()) continue;
    int n = 0;
    for (JsonObject o : d["s"][KEYS[k]].as<JsonArray>()) {
      if (n >= MAXTH) break;
      thresholds[k][n].value = o["v"] | 0.0f;
      thresholds[k][n].message = o["m"] | "";
      thresholds[k][n].level = o["l"] | "warn";
      thresholds[k][n].shutdown = o["sd"] | false;
      n++;
    }
    thresholdCount[k] = n;
  }
}

String buildCfg() {
  JsonDocument d;
  d["t"] = "cfg";
  d["fs"] = fsHz;
  d["fmin"] = fMin;
  d["fmax"] = fMax;

  JsonObject s = d["s"].to<JsonObject>();
  for (int k = 0; k < 3; k++) {
    JsonArray a = s[KEYS[k]].to<JsonArray>();
    for (int i = 0; i < thresholdCount[k]; i++) {
      JsonObject o = a.add<JsonObject>();
      o["v"] = thresholds[k][i].value;
      o["l"] = thresholds[k][i].level;
      o["m"] = thresholds[k][i].message;
      o["sd"] = thresholds[k][i].shutdown;
    }
  }

  String out;
  serializeJson(d, out);
  return out;
}

void saveCfg() {
  prefs.putString("cfg", buildCfg());
}

void loadCfg() {
  JsonDocument d;
  if (deserializeJson(d, prefs.getString("cfg", DEFAULT_CFG)))
    deserializeJson(d, DEFAULT_CFG);
  applyCfg(d);
}

// -------- WebSocket --------
void broadcast(const String& message) {
  String line=message;
  ws.broadcastTXT(line);
}

void reply(const char* type, const char* key, const char* value) {
  JsonDocument d;
  d["t"] = type;
  d[key] = value;
  String out;
  serializeJson(d, out);
  broadcast(out);
}

void doShutdown(bool on) {
  shutdownActive = on;
  digitalWrite(PIN_SHUTDOWN, on ? HIGH : LOW);
}

void handleCmd(const String& message) {
  JsonDocument d;
  if (deserializeJson(d, message)) {
    reply("err", "msg", "bad json");
    return;
  }

  String cmd = d["cmd"] | "";

  if (cmd == "get_cfg") {
    broadcast(buildCfg());
  } else if (cmd == "set_cfg" || cmd == "set_fft") {
    applyCfg(d);
    saveCfg();
    broadcast(buildCfg());
    reply("ack", "cmd", cmd.c_str());
  } else if (cmd == "shutdown") {
    doShutdown(true);
    reply("ack", "cmd", "shutdown");
  } else if (cmd == "release") {
    doShutdown(false);
    reply("ack", "cmd", "release");
  } else {
    reply("err", "msg", "unknown cmd");
  }
}

void wsEvent(uint8_t client, WStype_t type, uint8_t* payload, size_t length) {
  if (type == WStype_CONNECTED) Serial.printf("WS client %u connected\n", client);
  if (type == WStype_DISCONNECTED) Serial.printf("WS client %u disconnected\n", client);
  if (type == WStype_TEXT) {
    String message;
    message.reserve(length);
    for (size_t i = 0; i < length; i++) message += (char)payload[i];
    message.trim();
    if (message.length()) handleCmd(message);
  }
}

// -------- Status LEDs --------
void setLed(bool red, bool green) {
  digitalWrite(PIN_LED_A, red ? LOW : HIGH);
  digitalWrite(PIN_LED_B, green ? LOW : HIGH);
}

int levelRank(const String& level) {
  if (level == "crit") return 3;
  if (level == "warn") return 2;
  if (level == "info") return 1;
  return 0;
}

int worstLevel(const float values[3]) {
  int worst = 0;
  for (int k = 0; k < 3; k++) {
    float highest = -1e30f;
    int rank = 0;
    for (int i = 0; i < thresholdCount[k]; i++) {
      if (values[k] >= thresholds[k][i].value &&
          thresholds[k][i].value > highest) {
        highest = thresholds[k][i].value;
        rank = levelRank(thresholds[k][i].level);
      }
    }
    worst = max(worst, rank);
  }
  return worst;
}

void updateLed(const float values[3]) {
  static bool blink = false;
  blink = !blink;

  if (shutdownActive) setLed(blink, false);
  else {
    int level = worstLevel(values);
    if (level >= 3) setLed(true, false);
    else if (level == 2) setLed(true, true);
    else setLed(false, true);
  }
}

// -------- MPU6050 and FFT --------
void mpuWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
}

bool mpuRead(float& magnitude) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x3B);
  bool ok = Wire.endTransmission(false) == 0 &&
            Wire.requestFrom(MPU_ADDR, 6) == 6;

  int16_t x = 0, y = 0, z = 0;
  if (ok) {
    x = (Wire.read() << 8) | Wire.read();
    y = (Wire.read() << 8) | Wire.read();
    z = (Wire.read() << 8) | Wire.read();
  }

  if (ok)
    magnitude = sqrtf((float)x*x + (float)y*y + (float)z*z) / 4096.0f;
  return ok;
}

static double vReal[FFT_N], vImag[FFT_N];

void readBmp() {
  if (bmpOk) gTemp = bmp.readTemperature();
}

void fftTask(void*) {
  for (;;) {
    float sampleRate = fsHz;
    uint32_t period = (uint32_t)(1000000.0f / sampleRate);
    uint32_t next = micros();
    bool good = true;

    for (int i = 0; i < FFT_N; i++) {
      next += period;
      while ((int32_t)(micros() - next) < -2000) vTaskDelay(1);
      while ((int32_t)(micros() - next) < 0) {}

      float g;
      if (!mpuRead(g)) { good = false; g = 0; }
      vReal[i] = g;
      vImag[i] = 0;
    }

    mpuOk = good;
    if (!good) {
      Serial.println("MPU6050 read failed (check wiring/address)");
      readBmp();
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    double mean = 0;
    for (int i = 0; i < FFT_N; i++) mean += vReal[i];
    mean /= FFT_N;
    for (int i = 0; i < FFT_N; i++) vReal[i] -= mean;

    ArduinoFFT<double> fft(vReal, vImag, FFT_N, sampleRate);
    fft.windowing(FFTWindow::Hamming, FFTDirection::Forward);
    fft.compute(FFTDirection::Forward);
    fft.complexToMagnitude();

    double df = sampleRate / FFT_N;
    int lo = max(1, (int)ceil(fMin / df));
    int hi = min(FFT_N / 2 - 1, (int)floor(fMax / df));
    int best = -1;
    double peak = 0;

    for (int i = lo; i <= hi; i++) {
      if (vReal[i] > peak) { peak = vReal[i]; best = i; }
    }

    if (best > 0) {
      double a = vReal[best - 1], b = vReal[best], c = vReal[best + 1];
      double den = a - 2*b + c;
      double offset = fabs(den) > 1e-9 ? 0.5*(a-c)/den : 0;
      gFreq = (best + offset) * df;
      gAmp = peak * 4.0 / FFT_N;
    } else {
      gFreq = 0;
      gAmp = 0;
    }
    readBmp();                    // I2C is idle between FFT windows
    vTaskDelay(pdMS_TO_TICKS(20)); // give loop() / WiFi a guaranteed slice
  }
}

// -------- Setup --------
void setup() {
  Serial.begin(115200);
  // Wait for the USB-serial monitor to attach so early messages aren't lost
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  delay(500);
  Serial.printf("\n=== BOOT === reset reason code: %d (1=power-on, 3=software, 4=panic/crash, 7/8=watchdog)\n",
                (int)esp_reset_reason());

  pinMode(PIN_SHUTDOWN, OUTPUT);
  digitalWrite(PIN_SHUTDOWN, LOW);
  pinMode(PIN_LED_A, OUTPUT);
  pinMode(PIN_LED_B, OUTPUT);
  setLed(false, false);

  i2cMutex = xSemaphoreCreateMutex();
  prefs.begin("glyph", false);
  loadCfg();

  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  Serial.println("I2C started");
  {
    Wire.beginTransmission(MPU_ADDR);
    Wire.write(0x75);                       // WHO_AM_I
    bool okTx = Wire.endTransmission(false) == 0 && Wire.requestFrom(MPU_ADDR, 1) == 1;
    Serial.printf("MPU6050 WHO_AM_I: %s 0x%02X\n", okTx ? "read" : "FAILED", okTx ? Wire.read() : 0);
  }
  mpuWrite(0x6B, 0x00);
  mpuWrite(0x1C, 0x10);
  mpuWrite(0x1A, 0x00);
  mpuWrite(0x19, 0x00);

  bmpOk = bmp.begin(BMP_ADDR) || bmp.begin(0x76);
  Serial.printf("BMP280: %s\n", bmpOk ? "OK" : "NOT FOUND");
  if (bmpOk) {
    bmp.setSampling(Adafruit_BMP280::MODE_NORMAL,
                    Adafruit_BMP280::SAMPLING_X2,
                    Adafruit_BMP280::SAMPLING_X4,
                    Adafruit_BMP280::FILTER_X4,
                    Adafruit_BMP280::STANDBY_MS_250);
  }

  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  encPrev = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encISR, CHANGE);

  Serial.println("Connecting to WiFi...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  for (int i = 0; i < 20 && WiFi.status() != WL_CONNECTED; i++) delay(500);

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("WiFi IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    Serial.printf("WiFi failed -> started own network '%s' (pass '%s')\n", AP_SSID, AP_PASS);
    Serial.printf("AP IP: %s  <- join this WiFi on your PC, use this IP in the page\n", WiFi.softAPIP().toString().c_str());
  }

  MDNS.begin("glyph-c5");
  ws.begin();
  ws.onEvent(wsEvent);

  xTaskCreate(fftTask, "fft", 8192, nullptr, 2, nullptr);
  Serial.println("Glyph C5 WiFi/WebSocket monitor ready.");
  Serial.println("WebSocket port: 81");
}

// -------- Main loop --------
unsigned long tRpm = 0, tTx = 0, tTemp = 0;
long lastEnc = 0;

void loop() {
  ws.loop();
  unsigned long now = millis();

  if (now - tRpm >= 250) {
    long currentCount = encCount;
    float dt = (now - tRpm) / 1000.0f;
    tRpm = now;

    float instant = (currentCount - lastEnc) /
                    (float)ENC_COUNTS_PER_REV * 60.0f / dt;
    lastEnc = currentCount;
    gRpm = 0.5f * gRpm + 0.5f * instant;

    if (fabs(gRpm) < 0.5f) { gRpm = 0; gDir = 0; }
    else gDir = gRpm > 0 ? 1 : -1;
  }

  if (now - tTx >= 500) {
    tTx = now;

    float values[3] = {(float)gFreq, (float)gTemp, fabsf(gRpm)};
    for (int k = 0; k < 3 && !shutdownActive; k++) {
      for (int i = 0; i < thresholdCount[k]; i++) {
        if (thresholds[k][i].shutdown &&
            values[k] >= thresholds[k][i].value) {
          doShutdown(true);
          Serial.printf("Auto shutdown: %s\n", KEYS[k]);
        }
      }
    }

    updateLed(values);

    float f = isfinite((float)gFreq) ? (float)gFreq : 0;
    float a = isfinite((float)gAmp) ? (float)gAmp : 0;

    Serial.printf("Freq: %.1f Hz | Amp: %.3f g | Temp: %.1f C | RPM: %.0f | Dir: %d | WS clients: %d\n",
                  f, a, (float)gTemp, gRpm, gDir, ws.connectedClients());

    JsonDocument d;
    d["t"] = "d";
    d["f"] = f;
    d["a"] = a;
    d["T"] = (float)gTemp;
    d["r"] = gRpm;
    d["dir"] = gDir;
    d["off"] = shutdownActive;
    d["mpu"] = mpuOk;
    d["bmp"] = bmpOk;

    String out;
    serializeJson(d, out);
    broadcast(out);
  }

  delay(2);  // single-core chip: let other tasks (WiFi, idle) run
}