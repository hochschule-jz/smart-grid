#include <Arduino.h>
#include <avr/pgmspace.h>
#include <stdio.h>
#include <string.h>

#include "energy_simulation.h"

using namespace HouseC;

#ifndef HOUSE_C_ENABLE_LCD
#define HOUSE_C_ENABLE_LCD 1
#endif
#ifndef HOUSE_C_ENABLE_LEDS
#define HOUSE_C_ENABLE_LEDS 1
#endif
#ifndef HOUSE_C_ENABLE_FAN
#define HOUSE_C_ENABLE_FAN 1
#endif
#ifndef HOUSE_C_ENABLE_BUZZER
#define HOUSE_C_ENABLE_BUZZER 0
#endif

#if HOUSE_C_ENABLE_LCD
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#endif

// KS0085 reference wiring. Match these settings to the assembled house.
constexpr uint8_t FAN_IN_A_PIN = 7;
constexpr uint8_t FAN_IN_B_PIN = 6;
constexpr uint8_t YELLOW_LED_PIN = 5;
constexpr uint8_t WHITE_LED_PIN = 13;
constexpr uint8_t BUZZER_PIN = 3;
constexpr uint32_t TELEMETRY_INTERVAL_MS = 5000;

enum class Led : uint8_t { Off, Solid, SlowBlink, FastBlink };
enum class Command : uint8_t {
  Invalid, SetVehiclePresent, SetCharging, SetScenario, Start, Pause, Resume, Stop, Reset
};
enum class Param : uint8_t { None, False, True, V2h, H2v, Automatic };

struct StatusView {
  PGM_P status;
  PGM_P title;
  Led white;
  Led yellow;
};

struct Snapshot {
  SimulationState state;
  bool departureStoppedRun;
  bool hasCommand;
  Reason commandReason;
};

struct DecimalWh {
  unsigned long whole;
  unsigned long fraction;
};

EnergySimulation simulation(HOUSE_C_ENABLE_FAN);
bool hasCommand = false;
Reason commandReason = Reason::None;

#if HOUSE_C_ENABLE_BUZZER
Phase lastOutputPhase = Phase::Initializing;
bool lastOutputPresence = false;
#endif

#if HOUSE_C_ENABLE_LCD
constexpr uint8_t LCD_COLUMNS = 16;
constexpr uint8_t LCD_PRIMARY_ADDRESS = 0x27;
constexpr uint8_t LCD_ALTERNATE_ADDRESS = 0x3F;
LiquidCrystal_I2C primaryLcd(LCD_PRIMARY_ADDRESS, LCD_COLUMNS, 2);
LiquidCrystal_I2C alternateLcd(LCD_ALTERNATE_ADDRESS, LCD_COLUMNS, 2);
LiquidCrystal_I2C *lcd = nullptr;
char lcdRows[2][LCD_COLUMNS + 1] = {};
PGM_P lastLcdTitle = nullptr;
uint8_t lastLcdSoc = 255;
uint8_t lastLcdWatts = 0;
#endif

char commandLine[128];
size_t commandLength = 0;
bool discardCommand = false;

constexpr uint8_t SNAPSHOT_QUEUE_SIZE = 4;
Snapshot snapshotQueue[SNAPSHOT_QUEUE_SIZE];
uint8_t snapshotHead = 0;
uint8_t snapshotCount = 0;
uint32_t lastSnapshotMs = 0;
char telemetryLine[600];
size_t telemetryLength = 0;
size_t telemetryOffset = 0;

