#include <Arduino.h>

const uint8_t LIGHT_PIN = A1;
const float PEAK_PRODUCTION_W = 10.0;
const unsigned long SEND_INTERVAL_MS = 5000;

void setup() {
  Serial.begin(9600);
}

void loop() {
  const int light = analogRead(LIGHT_PIN);
  const float productionW = light * PEAK_PRODUCTION_W / 1023.0;
  Serial.print(F("{\"light\":"));
  Serial.print(light);
  Serial.print(F(",\"production_w\":"));
  Serial.print(productionW, 2);
  Serial.println('}');
  delay(SEND_INTERVAL_MS);
}
