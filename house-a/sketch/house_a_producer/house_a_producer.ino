#include <Arduino.h>
#include <ArduinoJson.h>

const uint8_t LIGHT_PIN = A1;
const uint8_t LED_PIN = 5;
const float PEAK_PRODUCTION_W = 10.0;
const unsigned long SEND_INTERVAL_MS = 5000;

unsigned long lastPeriodicMs;

void sendTelemetry() {
  const int light = analogRead(LIGHT_PIN);
  const float productionW = light * PEAK_PRODUCTION_W / 1023.0;
  Serial.print(F("{\"light\":"));
  Serial.print(light);
  Serial.print(F(",\"production_w\":"));
  Serial.print(productionW, 2);
  Serial.print(F(",\"led_on\":"));
  Serial.print(digitalRead(LED_PIN) == HIGH ? F("true") : F("false"));
  Serial.println('}');
}

void handleCommand(const char *line) {
  JsonDocument command;
  if (deserializeJson(command, line) || command["method"] != "setLed" ||
      !command["params"].is<bool>()) return;

  digitalWrite(LED_PIN, command["params"].as<bool>() ? HIGH : LOW);
  sendTelemetry();
}

void readCommands() {
  static char line[96];
  static size_t length = 0;
  static bool overflow = false;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') {
      if (!overflow && length) {
        line[length] = '\0';
        handleCommand(line);
      }
      length = 0;
      overflow = false;
    } else if (length < sizeof(line) - 1) {
      line[length++] = c;
    } else {
      overflow = true;
    }
  }
}

void setup() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  Serial.begin(9600);
  lastPeriodicMs = millis();
  sendTelemetry();
}

void loop() {
  readCommands();
  if (millis() - lastPeriodicMs >= SEND_INTERVAL_MS) {
    lastPeriodicMs = millis();
    sendTelemetry();
  }
}