StatusView viewFor(Phase phase) {
  switch (phase) {
    case Phase::Initializing:
      return {PSTR("initializing"), PSTR("SYSTEM STARTING"), Led::SlowBlink, Led::Off};
    case Phase::Ready:
      return {PSTR("ready"), PSTR("SYSTEM READY"), Led::Solid, Led::Off};
    case Phase::WaitingForVehicle:
      return {PSTR("waiting_for_vehicle"), PSTR("WAITING FOR EV"), Led::SlowBlink, Led::Off};
    case Phase::VehicleDetected:
      return {PSTR("vehicle_detected"), PSTR("EV DETECTED"), Led::Off, Led::Solid};
    case Phase::VehicleDeparted:
      return {PSTR("vehicle_departed"), PSTR("EV DEPARTED"), Led::Solid, Led::Off};
    case Phase::V2hActive:
      return {PSTR("v2h_active"), PSTR("EV > HOME"), Led::Solid, Led::SlowBlink};
    case Phase::H2vActive:
      return {PSTR("h2v_active"), PSTR("HOME > EV"), Led::Solid, Led::SlowBlink};
    case Phase::AutoIdle:
      return {PSTR("auto_idle"), PSTR("AUTO IDLE"), Led::Solid, Led::Off};
    case Phase::Paused:
      return {PSTR("paused"), PSTR("TRANSFER PAUSED"), Led::SlowBlink, Led::Solid};
    case Phase::V2hCompleted:
      return {PSTR("completed"), PSTR("RESERVE REACHED"), Led::Solid, Led::Solid};
    case Phase::H2vCompleted:
      return {PSTR("completed"), PSTR("CHARGE COMPLETE"), Led::Solid, Led::Solid};
    case Phase::Stopped:
      return {PSTR("stopped"), PSTR("TRANSFER STOPPED"), Led::Solid, Led::Off};
    case Phase::Blocked:
      return {PSTR("blocked"), PSTR("TRANSFER BLOCKED"), Led::Off, Led::FastBlink};
    case Phase::Error:
      return {PSTR("error"), PSTR("SYSTEM ERROR"), Led::FastBlink, Led::FastBlink};
  }
  return {PSTR("error"), PSTR("SYSTEM ERROR"), Led::FastBlink, Led::FastBlink};
}

PGM_P scenarioName(Scenario scenario) {
  switch (scenario) {
    case Scenario::V2h: return PSTR("v2h");
    case Scenario::H2v: return PSTR("h2v");
    case Scenario::Automatic: return PSTR("auto");
    default: return PSTR("unset");
  }
}

PGM_P reasonName(Reason reason) {
  switch (reason) {
    case Reason::SetupRequired: return PSTR("setup_required");
    case Reason::InvalidState: return PSTR("invalid_state");
    case Reason::ScenarioConflict: return PSTR("scenario_conflict");
    case Reason::NotParked: return PSTR("not_parked");
    case Reason::VehicleDeparted: return PSTR("vehicle_departed");
    case Reason::ReserveReached: return PSTR("reserve_reached");
    case Reason::TargetReached: return PSTR("target_reached");
    case Reason::AutoChargeTarget: return PSTR("auto_charge_target");
    case Reason::AutoDischargeLimit: return PSTR("auto_discharge_limit");
    case Reason::NoDemand: return PSTR("no_demand");
    case Reason::AutoIdle: return PSTR("auto_idle");
    case Reason::InvalidCommand: return PSTR("invalid_command");
    case Reason::InvalidParams: return PSTR("invalid_params");
    case Reason::ModelError: return PSTR("model_error");
    default: return PSTR("none");
  }
}

PGM_P simulationStatus(const Snapshot &snapshot) {
  if (!snapshot.state.initialized) return PSTR("uninitialized");
  switch (snapshot.state.phase) {
    case Phase::WaitingForVehicle:
    case Phase::H2vActive:
    case Phase::V2hActive:
    case Phase::AutoIdle: return PSTR("running");
    case Phase::Paused: return PSTR("paused");
    case Phase::V2hCompleted:
    case Phase::H2vCompleted: return PSTR("completed");
    case Phase::Stopped: return PSTR("stopped");
    case Phase::VehicleDeparted: return snapshot.departureStoppedRun ? PSTR("stopped") : PSTR("ready");
    case Phase::Blocked: return PSTR("blocked");
    case Phase::Error: return PSTR("error");
    default: return PSTR("ready");
  }
}

