#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "navigation.h"

#ifndef EV_BENCH_TEST
#define EV_BENCH_TEST 0
#endif

#ifndef EV_DIAGNOSTIC
#define EV_DIAGNOSTIC 0
#endif
#ifndef EV_BATTERY_DIAGNOSTIC
#define EV_BATTERY_DIAGNOSTIC 0
#endif

#if EV_BENCH_TEST != 0 && EV_BENCH_TEST != 1
#error EV_BENCH_TEST must be 0 or 1
#endif
#if EV_DIAGNOSTIC != 0 && EV_DIAGNOSTIC != 1
#error EV_DIAGNOSTIC must be 0 or 1
#endif
#if EV_BATTERY_DIAGNOSTIC != 0 && EV_BATTERY_DIAGNOSTIC != 1
#error EV_BATTERY_DIAGNOSTIC must be 0 or 1
#endif
#if EV_DIAGNOSTIC + EV_BATTERY_DIAGNOSTIC + EV_BENCH_TEST > 1
#error Select at most one EV diagnostic or bench mode
#endif
#if EV_BATTERY_DIAGNOSTIC
#include "battery_diagnostic_led.h"
#endif
#define EV_REMOTE_CONTROL (!EV_BENCH_TEST && !EV_DIAGNOSTIC && !EV_BATTERY_DIAGNOSTIC)
#if EV_REMOTE_CONTROL
#include "remote_control.h"
#endif

namespace {

constexpr uint8_t LEFT_SENSOR = 11;
constexpr uint8_t MIDDLE_SENSOR = 7;
constexpr uint8_t RIGHT_SENSOR = 8;
// In L/M/R order, a mask bit of 1 means a HIGH reading detects dark.
constexpr uint8_t DARK_HIGH_MASK = 0b111;

#if !EV_BATTERY_DIAGNOSTIC
constexpr uint8_t pwmForEffort(int16_t effort) {
  return static_cast<uint8_t>(effort > 0 ? 255 - effort : -effort);
}
#endif

class MotorChannel {
 public:
  MotorChannel(uint8_t directionPin, uint8_t pwmPin) : direction_(directionPin), pwm_(pwmPin) {}

  void begin() {
    digitalWrite(direction_, LOW);
    digitalWrite(pwm_, LOW);
    pinMode(direction_, OUTPUT);
    pinMode(pwm_, OUTPUT);
  }

#if !EV_DIAGNOSTIC && !EV_BATTERY_DIAGNOSTIC
  void setEffort(int16_t effort) {
    if (effort == effort_) return;
    effort_ = effort;
    if (effort == 0) {
      digitalWrite(pwm_, LOW);
      digitalWrite(direction_, LOW);
      return;
    }

    // KS0559 Project 8: forward uses HIGH with inverted PWM; reverse uses LOW with direct PWM.
    digitalWrite(direction_, effort > 0 ? HIGH : LOW);
    analogWrite(pwm_, pwmForEffort(effort));
  }
#endif

