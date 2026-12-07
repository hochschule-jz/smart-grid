// House B "Storage": virtual battery for the smart grid (Keyestudio KS0085, Uno-compatible).
//
// Serial protocol, 9600 baud, one compact JSON object per line:
//   out: {"soc":73.5,"charge_w":10,"discharge_w":0,"mode":"charge"}  every 5 s and on every mode change
//   in:  {"method":"setMode","params":"charge"}                       params: charge | discharge | idle
// Lines starting with '#' are debug output and are not JSON.
//
// Local UI: LCD1602 (I2C) shows SOC and mode, button 1 (D4) cycles the mode,
// yellow LED (D5) is on while charging, white LED (D13) is on while discharging.

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ArduinoJson.h>

// ---- Battery model (change here) ----
const float CAPACITY_WH   = 50.0;   // virtual capacity in watt-hours
const float CHARGE_W      = 10.0;   // charging power in watts
const float DISCHARGE_W   = 8.0;    // discharging power in watts
const float TIME_SCALE    = 60.0;   // simulated seconds per real second (60: full charge in ~5 min)
const float START_SOC     = 50.0;   // percent at power-up

// ---- Timing ----
const unsigned long SIM_INTERVAL_MS  = 1000;
const unsigned long SEND_INTERVAL_MS = 5000;
const unsigned long DEBOUNCE_MS      = 30;

// ---- Pins (KS0085) ----
const uint8_t PIN_BUTTON1    = 4;
const uint8_t PIN_LED_YELLOW = 5;
const uint8_t PIN_LED_WHITE  = 13;
const uint8_t BUTTON_PRESSED = LOW;  // KS0085 buttons pull the pin low when pressed

enum Mode : uint8_t { MODE_IDLE, MODE_CHARGE, MODE_DISCHARGE };
const char *const MODE_NAMES[] = {"idle", "charge", "discharge"};

LiquidCrystal_I2C lcd27(0x27, 16, 2);
LiquidCrystal_I2C lcd3F(0x3F, 16, 2);
LiquidCrystal_I2C *lcd = nullptr;

float soc = START_SOC;
Mode mode = MODE_IDLE;

unsigned long lastSimMs = 0;
unsigned long lastSendMs = 0;

// Button debounce state
uint8_t buttonStable = !BUTTON_PRESSED;
uint8_t buttonLastRead = !BUTTON_PRESSED;
unsigned long buttonChangedMs = 0;

// Serial line buffer
char lineBuf[128];
uint8_t lineLen = 0;
bool lineOverflow = false;

// ---------------------------------------------------------------------------

float chargeW()    { return mode == MODE_CHARGE ? CHARGE_W : 0.0; }
float dischargeW() { return mode == MODE_DISCHARGE ? DISCHARGE_W : 0.0; }

bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

void setupLcd() {
  Wire.begin();
  if (i2cPresent(0x27)) {
    lcd = &lcd27;
  } else if (i2cPresent(0x3F)) {
    lcd = &lcd3F;
  } else {
    Serial.println(F("# lcd not found at 0x27 or 0x3F"));
    return;
  }
  lcd->init();
  lcd->backlight();
}

void updateLcd() {
  if (!lcd) return;
  char line[17];
  char socStr[7];
  dtostrf(soc, 5, 1, socStr);
  snprintf(line, sizeof(line), "SOC %s %%     ", socStr);
  lcd->setCursor(0, 0);
  lcd->print(line);

  if (mode == MODE_CHARGE) {
    snprintf(line, sizeof(line), "CHARGE    +%2dW  ", (int)CHARGE_W);
  } else if (mode == MODE_DISCHARGE) {
    snprintf(line, sizeof(line), "DISCHARGE -%2dW  ", (int)DISCHARGE_W);
  } else {
    snprintf(line, sizeof(line), "IDLE            ");
  }
  lcd->setCursor(0, 1);
  lcd->print(line);
}

void updateLeds() {
  digitalWrite(PIN_LED_YELLOW, mode == MODE_CHARGE ? HIGH : LOW);
  digitalWrite(PIN_LED_WHITE, mode == MODE_DISCHARGE ? HIGH : LOW);
}