#if HOUSE_C_ENABLE_LCD
bool i2cPresent(uint8_t address) {
  Wire.beginTransmission(address);
  return Wire.endTransmission() == 0;
}

void writeDisplayRow(uint8_t row, const char *text) {
  char padded[LCD_COLUMNS + 1];
  memset(padded, ' ', LCD_COLUMNS);
  memcpy(padded, text, strnlen(text, LCD_COLUMNS));
  padded[LCD_COLUMNS] = '\0';
  if (strcmp(padded, lcdRows[row]) == 0) return;

  lcd->setCursor(0, row);
  lcd->print(padded);
  memcpy(lcdRows[row], padded, sizeof(padded));
}

void renderDisplay(PGM_P title, const SimulationState &state, Power power) {
  if (!lcd) return;
  const uint8_t soc = state.initialized ? state.stored / UNITS_PER_SOC_PERCENT : 255;
  const uint8_t watts = power.charge + power.discharge > 0 ? power.charge + power.discharge : power.demand;
  if (title == lastLcdTitle && soc == lastLcdSoc && watts == lastLcdWatts) return;

  char row[LCD_COLUMNS + 1];
  strncpy_P(row, title, LCD_COLUMNS);
  row[LCD_COLUMNS] = '\0';
  writeDisplayRow(0, row);

  if (state.initialized) {
    PGM_P const detail = power.charge > 0 ? PSTR("SOC %u%% %uW IN") :
                         power.discharge > 0 ? PSTR("SOC %u%% %uW OUT") : PSTR("SOC %u%% FAN %uW");
    snprintf_P(row, sizeof(row), detail, unsigned(soc), unsigned(watts));
  } else if (power.demand > 0) {
    snprintf_P(row, sizeof(row), PSTR("FAN ON %uW SIM"), unsigned(power.demand));
  } else {
    strcpy_P(row, PSTR("EV INPUT MANUAL"));
  }
  writeDisplayRow(1, row);

  lastLcdTitle = title;
  lastLcdSoc = soc;
  lastLcdWatts = watts;
}
#endif

bool ledIsOn(Led pattern, unsigned long elapsedMs) {
  switch (pattern) {
    case Led::Solid: return true;
    case Led::SlowBlink: return elapsedMs % 1000 < 500;
    case Led::FastBlink: return elapsedMs % 400 < 200;
    case Led::Off: return false;
  }
  return false;
}

void setupOutputs() {
#if HOUSE_C_ENABLE_FAN
  digitalWrite(FAN_IN_A_PIN, LOW);
  digitalWrite(FAN_IN_B_PIN, LOW);
  pinMode(FAN_IN_A_PIN, OUTPUT);
  pinMode(FAN_IN_B_PIN, OUTPUT);
#endif
#if HOUSE_C_ENABLE_LEDS
  pinMode(WHITE_LED_PIN, OUTPUT);
  pinMode(YELLOW_LED_PIN, OUTPUT);
  digitalWrite(WHITE_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, LOW);
#endif
#if HOUSE_C_ENABLE_BUZZER
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
#endif
#if HOUSE_C_ENABLE_LCD
  Wire.begin();
  Wire.setWireTimeout(25000, true);
  if (i2cPresent(LCD_PRIMARY_ADDRESS)) lcd = &primaryLcd;
  else if (i2cPresent(LCD_ALTERNATE_ADDRESS)) lcd = &alternateLcd;
  if (lcd) {
    lcd->init();
    lcd->backlight();
  }
#endif
}