 private:
  uint8_t direction_;
  uint8_t pwm_;
#if !EV_DIAGNOSTIC && !EV_BATTERY_DIAGNOSTIC
  int16_t effort_ = 0;
#endif
};

MotorChannel leftMotor(2, 5);
MotorChannel rightMotor(4, 6);

#if !EV_DIAGNOSTIC && !EV_BATTERY_DIAGNOSTIC
void drive(EvCar::Drive command) {
  leftMotor.setEffort(command.left);
  rightMotor.setEffort(command.right);
}
#endif

uint8_t readSensors() {
  return static_cast<uint8_t>((digitalRead(LEFT_SENSOR) == HIGH ? 0b100 : 0) |
                              (digitalRead(MIDDLE_SENSOR) == HIGH ? 0b010 : 0) |
                              (digitalRead(RIGHT_SENSOR) == HIGH ? 0b001 : 0));
}

#if EV_BENCH_TEST
constexpr uint16_t ARM_WINDOW_MS = 3000;
constexpr uint16_t PULSE_MS = 250;
constexpr uint16_t REPORT_INTERVAL_MS = 200;
constexpr uint8_t MAX_BENCH_EFFORT = 100;
uint8_t benchEffort = 70;
bool benchArmed = false;
bool benchDriving = false;
uint32_t armedAt = 0;
uint32_t pulseAt = 0;
uint32_t lastReportAt = 0;
char commandLine[20];
uint8_t commandLength = 0;
bool discardLine = false;

void reply(const __FlashStringHelper *message) {
  // Avoid waiting for USB serial space, including during a motor pulse.
  if (Serial.availableForWrite() >= 48) Serial.println(message);
}

void stopBench() {
  drive({0, 0});
  digitalWrite(LED_BUILTIN, LOW);
  benchArmed = false;
  benchDriving = false;
}

void expireBenchTimers(uint32_t now) {
  if (benchDriving && now - pulseAt >= PULSE_MS) {
    stopBench();
    reply(F("STOPPED: pulse complete"));
  }
  if (benchArmed && now - armedAt >= ARM_WINDOW_MS) {
    benchArmed = false;
    reply(F("ARM expired"));
  }
}

bool setBenchEffort(const char *digits) {
  if (*digits == '\0') return false;
  uint16_t value = 0;
  for (; *digits != '\0'; ++digits) {
    if (*digits < '0' || *digits > '9') return false;
    value = value * 10 + (*digits - '0');
    if (value > MAX_BENCH_EFFORT) return false;
  }
  if (value == 0) return false;
  benchEffort = static_cast<uint8_t>(value);
  return true;
}

void handleBenchCommand(const char *command, uint32_t now) {
  expireBenchTimers(now);
  if (strcmp(command, "STOP") == 0) {
    stopBench();
    reply(F("STOPPED"));
    return;
  }
  if (benchDriving) {
    reply(F("Pulse active; STOP to cancel"));
    return;
  }
  if (strcmp(command, "ARM") == 0) {
    benchArmed = true;
    armedAt = now;
    reply(F("ARMED: LEFT or RIGHT within 3 s"));
    return;
  }
  const bool left = strcmp(command, "LEFT") == 0;
  if (left || strcmp(command, "RIGHT") == 0) {
    if (!benchArmed) {
      reply(F("Send ARM before testing a motor"));
      return;
    }
    benchArmed = false;
    pulseAt = now;
    benchDriving = true;
    drive(left ? EvCar::Drive{benchEffort, 0} : EvCar::Drive{0, benchEffort});
    digitalWrite(LED_BUILTIN, HIGH);
    reply(F("Pulse started"));
    return;
  }
  // Changes and invalid commands disarm an idle motor test.
  benchArmed = false;
  if (strncmp(command, "SPEED ", 6) == 0 && setBenchEffort(command + 6)) {
    reply(F("SPEED set; ARM to test"));
  } else {
    reply(F("Use ARM, LEFT, RIGHT, STOP or SPEED 1..100"));
  }
}

void readBenchCommands() {
  // Bound serial work so incoming data cannot hold off a pulse timeout.
  for (uint8_t remaining = 16; remaining != 0 && Serial.available() > 0; --remaining) {
    const char byte = static_cast<char>(Serial.read());
    if (byte == '\n') {
      if (discardLine) {
        benchArmed = false;
      } else {
        if (commandLength != 0 && commandLine[commandLength - 1] == '\r') --commandLength;
        if (commandLength != 0) {
          commandLine[commandLength] = '\0';
          handleBenchCommand(commandLine, millis());
        }
      }
      commandLength = 0;
      discardLine = false;
    } else if (byte == '\0' || commandLength >= sizeof(commandLine) - 1) {
      discardLine = true;
    } else if (!discardLine) {
      commandLine[commandLength++] = byte;
    }
  }
}

void reportSensors(uint32_t now) {
  if (now - lastReportAt < REPORT_INTERVAL_MS || Serial.availableForWrite() < 32) return;
  lastReportAt = now;
  const uint8_t raw = readSensors();
  const uint8_t pattern = EvCar::normalizeSensors(raw, DARK_HIGH_MASK);
  Serial.print(F("L="));
  Serial.write(raw & 4 ? '1' : '0');
  Serial.print(F(" M="));
  Serial.write(raw & 2 ? '1' : '0');
  Serial.print(F(" R="));
  Serial.write(raw & 1 ? '1' : '0');
  Serial.print(F(" pattern="));
  Serial.write(pattern & 4 ? '1' : '0');
  Serial.write(pattern & 2 ? '1' : '0');
  Serial.write(pattern & 1 ? '1' : '0');
  Serial.println();
}
#else
constexpr EvCar::Config DRIVE_CONFIG{};
static_assert(EvCar::validConfig(DRIVE_CONFIG), "Check the EV sampling, parking, and effort settings");
EvCar::Navigator navigator(DRIVE_CONFIG);
uint32_t lastSampleAt = 0;
#if EV_BATTERY_DIAGNOSTIC
static_assert(LED_BUILTIN == 13, "The KS0559 V4.0 controller uses its onboard D13 LED");
EvCar::BatteryDiagnosticLed batteryLed;
#else
void showState(EvCar::State state, uint32_t now) {
  switch (state) {
    case EvCar::State::Ready: digitalWrite(LED_BUILTIN, now % 1000 < 500 ? HIGH : LOW); break;
    case EvCar::State::Driving: digitalWrite(LED_BUILTIN, LOW); break;
    case EvCar::State::Recovering:
      digitalWrite(LED_BUILTIN, now % 250 < 125 ? HIGH : LOW); break;
    case EvCar::State::Turning:
      digitalWrite(LED_BUILTIN, now % 500 < 250 ? HIGH : LOW); break;
    case EvCar::State::Parked: digitalWrite(LED_BUILTIN, HIGH); break;
    case EvCar::State::Error: digitalWrite(LED_BUILTIN, now % 250 < 125 ? HIGH : LOW); break;
  }
}
#endif

#if EV_DIAGNOSTIC || EV_REMOTE_CONTROL
uint8_t lastPattern = 0;
EvCar::Drive requested{0, 0};

const char *stateName(EvCar::State state) {
  switch (state) {
    case EvCar::State::Ready: return "READY";
    case EvCar::State::Driving: return "DRIVING";
    case EvCar::State::Recovering: return "RECOVERING";
    case EvCar::State::Turning: return "TURNING";
    case EvCar::State::Parked: return "PARKED";
    case EvCar::State::Error: return "ERROR";
  }
  return "unknown";
}

const char *reasonName(EvCar::BlockReason reason) {
  using EvCar::BlockReason;
  switch (reason) {
    case BlockReason::None: return EV_DIAGNOSTIC ? "diagnostic_outputs_off" : "none";
    case BlockReason::SensorStabilizing: return "sensor_stabilizing";
    case BlockReason::AwaitTrackingPattern: return "await_tracking_pattern";
    case BlockReason::TrackingDwell: return "tracking_dwell";
    case BlockReason::ReacquiringLine: return "reacquiring_line";
    case BlockReason::TurnSettling: return "turn_settling";
    case BlockReason::Parked: return "parked";
    case BlockReason::LineLost: return "line_lost";
    case BlockReason::AmbiguousLine: return "ambiguous_line";
    case BlockReason::UnqualifiedMarker: return "unqualified_marker";
    case BlockReason::SampleGap: return "sample_gap";
    case BlockReason::InvalidPattern: return "invalid_pattern";
    case BlockReason::InvalidConfig: return "invalid_config";
  }
  return "unknown";
}
#endif

#if EV_DIAGNOSTIC
constexpr uint16_t DIAGNOSTIC_INTERVAL_MS = 200;
char diagnosticLine[144];
size_t diagnosticLength = 0;
size_t diagnosticSent = 0;
uint32_t lastDiagnosticAt = 0;
uint8_t lastRaw = 0;

const char *phaseName(EvCar::StartupPhase phase) {
  switch (phase) {
    case EvCar::StartupPhase::Stabilizing: return "Stabilizing";
    case EvCar::StartupPhase::TrackingDwell: return "TrackingDwell";
    case EvCar::StartupPhase::Complete: return "Complete";
  }
  return "unknown";
}

void patternText(uint8_t pattern, char (&text)[4]) {
  text[0] = pattern & 4 ? '1' : '0';
  text[1] = pattern & 2 ? '1' : '0';
  text[2] = pattern & 1 ? '1' : '0';
  text[3] = '\0';
}

void reportDiagnostics(uint32_t now) {
  if (now - lastDiagnosticAt >= DIAGNOSTIC_INTERVAL_MS) {
    lastDiagnosticAt = now;
    // Drop a report if the previous line is still pending. Never delay navigation to log.
    if (diagnosticSent == diagnosticLength) {
      const auto status = navigator.diagnostics();
      char raw[4];
      char normalized[4];
      patternText(lastRaw, raw);
      patternText(lastPattern, normalized);
      const int length = snprintf(diagnosticLine, sizeof(diagnosticLine),
          "raw=%s norm=%s state=%s phase=%s dwell_ms=%u effort=%d,%d pwm=%u,%u reason=%s outputs=off\r\n",
          raw, normalized, stateName(status.state), phaseName(status.phase), unsigned(status.dwellRemainingMs),
          int(requested.left), int(requested.right),
          unsigned(pwmForEffort(requested.left)), unsigned(pwmForEffort(requested.right)),
          reasonName(status.reason));
      diagnosticSent = 0;
      diagnosticLength = length > 0 && static_cast<size_t>(length) < sizeof(diagnosticLine) ? length : 0;
    }
  }
  const int freeSpace = Serial.availableForWrite();
  if (freeSpace <= 0 || diagnosticSent == diagnosticLength) return;
  const size_t remaining = diagnosticLength - diagnosticSent;
  const size_t count = remaining < static_cast<size_t>(freeSpace) ? remaining : static_cast<size_t>(freeSpace);
  diagnosticSent += Serial.write(reinterpret_cast<const uint8_t *>(diagnosticLine + diagnosticSent), count);
}
#endif

#if EV_REMOTE_CONTROL
using EvCar::Command;
using EvCar::ControlMode;
using EvCar::Reply;
EvCar::RemoteControl remote(navigator, DRIVE_CONFIG);
EvCar::CommandLine remoteLine;
struct Acknowledgement { Command command; Reply reply; };
constexpr uint8_t ACK_CAPACITY = 4;
Acknowledgement ackQueue[ACK_CAPACITY];
uint8_t ackHead = 0;
uint8_t ackCount = 0;
ControlMode lastMode = ControlMode::Idle;
EvCar::State lastNavState = EvCar::State::Ready;
bool telemetryPending = true;
bool lastFrameWasAck = false;
uint32_t lastTelemetryAt = 0;
char remoteFrame[128];
size_t remoteLength = 0;
size_t remoteSent = 0;

const char *commandName(Command command) {
  switch (command) {
    case Command::Start: return "START";
    case Command::Stop: return "STOP";
    case Command::Reset: return "RESET";
    case Command::Status: return "STATUS";
    case Command::Heartbeat: return "HEARTBEAT";
    default: return "INVALID";
  }
}

const char *replyCode(Reply reply) {
  switch (reply) {
    case Reply::Accepted: return "accepted";
    case Reply::InvalidCommand: return "invalid_command";
    case Reply::AlreadyStarted: return "already_started";
    case Reply::ResetRequired: return "reset_required";
  }
  return "invalid_command";
}

void stopRemoteMotors() {
  drive({0, 0});
  requested = {0, 0};
}

void receiveRemote(uint32_t now) {
  if (remote.expire(now)) stopRemoteMotors();
  for (uint8_t remaining = 16; remaining && Serial.available() > 0; --remaining) {
    const char byte = static_cast<char>(Serial.read());
    const uint32_t receivedAt = millis();
    const Command command = remoteLine.receive(byte, receivedAt);
    if (command == Command::None) continue;

    // Buffered input cannot resurrect a lease that has already expired.
    if (remote.expire(receivedAt)) stopRemoteMotors();
    const Reply reply = remote.run(command, receivedAt);
    if (command == Command::Stop || command == Command::Reset) stopRemoteMotors();
    if (command == Command::Status) telemetryPending = true;
    if (ackCount < ACK_CAPACITY) {
      ackQueue[(ackHead + ackCount) % ACK_CAPACITY] = {command, reply};
      ++ackCount;
    }
  }
}

int formatTelemetry() {
  const auto status = navigator.diagnostics();
  const char *state = stateName(status.state);
  const char *reason = reasonName(status.reason);
  switch (remote.mode()) {
    case ControlMode::Idle: state = "IDLE"; reason = "none"; break;
    case ControlMode::Stopped: state = "STOPPED"; reason = "operator_stop"; break;
    case ControlMode::LinkLost: state = "LINK_LOST"; reason = "heartbeat_timeout"; break;
    case ControlMode::Active: break;
  }
  return snprintf(remoteFrame, sizeof(remoteFrame),
                  "{\"type\":\"telemetry\",\"state\":\"%s\",\"line\":%u,\"left\":%d,\"right\":%d,\"reason\":\"%s\"}\n",
                  state, unsigned(lastPattern), int(requested.left), int(requested.right), reason);
}

void sendRemote(uint32_t now) {
  if (lastMode != remote.mode() || lastNavState != navigator.state() || now - lastTelemetryAt >= 5000) {
    lastMode = remote.mode();
    lastNavState = navigator.state();
    telemetryPending = true;
  }
  const int freeSpace = Serial.availableForWrite();
  if (freeSpace <= 0) return;
  if (remoteSent == remoteLength) {
    int length = 0;
    if (ackCount && (!telemetryPending || !lastFrameWasAck)) {
      const auto ack = ackQueue[ackHead];
      ackHead = (ackHead + 1) % ACK_CAPACITY;
      --ackCount;
      length = snprintf(remoteFrame, sizeof(remoteFrame),
                        "{\"type\":\"ack\",\"cmd\":\"%s\",\"ok\":%s,\"code\":\"%s\"}\n",
                        commandName(ack.command), ack.reply == Reply::Accepted ? "true" : "false", replyCode(ack.reply));
      lastFrameWasAck = true;
    } else if (telemetryPending) {
      length = formatTelemetry();
      lastFrameWasAck = false;
      lastTelemetryAt = now;
      telemetryPending = false;
    }
    remoteSent = 0;
    remoteLength = length > 0 && static_cast<size_t>(length) < sizeof(remoteFrame) ? length : 0;
  }
  const size_t remaining = remoteLength - remoteSent;
  const size_t count = remaining < static_cast<size_t>(freeSpace) ? remaining : static_cast<size_t>(freeSpace);
  if (count) remoteSent += Serial.write(reinterpret_cast<const uint8_t *>(remoteFrame + remoteSent), count);
}
#endif

void applyNavigation(EvCar::Drive command, uint32_t now) {
#if EV_BATTERY_DIAGNOSTIC
  (void)command;
  batteryLed.observe(navigator.diagnostics(), now);
#else
#if EV_DIAGNOSTIC || EV_REMOTE_CONTROL
  requested = command;
#endif
#if EV_REMOTE_CONTROL
  drive(command);
#endif
  showState(navigator.state(), now);
#endif
}
#endif

}  // namespace

