#include <SPIFFS.h>
#include <ArduinoJson.h>
#include <time.h>
#include "esp_sleep.h"

#include <WiFi.h>
#include <PubSubClient.h>
#include "secrets.h"
#include "webpage.h"

#include <ESPAsyncWebServer.h>
AsyncWebServer server(80);
unsigned long lastActivity = 0;
bool pushCfg = false;      // true = config changed on the web page, mirror it to MQTT

#define SIM_SENSORS      1
#define PIN_BTN          0        // BOOT button = wake-up + config mode
#define CFG_FILE         "/config.json"
#define HIST_FILE        "/history.csv"
#define MAX_LINES        100
#define DEMO_SLEEP_SEC   20       // demo: 20 s. Set 0 to use cfg.intervalMin (minutes)
#define AWAKE_WINDOW_MS  10000    // demo only: time to type simulated values (0 in final)
#define CONFIG_WINDOW_MS 120000   // button wake: stays awake (web page comes in step 6)

#define IDLE_MS 60000 //sleeps after 1 min of inactivity
#define TIMER_WAKE 1 //1=periodic wake and 0 BOOT button only


#define MQTT_HOST "broker.hivemq.com"
#define MQTT_PORT 1883

bool cfgUpdated = false;
bool timeSynced = false;

WiFiClient net;
PubSubClient mqtt(net);
String baseTopic; 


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


//__________WIFI MQTT THING____________________


//looking for wifi problem fix 
/*void wifiDebug() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  delay(200);
  int n = WiFi.scanNetworks();
  Serial.printf("Looking for [%s] (len %d)\n", WIFI_SSID, strlen(WIFI_SSID));
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    Serial.printf("[%s] len=%d rssi=%d ch=%d enc=%d %s\n", s.c_str(), s.length(),
                  WiFi.RSSI(i), WiFi.channel(i), WiFi.encryptionType(i),
                  s == WIFI_SSID ? "<== MATCH" : "");
  }
}*/


bool connectWiFi(unsigned long timeout=20000){
    WiFi.mode(WIFI_STA);

    /*int n = WiFi.scanNetworks();
    for (int i = 0; i < n; i++) Serial.println(WiFi.SSID(i));*/

    WiFi.begin(WIFI_SSID, WIFI_PASS);
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeout) delay(100);
    Serial.printf("WiFi status code: %d\n", WiFi.status());
    return WiFi.status() == WL_CONNECTED;
}

void radioOff(){
    mqtt.disconnect();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}


//called when a retained config msg arrives
void onMqtt(char* topic, byte* payload, unsigned int len){

    if (pushCfg) return;

    JsonDocument doc;
    if(deserializeJson(doc, payload, len)){Serial.println("bad json config"); return;}

    Config n = cfg;
    n.soilMin=doc["soilMin"] | cfg.soilMin;
    n.tempMax=doc["tempMax"] | cfg.tempMax;
    n.lightMin=doc["lightMin"] | cfg.lightMin;
    n.intervalMin=doc["intervalMin"] | cfg.intervalMin;

    bool changed = n.soilMin != cfg.soilMin || n.tempMax != cfg.tempMax ||
    n.lightMin != cfg.lightMin || n.intervalMin != cfg.intervalMin;

    if (changed) { cfg = n; saveConfig(); cfgUpdated=true;}

}

//NTP TIMESTAMPS_____________________________________________________

bool syncTime() {
    if (timeSynced) return true;                         // once per boot is enough
    configTime(3600, 0, "pool.ntp.org", "time.google.com");   // Tunisia = UTC+1
    unsigned long t0 = millis();
    while (time(nullptr) < 1700000000 && millis() - t0 < 5000) delay(100);
    timeSynced = time(nullptr) >= 1700000000;            // epoch > Nov 2023 = valid
    return timeSynced;
}

String nowStr() {
    time_t n = time(nullptr);
    if (n < 1700000000) return "no-time";
    struct tm tmv; localtime_r(&n, &tmv);
    char b[24]; strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &tmv);
    return String(b);
}

bool mqttSync(int soil, float t, float h, int light, const char* mood){
    if (!connectWiFi()){Serial.println("wifi failed"); radioOff(); return false;}

    syncTime();

    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqtt);
    mqtt.setBufferSize(512);
    if (!mqtt.connect(baseTopic.c_str())){Serial.println("mqtt failed"); radioOff(); return false;}

    mqtt.subscribe((baseTopic + "/config").c_str());

    JsonDocument d;
    d["soil"]=soil;
    d["temp"]=t;
    d["hum"]=h;
    d["light"]=light;
    d["mood"]=mood;
    d["boot"]=bootCount;
    d["ts"]=(long)time(nullptr);
    char buff[256];
    serializeJson(d, buff, sizeof(buff));
    mqtt.publish((baseTopic + "/status").c_str(), buff, true); //true aka retained

    unsigned long t0=millis();
    while (millis() - t0 <1500){mqtt.loop(); delay(10);} //let the config arrive
    
    if (pushCfg) {
        JsonDocument c;
        c["soilMin"] = cfg.soilMin; c["tempMax"] = cfg.tempMax;
        c["lightMin"] = cfg.lightMin; c["intervalMin"] = cfg.intervalMin;
        char b[160]; serializeJson(c, b, sizeof(b));
        mqtt.publish((baseTopic + "/config").c_str(), b, true);
        mqtt.loop();
        pushCfg = false;
}

    radioOff();

    if (cfgUpdated) { Serial.println("config updated from mqtt"); cfgUpdated = false; }
    Serial.println("mqtt sync done");
    return true;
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
    #if TIMER_WAKE 
    esp_sleep_enable_timer_wakeup(sleepSec * 1000000ULL); 
    #endif // wake source 1: timer (us)
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);            // wake source 2: GPIO0 goes LOW
    esp_deep_sleep_start();                                 // never returns: wake = reboot
}