void updateOutputs(uint32_t now) {
  const SimulationState &state = simulation.state();
  const StatusView view = viewFor(state.phase);
  const Power power = state.power(HOUSE_C_ENABLE_FAN);
  if (HOUSE_C_ENABLE_FAN) {
    // The L9110 runs in one direction. Both inputs low stop the fan.
    digitalWrite(FAN_IN_A_PIN, power.demand > 0 ? HIGH : LOW);
  }
  if (HOUSE_C_ENABLE_LEDS) {
    const uint32_t elapsedMs = simulation.phaseAge(now);
    digitalWrite(WHITE_LED_PIN, ledIsOn(view.white, elapsedMs) ? HIGH : LOW);
    digitalWrite(YELLOW_LED_PIN, ledIsOn(view.yellow, elapsedMs) ? HIGH : LOW);
  }
#if HOUSE_C_ENABLE_LCD
  renderDisplay(view.title, state, power);
#endif
#if HOUSE_C_ENABLE_BUZZER
  if (state.phase != lastOutputPhase &&
      (state.phase == Phase::V2hCompleted || state.phase == Phase::H2vCompleted)) {
    tone(BUZZER_PIN, 1800, 160);
  } else if (state.phase != lastOutputPhase && state.phase == Phase::Error) {
    tone(BUZZER_PIN, 500, 220);
  } else if (state.vehiclePresent != lastOutputPresence) {
    if (state.vehiclePresent) tone(BUZZER_PIN, 1400, 100);
    else noTone(BUZZER_PIN);
  }
  lastOutputPhase = state.phase;
  lastOutputPresence = state.vehiclePresent;
#endif
}

void queueSnapshot(uint32_t now) {
  const Snapshot snapshot{simulation.state(), simulation.departureStoppedRun(), hasCommand, commandReason};
  // Preserve earlier events and the latest state if commands outpace the serial link.
  if (snapshotCount == SNAPSHOT_QUEUE_SIZE) {
    const uint8_t last = (snapshotHead + snapshotCount - 1) % SNAPSHOT_QUEUE_SIZE;
    snapshotQueue[last] = snapshot;
  } else {
    const uint8_t tail = (snapshotHead + snapshotCount) % SNAPSHOT_QUEUE_SIZE;
    snapshotQueue[tail] = snapshot;
    ++snapshotCount;
  }
  lastSnapshotMs = now;
}

DecimalWh decimalWh(uint64_t units) {
  const uint64_t unitsPerMilliWh = ENERGY_UNITS_PER_WH / 1000;
  const uint64_t scaled = (units + unitsPerMilliWh / 2) / unitsPerMilliWh;
  return {static_cast<unsigned long>(scaled / 1000), static_cast<unsigned long>(scaled % 1000)};
}

