#include <SPIFFS.h>
#include <ArduinoJson.h>
#include "esp_sleep.h"

#define SIM_SENSORS      1
#define PIN_BTN          0        // BOOT button = wake-up + config mode
#define CFG_FILE         "/config.json"
#define HIST_FILE        "/history.csv"
#define MAX_LINES        100
#define DEMO_SLEEP_SEC   20       // demo: 20 s. Set 0 to use cfg.intervalMin (minutes)
#define AWAKE_WINDOW_MS  60000    // demo only: time to type simulated values (0 in final)
#define CONFIG_WINDOW_MS 120000   // button wake: stays awake (web page comes in step 6)

#define IDLE_MS 60000 //sleeps after 1 min of inactivity
#define TIMER_WAKE 0 //1=periodic wake and 0 BOOT button only


struct Config { int soilMin = 30; float tempMax = 30.0; int lightMin = 20; int intervalMin = 10; };
Config cfg;

enum Mood { HAPPY, HOT, DARK, THIRSTY };
const char* MOOD_NAME[] = {"HAPPY", "HOT", "DARK", "THIRSTY"};

// RTC memory survives deep sleep (normal RAM does not)
RTC_DATA_ATTR int bootCount = 0;
RTC_DATA_ATTR unsigned long virtualSec = 0;          // time counted across sleeps (NTP in step 8)
RTC_DATA_ATTR int   simSoil = 60, simLight = 70;
RTC_DATA_ATTR float simTemp = 22.0, simHum = 50.0;

// ---------- Flash: config ----------
void saveConfig() {
  JsonDocument doc;
  doc["soilMin"] = cfg.soilMin;   doc["tempMax"] = cfg.tempMax;
  doc["lightMin"] = cfg.lightMin; doc["intervalMin"] = cfg.intervalMin;
  File f = SPIFFS.open(CFG_FILE, "w");
  serializeJson(doc, f);
  f.close();
}
void loadConfig() {
  File f = SPIFFS.open(CFG_FILE, "r");
  if (!f) { saveConfig(); return; }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) { saveConfig(); return; }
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
  int skip = lines - MAX_LINES / 2;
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

// ---------- Sensors + logic ----------
void readSensors(int &soil, float &t, float &h, int &light) {
#if SIM_SENSORS
  soil = simSoil; t = simTemp; h = simHum; light = simLight;
#endif
}
Mood computeMood(int soil, float t, int light) {
  if (soil < cfg.soilMin)   return THIRSTY;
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
      default: Serial.println("unknown command"); return;
    }
    Serial.println("ok");
  }
}
void runWindow(unsigned long ms) {
  unsigned long t0 = millis();
  while (millis() - t0 < ms) { handleSerial(); delay(50); }
}

// ---------- Power ----------
const char* causeName(esp_sleep_wakeup_cause_t c) {
  switch (c) {
    case ESP_SLEEP_WAKEUP_TIMER: return "TIMER";
    case ESP_SLEEP_WAKEUP_EXT0:  return "BUTTON (ext0)";
    default:                     return "POWER-ON / RESET";
  }
}

void goToSleep() {
  unsigned long sleepSec = DEMO_SLEEP_SEC ? DEMO_SLEEP_SEC : cfg.intervalMin * 60UL;
  virtualSec += millis() / 1000 + sleepSec;
  Serial.printf("Sleeping %lu s (BOOT button = config mode)\n", sleepSec);
  Serial.flush();
  if TIMER_WAKE {
  esp_sleep_enable_timer_wakeup(sleepSec * 1000000ULL); }  // wake source 1: timer (us)
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);            // wake source 2: GPIO0 goes LOW
  esp_deep_sleep_start();                                 // never returns: wake = reboot
}

void runWindow(unsigned long ms){
    unsigned long t0=millis();
    while(millis()-t0 <ms){
        if(Seriel.available()) t0=millis(); //restart the timer when sth happens
        handleSerial();
        delay(50);
    }
}

void setup() {
  setCpuFrequencyMhz(80);                                 // lower clock, no WiFi needed yet
  Serial.begin(115200);
  delay(500);
  pinMode(PIN_BTN, INPUT_PULLUP);
  if (!SPIFFS.begin(true)) Serial.println("SPIFFS mount failed");
  loadConfig();

  bootCount++;
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  Serial.printf("\n=== Boot #%d | wake: %s ===\n", bootCount, causeName(cause));
  Serial.printf("Config: soilMin=%d tempMax=%.1f lightMin=%d interval=%dmin\n",
                cfg.soilMin, cfg.tempMax, cfg.lightMin, cfg.intervalMin);

  if (cause == ESP_SLEEP_WAKEUP_EXT0) {
    Serial.println(">> CONFIG MODE (web page comes in step 6). Commands: dump, wipe");
    runWindow(CONFIG_WINDOW_MS);
  } else if (AWAKE_WINDOW_MS) {
    Serial.println("Commands: s <soil%> | t <temp> | l <light%> | h <hum> | dump | wipe");
    runWindow(AWAKE_WINDOW_MS);
  }

  int soil, light; float t, h;
  readSensors(soil, t, h, light);
  Mood m = computeMood(soil, t, light);
  logHistory(virtualSec + millis() / 1000, soil, t, h, light, MOOD_NAME[m]);
  Serial.printf("soil=%d%% light=%d%% T=%.1fC H=%.1f%% -> %s (logged)\n",
                soil, light, t, h, MOOD_NAME[m]);

  goToSleep();
}

void loop() {}   // never reached: the device sleeps at the end of setup()