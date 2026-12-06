#include <SPIFFS.h>
#include <ArduinoJson.h>

#define SIM_SENSORS 1          // 1 = values typed in Serial, 0 = real pins (later)
#define PIN_BTN 0              // BOOT button
#define CFG_FILE  "/config.json"
#define HIST_FILE "/history.csv"
#define MAX_LINES 100
#define LOG_EVERY_MS 10000

struct Config { int soilMin = 30; float tempMax = 30.0; int lightMin = 20; int intervalMin = 10; };
Config cfg;

enum Mood { HAPPY, HOT, DARK, THIRSTY };
const char* MOOD_NAME[] = {"HAPPY", "HOT", "DARK", "THIRSTY"};

// Simulated sensor values (changed from Serial)
int   simSoil = 60, simLight = 70;
float simTemp = 22.0, simHum = 50.0;

// ---------- Flash: config ----------
void saveConfig() {
  JsonDocument doc;
  doc["soilMin"] = cfg.soilMin;
  doc["tempMax"] = cfg.tempMax;
  doc["lightMin"] = cfg.lightMin;
  doc["intervalMin"] = cfg.intervalMin;
  File f = SPIFFS.open(CFG_FILE, "w");
  serializeJson(doc, f);
  f.close();
}

void loadConfig() {
  File f = SPIFFS.open(CFG_FILE, "r");
  if (!f) { saveConfig(); return; }                 // first boot: write defaults
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) { saveConfig(); return; }                // corrupted file: reset defaults
  cfg.soilMin     = doc["soilMin"]     | cfg.soilMin;
  cfg.tempMax     = doc["tempMax"]     | cfg.tempMax;
  cfg.lightMin    = doc["lightMin"]    | cfg.lightMin;
  cfg.intervalMin = doc["intervalMin"] | cfg.intervalMin;
}

// ---------- Flash: history ----------
void trimHistory() {
  File f = SPIFFS.open(HIST_FILE, "r");
  int lines = 0;
  while (f.available()) if (f.read() == '\n') lines++;
  f.close();
  if (lines <= MAX_LINES) return;

  int skip = lines - MAX_LINES / 2;                 // keep the newest half
  String keep; int i = 0;
  f = SPIFFS.open(HIST_FILE, "r");
  while (f.available()) { String l = f.readStringUntil('\n'); if (i++ >= skip) keep += l + "\n"; }
  f.close();
  f = SPIFFS.open(HIST_FILE, "w");
  f.print(keep);
  f.close();
}

void logHistory(unsigned long ts, int soil, float t, float h, int light, const char* mood) {
  File f = SPIFFS.open(HIST_FILE, "a");
  if (!f) { Serial.println("history open failed"); return; }
  f.printf("%lu,%d,%.1f,%.1f,%d,%s\n", ts, soil, t, h, light, mood);
  f.close();
  trimHistory();
}

void dumpFile(const char* path) {
  File f = SPIFFS.open(path, "r");
  if (!f) { Serial.printf("(%s missing)\n", path); return; }
  Serial.printf("--- %s ---\n", path);
  while (f.available()) Serial.write(f.read());
  Serial.println("\n--- end ---");
  f.close();
}

// ---------- Sensors ----------
void readSensors(int &soil, float &t, float &h, int &light) {
#if SIM_SENSORS
  soil = simSoil; t = simTemp; h = simHum; light = simLight;
#else
  // real sensors added later (analogRead / DHT)
#endif
}

Mood computeMood(int soil, float t, int light) {
  if (soil < cfg.soilMin)   return THIRSTY;         // most urgent first
  if (t > cfg.tempMax)      return HOT;
  if (light < cfg.lightMin) return DARK;
  return HAPPY;
}

// ---------- Serial commands: s 20 | t 35 | l 10 | h 60 | dump | wipe ----------
void handleSerial() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n'); cmd.trim();
  if (cmd == "dump") { dumpFile(CFG_FILE); dumpFile(HIST_FILE); }
  else if (cmd == "wipe") { SPIFFS.remove(HIST_FILE); Serial.println("history wiped"); }
  else if (cmd.length() > 2) {
    float v = cmd.substring(2).toFloat();
    switch (cmd[0]) {
      case 's': simSoil = (int)v;  break;
      case 't': simTemp = v;       break;
      case 'l': simLight = (int)v; break;
      case 'h': simHum = v;        break;
      default: Serial.println("unknown command");
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(3000);
  pinMode(PIN_BTN, INPUT_PULLUP);
  if (!SPIFFS.begin(true)) Serial.println("SPIFFS mount failed");  // true = format if needed
  loadConfig();
  Serial.printf("Config: soilMin=%d tempMax=%.1f lightMin=%d interval=%dmin\n",
                cfg.soilMin, cfg.tempMax, cfg.lightMin, cfg.intervalMin);
  Serial.println("Commands: s <soil%> | t <temp> | l <light%> | h <hum> | dump | wipe");
}

void loop() {
  static Mood last = HAPPY;
  static unsigned long lastLog = 0;

  int soil, light; float t, h;
  readSensors(soil, t, h, light);
  Mood m = computeMood(soil, t, light);

  Serial.printf("soil=%d%% light=%d%% T=%.1fC H=%.1f%% -> %s\n", soil, light, t, h, MOOD_NAME[m]);

  if (m != last || millis() - lastLog >= LOG_EVERY_MS) {   // log on change or every 10 s
    logHistory(millis() / 1000, soil, t, h, light, MOOD_NAME[m]);
    lastLog = millis();
  }
  last = m;

  for (int i = 0; i < 20; i++) {                           // 2 s wait, still listening
    handleSerial();
    if (digitalRead(PIN_BTN) == LOW) { dumpFile(CFG_FILE); dumpFile(HIST_FILE); delay(500); }
    delay(100);
  }
}