void writeTelemetry() {
  const int writable = Serial.availableForWrite();
  if (writable <= 0) return;

  if (telemetryOffset == telemetryLength) {
    if (snapshotCount == 0) return;
    const Snapshot snapshot = snapshotQueue[snapshotHead];
    snapshotHead = (snapshotHead + 1) % SNAPSHOT_QUEUE_SIZE;
    --snapshotCount;

    const SimulationState &state = snapshot.state;
    const StatusView view = viewFor(state.phase);
    const Power power = state.power(HOUSE_C_ENABLE_FAN);
    const DecimalWh h2v = decimalWh(state.h2v);
    const DecimalWh v2h = decimalWh(state.v2h);
    const DecimalWh transferred = decimalWh(state.h2v + state.v2h);
    const DecimalWh consumed = decimalWh(state.consumed);
    char socField[24] = "";
    if (state.initialized) {
      constexpr uint32_t unitsPerHundredth = UNITS_PER_SOC_PERCENT / 100;
      const unsigned long soc = (state.stored + unitsPerHundredth / 2) / unitsPerHundredth;
      snprintf_P(socField, sizeof(socField), PSTR(",\"ev_soc\":%lu.%02lu"), soc / 100, soc % 100);
    }
#if HOUSE_C_ENABLE_LCD
    PGM_P const displayStatus = lcd ? PSTR("detected") : PSTR("not_detected");
#else
    PGM_P const displayStatus = PSTR("disabled");
#endif
    const int length = snprintf_P(telemetryLine, sizeof(telemetryLine), PSTR(
        "{\"consumption_w\":%u,\"car_present\":%S,\"charging\":%S,"
        "\"vehicle_presence_source\":\"manual\",\"fan_on\":%S,"
        "\"simulation_status\":\"%S\",\"system_status\":\"%S\",\"display_status\":\"%S\","
        "\"blocked_reason\":\"%S\",\"scenario\":\"%S\",\"energy_mode\":\"%S\"%s,"
        "\"ev_capacity_wh\":%u,\"charge_w\":%u,\"discharge_w\":%u,\"net_consumption_w\":%d,"
        "\"h2v_wh\":%lu.%03lu,\"v2h_wh\":%lu.%03lu,\"transferred_wh\":%lu.%03lu,"
        "\"consumption_wh\":%lu.%03lu,\"command_status\":\"%S\",\"command_reason\":\"%S\"}\n"),
        unsigned(power.demand), state.vehiclePresent ? PSTR("true") : PSTR("false"),
        power.charge > 0 ? PSTR("true") : PSTR("false"), power.demand > 0 ? PSTR("true") : PSTR("false"),
        simulationStatus(snapshot), view.status, displayStatus, reasonName(state.reason),
        scenarioName(state.scenario), power.charge > 0 ? PSTR("h2v") : power.discharge > 0 ? PSTR("v2h") : PSTR("idle"),
        socField, unsigned(CAPACITY_WH), unsigned(power.charge), unsigned(power.discharge),
        int(power.demand) + power.charge - power.discharge, h2v.whole, h2v.fraction, v2h.whole, v2h.fraction,
        transferred.whole, transferred.fraction, consumed.whole, consumed.fraction,
        !snapshot.hasCommand ? PSTR("none") : snapshot.commandReason == Reason::None ? PSTR("applied") : PSTR("rejected"),
        reasonName(snapshot.commandReason));
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(telemetryLine)) return;
    telemetryLength = static_cast<size_t>(length);
    telemetryOffset = 0;
  }

  const size_t count = min(telemetryLength - telemetryOffset, static_cast<size_t>(writable));
  telemetryOffset += Serial.write(reinterpret_cast<const uint8_t *>(telemetryLine + telemetryOffset), count);
}

void skipWhitespace(const char *&cursor) {
  while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r') ++cursor;
}

bool consumeToken(const char *&cursor, PGM_P token) {
  skipWhitespace(cursor);
  const size_t length = strlen_P(token);
  if (strncmp_P(cursor, token, length) != 0) return false;
  cursor += length;
  return true;
}

Command parseMethod(const char *&cursor) {
  if (consumeToken(cursor, PSTR("\"setVehiclePresent\""))) return Command::SetVehiclePresent;
  if (consumeToken(cursor, PSTR("\"setCharging\""))) return Command::SetCharging;
  if (consumeToken(cursor, PSTR("\"setScenario\""))) return Command::SetScenario;
  if (consumeToken(cursor, PSTR("\"startSimulation\""))) return Command::Start;
  if (consumeToken(cursor, PSTR("\"pauseSimulation\""))) return Command::Pause;
  if (consumeToken(cursor, PSTR("\"resumeSimulation\""))) return Command::Resume;
  if (consumeToken(cursor, PSTR("\"stopSimulation\""))) return Command::Stop;
  if (consumeToken(cursor, PSTR("\"resetSimulation\""))) return Command::Reset;
  return Command::Invalid;
}

Param parseParam(const char *&cursor) {
  if (consumeToken(cursor, PSTR("true"))) return Param::True;
  if (consumeToken(cursor, PSTR("false"))) return Param::False;
  if (consumeToken(cursor, PSTR("\"v2h\""))) return Param::V2h;
  if (consumeToken(cursor, PSTR("\"h2v\""))) return Param::H2v;
  if (consumeToken(cursor, PSTR("\"auto\""))) return Param::Automatic;
  return Param::None;
}