void sendTelemetry() {
  char socStr[8];
  dtostrf(soc, 1, 1, socStr);

  JsonDocument doc;
  doc["soc"] = serialized(socStr);
  doc["charge_w"] = chargeW();
  doc["discharge_w"] = dischargeW();
  doc["mode"] = MODE_NAMES[mode];
  serializeJson(doc, Serial);
  Serial.print('\n');
  lastSendMs = millis();
}

// Set a new mode, refusing to charge a full or discharge an empty battery.
void setMode(Mode m) {
  if (m == MODE_CHARGE && soc >= 100.0) m = MODE_IDLE;
  if (m == MODE_DISCHARGE && soc <= 0.0) m = MODE_IDLE;
  mode = m;
  updateLeds();
  updateLcd();
}

void simulate(float realSeconds) {
  float simHours = realSeconds * TIME_SCALE / 3600.0;
  float deltaWh = (chargeW() - dischargeW()) * simHours;
  soc += deltaWh / CAPACITY_WH * 100.0;

  bool hitLimit = false;
  if (soc >= 100.0) {
    soc = 100.0;
    hitLimit = mode == MODE_CHARGE;
  } else if (soc <= 0.0) {
    soc = 0.0;
    hitLimit = mode == MODE_DISCHARGE;
  }
  if (hitLimit) {
    setMode(MODE_IDLE);
    sendTelemetry();
  } else {
    updateLcd();
  }
}

bool parseMode(const char *s, Mode &out) {
  if (!s) return false;
  for (uint8_t i = 0; i < 3; i++) {
    if (strcmp(s, MODE_NAMES[i]) == 0) {
      out = (Mode)i;
      return true;
    }
  }
  return false;
}

void handleLine(const char *line) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, line);
  if (err) {
    Serial.print(F("# bad json: "));
    Serial.println(err.c_str());
    return;
  }
  const char *method = doc["method"];
  if (!method || strcmp(method, "setMode") != 0) {
    Serial.println(F("# unknown method"));
    return;
  }
  // Accept "params":"charge" and also "params":{"mode":"charge"}
  const char *p = doc["params"].is<const char *>() ? doc["params"].as<const char *>()
                                                    : doc["params"]["mode"].as<const char *>();
  Mode m;
  if (!parseMode(p, m)) {
    Serial.println(F("# unknown mode"));
    return;
  }
  setMode(m);
  sendTelemetry();
}

void readSerial() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (!lineOverflow && lineLen > 0) {
        lineBuf[lineLen] = '\0';
        handleLine(lineBuf);
      }
      lineLen = 0;
      lineOverflow = false;
    } else if (lineLen < sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = c;
    } else {
      lineOverflow = true;
    }
  }
}

void readButton() {
  uint8_t r = digitalRead(PIN_BUTTON1);
  unsigned long now = millis();
  if (r != buttonLastRead) {
    buttonLastRead = r;
    buttonChangedMs = now;
  }
  if (r != buttonStable && now - buttonChangedMs >= DEBOUNCE_MS) {
    buttonStable = r;
    if (buttonStable == BUTTON_PRESSED) {
      setMode((Mode)((mode + 1) % 3));
      sendTelemetry();
    }
  }
}

// ---------------------------------------------------------------------------

void setup() {
  Serial.begin(9600);
  pinMode(PIN_BUTTON1, INPUT);
  pinMode(PIN_LED_YELLOW, OUTPUT);
  pinMode(PIN_LED_WHITE, OUTPUT);
  buttonStable = buttonLastRead = digitalRead(PIN_BUTTON1);

  setupLcd();
  setMode(MODE_IDLE);
  Serial.println(F("# house-b-storage ready"));
  lastSimMs = millis();
  sendTelemetry();
}

void loop() {
  unsigned long now = millis();
  readSerial();
  readButton();

  if (now - lastSimMs >= SIM_INTERVAL_MS) {
    simulate((now - lastSimMs) / 1000.0);
    lastSimMs = now;
  }
  if (millis() - lastSendMs >= SEND_INTERVAL_MS) {
    sendTelemetry();
  }
}