void setup() {
  leftMotor.begin();
  rightMotor.begin();
  pinMode(LEFT_SENSOR, INPUT);
  pinMode(MIDDLE_SENSOR, INPUT);
  pinMode(RIGHT_SENSOR, INPUT);
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);
#if !EV_BATTERY_DIAGNOSTIC
  Serial.begin(9600);
#endif
#if EV_BENCH_TEST
  reply(F("EV BENCH: motors off. Lift all wheels."));
#else
  lastSampleAt = millis() - DRIVE_CONFIG.sampleMs;
#endif
}

void loop() {
#if EV_REMOTE_CONTROL
  receiveRemote(millis());
#endif
  const uint32_t now = millis();
#if EV_BENCH_TEST
  expireBenchTimers(now);
  readBenchCommands();
  reportSensors(millis());
#else
  if (navigator.stopTurnIfDue(now)) applyNavigation({0, 0}, now);
  if (now - lastSampleAt >= DRIVE_CONFIG.sampleMs) {
    lastSampleAt = now;
    const uint8_t raw = readSensors();
    const uint8_t pattern = EvCar::normalizeSensors(raw, DARK_HIGH_MASK);
#if EV_DIAGNOSTIC
    lastRaw = raw;
#endif
#if EV_DIAGNOSTIC || EV_REMOTE_CONTROL
    lastPattern = pattern;
#endif
#if EV_REMOTE_CONTROL
    if (remote.active()) {
      applyNavigation(navigator.sample(now, pattern), now);
    } else {
      const auto inactiveState = remote.mode() == ControlMode::Idle ? EvCar::State::Ready
                                : remote.mode() == ControlMode::Active ? navigator.state() : EvCar::State::Error;
      showState(inactiveState, now);
    }
#else
    applyNavigation(navigator.sample(now, pattern), now);
#endif
  }
#if EV_BATTERY_DIAGNOSTIC
  digitalWrite(LED_BUILTIN, batteryLed.isOn(now) ? HIGH : LOW);
#elif EV_DIAGNOSTIC
  reportDiagnostics(now);
#else
  sendRemote(now);
#endif
#endif
}
