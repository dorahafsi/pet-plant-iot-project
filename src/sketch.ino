#include "DHTesp.h"

#define PIN_SOIL 34
#define PIN_LDR  35
#define PIN_DHT  4
#define PIN_BTN  33
const int LEDS[3] = {25, 26, 27};   // green, yellow, red

DHTesp dht;

void setup() {
  Serial.begin(115200);
  dht.setup(PIN_DHT, DHTesp::DHT22);
  for (int i = 0; i < 3; i++) pinMode(LEDS[i], OUTPUT);
  pinMode(PIN_BTN, INPUT_PULLUP);
}

void loop() {
  int soil = analogRead(PIN_SOIL);          // 0..4095
  int ldr  = analogRead(PIN_LDR);           // 0..4095
  TempAndHumidity d = dht.getTempAndHumidity();
  Serial.printf("soil=%d ldr=%d T=%.1f H=%.1f btn=%d\n",
                soil, ldr, d.temperature, d.humidity, digitalRead(PIN_BTN));
  delay(1000);
}