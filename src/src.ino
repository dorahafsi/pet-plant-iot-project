#include <DHT.h>

#define PIN_SOIL 34
#define PIN_LDR  35
#define PIN_DHT  4
#define PIN_BTN  33
#define PIN_BUZ  14
const int LEDS[3] = {25, 26, 27};     // green, yellow, red

// Thresholds: will be loaded from config.json in step 3
struct Config { int soilMin = 30; float tempMax = 30.0; int lightMin = 20; };
Config cfg;

// Calibration: raw ADC at 0% and 100%. Real sensor: measure dry and wet.
const int SOIL_DRY = 0,  SOIL_WET = 4095;
const int LDR_DARK = 0,  LDR_LIGHT = 4095;

enum Mood { HAPPY, HOT, DARK, THIRSTY };
const char* MOOD_NAME[] = {"HAPPY", "HOT", "DARK", "THIRSTY"};

DHT dht(PIN_DHT, DHT22);

int readAvg(int pin, int n = 10) {
    long s = 0;
    for (int i = 0; i < n; i++) { s += analogRead(pin); delay(2); }
    return s / n;
    }

    int toPct(int raw, int lo, int hi) {
    return constrain(map(raw, lo, hi, 0, 100), 0, 100);
}

Mood computeMood(int soil, float t, int light) {
    if (soil < cfg.soilMin) return THIRSTY;   // highest priority
    if (t > cfg.tempMax)    return HOT;
    if (light < cfg.lightMin) return DARK;
    return HAPPY;
}

void showMood(Mood m) {
    digitalWrite(LEDS[0], m == HAPPY);
    digitalWrite(LEDS[1], m == HOT || m == DARK);
    digitalWrite(LEDS[2], m == THIRSTY);
}

void setup() {
    Serial.begin(115200);
    dht.begin();
    delay(1000);
    for (int i = 0; i < 3; i++) pinMode(LEDS[i], OUTPUT);
    pinMode(PIN_BTN, INPUT_PULLUP);
}

void loop() {

    static Mood last = HAPPY;

    int soil  = toPct(readAvg(PIN_SOIL), SOIL_DRY, SOIL_WET);
    int light = toPct(readAvg(PIN_LDR),  LDR_DARK, LDR_LIGHT);
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (isnan(t) || isnan(h)) { Serial.println("DHT read error"); delay(2000); return; }

    Mood m = computeMood(soil, t, light);
    showMood(m);
    if (m != last && m == THIRSTY) tone(PIN_BUZ, 1000, 300);   // beep once on change
    last = m;

    Serial.printf("soil=%d%% light=%d%% T=%.1fC H=%.1f%% -> %s\n",
                soil, light, t, h, MOOD_NAME[m]);
    delay(2000);                                               // DHT22 needs >= 2 s
}