void runWindow(unsigned long ms){
    unsigned long t0=millis();
    while(millis()-t0 <ms){
        if(Serial.available()) t0=millis(); //restart the timer when sth happens
        handleSerial();
        delay(50);
    }
}

//web server functions part

void startWebConfig() {
    if (!connectWiFi(15000)) { Serial.println("WiFi failed, no web page"); return; }
    syncTime();
    Serial.println("Config page: http://" + WiFi.localIP().toString());

    server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
        lastActivity = millis();
        r->send(200, "text/html", PAGE);
  });

    server.on("/api/status", HTTP_GET, [](AsyncWebServerRequest* r) {
        lastActivity = millis();
        int soil, light; float t, h;
        readSensors(soil, t, h, light);
        JsonDocument d;
        d["soil"] = soil; d["temp"] = t; d["hum"] = h; d["light"] = light;
        d["mood"] = MOOD_NAME[computeMood(soil, t, light)];
        String out; serializeJson(d, out);
        r->send(200, "application/json", out);
  });

    server.on("/api/config", HTTP_GET, [](AsyncWebServerRequest* r) {
        lastActivity = millis();
        JsonDocument d;
        d["soilMin"] = cfg.soilMin; d["tempMax"] = cfg.tempMax;
        d["lightMin"] = cfg.lightMin; d["intervalMin"] = cfg.intervalMin;
        String out; serializeJson(d, out);
        r->send(200, "application/json", out);
  });

    server.on("/api/config", HTTP_POST, [](AsyncWebServerRequest* r) {
        lastActivity = millis();
        auto num = [&](const char* k, float cur) {
            return r->hasParam(k, true) ? r->getParam(k, true)->value().toFloat() : cur;
        };
        cfg.soilMin     = constrain((int)num("soilMin", cfg.soilMin), 0, 100);
        cfg.tempMax     = constrain(num("tempMax", cfg.tempMax), -20.0f, 60.0f);
        cfg.lightMin    = constrain((int)num("lightMin", cfg.lightMin), 0, 100);
        cfg.intervalMin = constrain((int)num("intervalMin", cfg.intervalMin), 1, 1440);
        saveConfig();
        pushCfg = true;
        r->send(200, "text/plain", "saved");
  });

    server.on("/api/history", HTTP_GET, [](AsyncWebServerRequest* r) {
        lastActivity = millis();
        if (SPIFFS.exists(HIST_FILE)) r->send(SPIFFS, HIST_FILE, "text/plain");
        else r->send(200, "text/plain", "");
        });

    server.begin();
}

void runConfigWindow() {                  // stays awake while the page is used
    lastActivity = millis();
    while (millis() - lastActivity < IDLE_MS) {
        if (Serial.available()) lastActivity = millis();
        handleSerial();
        delay(50);
  }
}

void setup() {
    setCpuFrequencyMhz(80);                                 // lower clock, no WiFi needed yet
    Serial.begin(115200);

    setenv("TZ","<+01>-1",1);
    tzset();

    baseTopic = "insat/plantpet/" + String((uint32_t)ESP.getEfuseMac(), HEX);
    Serial.println("Topic base: " + baseTopic);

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
    //runWindow(CONFIG_WINDOW_MS);
    startWebConfig();
    runConfigWindow();
    server.end();
    } else if (AWAKE_WINDOW_MS) {
    Serial.println("Commands: s <soil%> | t <temp> | l <light%> | h <hum> | dump | wipe");
    //runWindow(AWAKE_WINDOW_MS);
    runWindow(AWAKE_WINDOW_MS);
    }

    int soil, light; float t, h;
    readSensors(soil, t, h, light);
    Mood m = computeMood(soil, t, light);
    
    mqttSync(soil, t, h, light, MOOD_NAME[m]);              // WiFi on: NTP syncs here
    logHistory(time(nullptr), soil, t, h, light, MOOD_NAME[m]);
    Serial.printf("[%s] soil=%d%% light=%d%% T=%.1fC H=%.1f%% -> %s (logged)\n",
                nowStr().c_str(), soil, light, t, h, MOOD_NAME[m]);

    goToSleep();
}

void loop() {}   // never reached: the device sleeps at the end of setup() 