Command parseCommand(const char *cursor, Param &param) {
  // The gateway supplies a literal method and a boolean or scenario string.
  if (!consumeToken(cursor, PSTR("{"))) return Command::Invalid;
  Command method = Command::Invalid;
  for (uint8_t member = 0; member < 2; ++member) {
    if (member && !consumeToken(cursor, PSTR(","))) return Command::Invalid;
    if (consumeToken(cursor, PSTR("\"method\""))) {
      if (method != Command::Invalid || !consumeToken(cursor, PSTR(":"))) return Command::Invalid;
      method = parseMethod(cursor);
      if (method == Command::Invalid) return Command::Invalid;
    } else if (consumeToken(cursor, PSTR("\"params\""))) {
      if (param != Param::None || !consumeToken(cursor, PSTR(":"))) return Command::Invalid;
      param = parseParam(cursor);
      if (param == Param::None) return Command::Invalid;
    } else {
      return Command::Invalid;
    }
  }

  if (!consumeToken(cursor, PSTR("}"))) return Command::Invalid;
  skipWhitespace(cursor);
  return param != Param::None && *cursor == '\0' ? method : Command::Invalid;
}

Reason applyCommand(Command command, Param param, uint32_t now) {
  if (command == Command::Invalid) return Reason::InvalidCommand;
  if (command == Command::SetScenario) {
    if (param == Param::V2h) return simulation.selectScenario(Scenario::V2h, now);
    if (param == Param::H2v) return simulation.selectScenario(Scenario::H2v, now);
    if (param == Param::Automatic) return simulation.selectScenario(Scenario::Automatic, now);
    return Reason::InvalidParams;
  }
  if (command == Command::SetVehiclePresent || command == Command::SetCharging) {
    if (param != Param::True && param != Param::False) return Reason::InvalidParams;
    if (command == Command::SetCharging) return simulation.setCharging(param == Param::True, now);
    simulation.setPresence(param == Param::True, now);
    return Reason::None;
  }
  // Momentary controls require an explicit true, including Reset.
  if (param != Param::True) return Reason::InvalidParams;
  switch (command) {
    case Command::Start: return simulation.start(now);
    case Command::Pause: return simulation.pause(now);
    case Command::Resume: return simulation.resume(now);
    case Command::Stop: return simulation.stop(now);
    case Command::Reset: return simulation.reset(now);
    default: return Reason::InvalidCommand;
  }
}

void readCommand(uint32_t now) {
  while (Serial.available() > 0) {
    const char byte = static_cast<char>(Serial.read());
    if (byte == '\n') {
      if (discardCommand || commandLength > 0) {
        Param param = Param::None;
        Command command = Command::Invalid;
        if (!discardCommand) {
          commandLine[commandLength] = '\0';
          command = parseCommand(commandLine, param);
        }
        hasCommand = true;
        commandReason = applyCommand(command, param, now);
        queueSnapshot(now);
      }
      commandLength = 0;
      discardCommand = false;
      return;
    }

    if (byte == '\0' || commandLength >= sizeof(commandLine) - 1) discardCommand = true;
    if (!discardCommand) commandLine[commandLength++] = byte;
  }
}

void setup() {
  setupOutputs();
  Serial.begin(9600);
  const uint32_t now = millis();
  simulation.begin(now);
  updateOutputs(now);
  queueSnapshot(now);
}

void loop() {
  const uint32_t now = millis();
  // Account for the previous power and state before processing any command edge.
  if (simulation.advance(now)) queueSnapshot(now);
  readCommand(now);
  if (now - lastSnapshotMs >= TELEMETRY_INTERVAL_MS) queueSnapshot(now);

  updateOutputs(now);
  writeTelemetry();
}
