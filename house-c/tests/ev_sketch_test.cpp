// Host test of the actual sketch's motor and sensor I/O in all build modes.
#include "../car/ev_car/ev_car.ino"

#include <cassert>
#include <cstdio>
#include <string>

namespace {

void setSensors(uint8_t raw) {
  TestArduino::inputs[11] = (raw >> 2) & 1;
  TestArduino::inputs[7] = (raw >> 1) & 1;
  TestArduino::inputs[8] = raw & 1;
}

void step(uint32_t durationMs) {
  for (uint32_t elapsed = 0; elapsed < durationMs; ++elapsed) {
    ++TestArduino::now;
    loop();
  }
}

void expectMotors(int16_t leftEffort, int16_t rightEffort) {
  const auto &pin = TestArduino::outputs;
  assert(pin[2] == (leftEffort > 0 ? HIGH : LOW));
  assert(pin[4] == (rightEffort > 0 ? HIGH : LOW));
  assert(pin[5] == (leftEffort > 0 ? 255 - leftEffort : -leftEffort));
  assert(pin[6] == (rightEffort > 0 ? 255 - rightEffort : -rightEffort));
}

void expectSafeSetup() {
  assert(Serial.baud == (EV_BATTERY_DIAGNOSTIC ? 0UL : 9600UL));
  const auto &mode = TestArduino::modes;
  assert(mode[2] == OUTPUT && mode[4] == OUTPUT && mode[5] == OUTPUT && mode[6] == OUTPUT);
  assert(mode[11] == INPUT && mode[7] == INPUT && mode[8] == INPUT);
  assert(mode[13] == OUTPUT);
  expectMotors(0, 0);
}

#if EV_BENCH_TEST
void command(const char *line) {
  Serial.receive(std::string(line) + "\n");
  for (int attempts = 0; Serial.available() && attempts < 64; ++attempts) loop();
  assert(Serial.available() == 0);
}

void checkBench() {
  setSensors(0b010);
  step(2250);
  expectMotors(0, 0);  // Autonomous startup has no effect in a bench build.

  setSensors(0b101);
  step(210);
  assert(Serial.output.find("L=1 M=0 R=1 pattern=101\r\n") != std::string::npos);
  command("LEFT");
  command("arm");
  command("RIGHT");
  expectMotors(0, 0);

  command("ARM");
  command("LEFT");
  expectMotors(70, 0);
  Serial.writeSpace = 0;
  step(249);
  expectMotors(70, 0);
  step(1);
  expectMotors(0, 0);
  command("RIGHT");
  expectMotors(0, 0);  // The pulse consumed the arm.
  Serial.writeSpace = 64;

  command("SPEED 1");
  command("ARM");
  command("RIGHT");
  expectMotors(0, 1);
  command("STOP");
  expectMotors(0, 0);

  command("SPEED 100");
  command("SPEED 101");
  command("SPEED 0");
  command("ARM");
  command("LEFT");
  expectMotors(100, 0);
  command("STOP");
  expectMotors(0, 0);

  command("ARM");
  step(3000);
  command("RIGHT");
  expectMotors(0, 0);
}
#elif EV_DIAGNOSTIC
void expectTrace(const char *fields) {
  assert(Serial.output.find(fields) != std::string::npos);
}

void checkDiagnosticWait() {
  step(2401);
  expectTrace("phase=TrackingDwell dwell_ms=200 effort=0,0 pwm=0,0 reason=await_tracking_pattern");
  setSensors(0b110);
  step(410);
  expectTrace("raw=110 norm=110 state=DRIVING phase=Complete dwell_ms=0 effort=170,200 pwm=85,55");
}

void checkDiagnosticDrive(bool park) {
  step(199);
  assert(Serial.output.empty());
  step(2);
  expectTrace("raw=010 norm=010 state=READY phase=Stabilizing dwell_ms=1810");
  expectTrace("reason=sensor_stabilizing outputs=off\r\n");
  const size_t firstReportSize = Serial.output.size();
  step(198);
  assert(Serial.output.size() == firstReportSize);
  step(1802);
  expectTrace("raw=010 norm=010 state=READY phase=TrackingDwell");
  expectTrace("reason=tracking_dwell outputs=off");
  step(201);
  expectTrace("state=DRIVING phase=Complete dwell_ms=0 effort=200,200 pwm=55,55 reason=diagnostic_outputs_off");

  if (park) {
    step(370);  // Start the marker just ahead of a report to observe approach effort.
    setSensors(0b111);
    step(200);
    expectTrace("raw=111 norm=111 state=DRIVING phase=Complete dwell_ms=0 effort=150,150 pwm=105,105");
    setSensors(0b000);
    step(700);
    expectTrace("state=TURNING phase=Complete");
    expectTrace("effort=200,-200 pwm=55,200 reason=diagnostic_outputs_off");
    expectTrace("state=PARKED phase=Complete dwell_ms=0 effort=0,0 pwm=0,0 reason=parked");
    return;
  }

  Serial.receive("ARM\nLEFT\n");
  Serial.writeSpace = 0;
  const size_t beforeBlocked = Serial.output.size();
  setSensors(0b100);
  step(400);
  assert(Serial.output.size() == beforeBlocked);
  expectMotors(0, 0);
  Serial.writeSpace = 1;
  step(210);
  expectTrace("raw=100 norm=100 state=DRIVING phase=Complete dwell_ms=0 effort=140,200 pwm=115,55");
  assert(Serial.available() > 0);
  Serial.writeSpace = 64;

  setSensors(0b000);
  step(420);
  expectTrace("state=RECOVERING phase=Complete");
  expectTrace("reason=reacquiring_line outputs=off");
  expectTrace("raw=000 norm=000 state=ERROR phase=Complete dwell_ms=0 effort=0,0 pwm=0,0 reason=line_lost");
  setSensors(0b010);
  step(300);
  expectTrace("raw=010 norm=010 state=ERROR phase=Complete dwell_ms=0 effort=0,0 pwm=0,0 reason=line_lost");
}
#elif EV_BATTERY_DIAGNOSTIC
void expectLed(bool on) {
  assert(TestArduino::outputs[13] == (on ? HIGH : LOW));
}

void checkLedCycle(uint8_t flashes, bool drivePrefix) {
  const uint32_t prefix = drivePrefix ? 1700 : 0;
  for (uint32_t elapsed = 0; elapsed < prefix + 2500; ++elapsed) {
    if (elapsed < prefix) {
      expectLed(elapsed < 1200);
    } else {
      const uint32_t group = elapsed - prefix;
      expectLed(group < flashes * 280U && group % 280 < 140);
    }
    step(1);
  }
  expectLed(true);  // The next cycle repeats without losing the drive request.
}

void checkBatteryWait() {
  step(1);
  expectLed(true);  // One short pulse during stabilization.
  step(139);
  expectLed(false);
  step(1861);
  checkLedCycle(2, false);  // Stabilization elapsed; no valid tracking pattern yet.
}

void checkBatteryDriving(const std::string &stop) {
  step(2201);
  expectLed(true);
  expectMotors(0, 0);
  if (stop == "line-lost") {
    setSensors(0b000);
    step(10);  // A stop on the very next sample still retains the drive indication.
    checkLedCycle(4, true);
    assert(navigator.diagnostics().reason == EvCar::BlockReason::LineLost);
  } else if (stop == "recovery") {
    setSensors(0b000);
    step(10);
    setSensors(0b110);
    step(30);
    assert(navigator.state() == EvCar::State::Recovering);
    step(10);
    assert(navigator.state() == EvCar::State::Driving);
    step(2000);
    expectLed(true);
  } else if (stop == "park") {
    step(250);
    setSensors(0b111);
    step(90);
    expectLed(true);
    step(140);
    expectLed(false);  // Turning has a short-flash code before the parked history prefix.
    step(420);
    expectLed(true);
    step(140);
    checkLedCycle(5, true);
  } else if (stop == "timeout") {
    TestArduino::now += 31;
    loop();
    checkLedCycle(6, true);
  } else if (stop == "other-error") {
    setSensors(0b101);
    step(10);
    checkLedCycle(7, true);
  } else {
    step(2500);
    expectLed(true);
    assert(navigator.state() == EvCar::State::Driving);
  }
}
#else
void sendCommand(const std::string &line) {
  Serial.receive(line + "\n");
  while (Serial.available()) loop();
}

void stepWithHeartbeat(uint32_t durationMs) {
  while (durationMs) {
    const uint32_t part = durationMs < 400 ? durationMs : 400;
    Serial.receive("HEARTBEAT\n");
    step(part);
    durationMs -= part;
  }
}

void checkDriving(bool steeredStart) {
  Serial.receive("START\n");
  stepWithHeartbeat(2200);
  expectMotors(0, 0);
  step(1);
  expectMotors(steeredStart ? 170 : 200, 200);

  setSensors(0b100);
  step(10);
  expectMotors(140, 200);
  setSensors(0b110);
  step(10);
  expectMotors(170, 200);
  setSensors(0b001);
  step(10);
  expectMotors(200, 140);
  setSensors(0b011);
  step(10);
  expectMotors(200, 170);
  setSensors(0b000);
  step(10);
  expectMotors(0, 0);
  setSensors(0b010);
  step(30);
  expectMotors(0, 0);
  step(10);
  expectMotors(200, 200);

  setSensors(0b000);
  step(210);
  expectMotors(0, 0);
  setSensors(0b010);
  step(500);
  expectMotors(0, 0);
}

void checkParkingTurn(const std::string &scenario) {
  Serial.receive("START\n");
  if (scenario == "turn-heartbeat") {
    stepWithHeartbeat(1100);
    step(1351);
  } else {
    stepWithHeartbeat(2451);
  }
  expectMotors(200, 200);
  setSensors(0b111);
  step(10);
  expectMotors(150, 150);
  step(79);
  expectMotors(150, 150);
  step(1);
  expectMotors(0, 0);
  assert(navigator.state() == EvCar::State::Turning);
  setSensors(0b000);
  step(99);
  expectMotors(0, 0);
  step(1);
  const auto &pin = TestArduino::outputs;
  assert(pin[2] == HIGH && pin[5] == 55 && pin[4] == LOW && pin[6] == 200);

  if (scenario == "turn-timeout") {
    TestArduino::now += 31;
    loop();
    assert(navigator.diagnostics().reason == EvCar::BlockReason::SampleGap);
  } else if (scenario == "turn-stop") {
    sendCommand("STOP");
    assert(remote.mode() == EvCar::ControlMode::Stopped);
  } else if (scenario == "turn-heartbeat") {
    step(200);
    assert(remote.mode() == EvCar::ControlMode::LinkLost);
  } else {
    setSensors(0b111);
    TestArduino::now += 11;
    loop();  // Offset navigation samples so the motor deadline lands between them.
    step(588);
    expectMotors(200, -200);
    setSensors(0b010);
    step(1);
    assert(navigator.state() == EvCar::State::Parked);
  }
  expectMotors(0, 0);
  setSensors(0b111);
  step(300);
  expectMotors(0, 0);
  setSensors(0b010);
  step(500);
  expectMotors(0, 0);
}

void checkRemoteCommands() {
  step(5200);
  const std::string idle = "\"type\":\"telemetry\",\"state\":\"IDLE\"";
  const auto first = Serial.output.find(idle);
  assert(first != std::string::npos && Serial.output.find(idle, first + 1) != std::string::npos);
  expectMotors(0, 0);

  Serial.receive("STA");
  step(510);
  sendCommand("RT");
  sendCommand("AAAAAAAAAAAAAAAAAAAASTART");
  Serial.receive(std::string("ST\0ART\n", 7));
  step(25);
  assert(Serial.output.find("\"code\":\"invalid_command\"") != std::string::npos);
  assert(remote.mode() == EvCar::ControlMode::Idle);

  Serial.receive("ST");
  step(40);
  expectMotors(0, 0);
  Serial.receive("ART\r\nSTATUS\n");
  stepWithHeartbeat(2250);
  expectMotors(200, 200);
  assert(Serial.output.find("\"cmd\":\"START\",\"ok\":true") != std::string::npos);
  assert(Serial.output.find("\"cmd\":\"STATUS\",\"ok\":true") != std::string::npos);
  sendCommand("START");
  step(20);
  assert(Serial.output.find("\"code\":\"already_started\"") != std::string::npos);

  Serial.writeSpace = 0;
  Serial.receive("STATUS\nSTATUS\nSTATUS\nSTATUS\nSTOP\n");
  step(5);  // STOP still applies with the reply queue and transmit buffer blocked.
  expectMotors(0, 0);
  assert(remote.mode() == EvCar::ControlMode::Stopped);
  Serial.writeSpace = 64;
  step(50);
  sendCommand("START");
  step(20);
  assert(Serial.output.find("\"code\":\"reset_required\"") != std::string::npos);
  sendCommand("RESET");
  step(2500);
  expectMotors(0, 0);
  assert(remote.mode() == EvCar::ControlMode::Idle);
}

void checkHeartbeatLatch() {
  sendCommand("START");
  step(1999);
  expectMotors(0, 0);
  assert(remote.active());
  Serial.receive("HEARTBEAT\n");  // Input at the deadline cannot renew an expired lease.
  step(1);
  assert(remote.mode() == EvCar::ControlMode::LinkLost);
  step(20);
  assert(Serial.output.find("\"state\":\"LINK_LOST\",\"line\":2,\"left\":0,\"right\":0") != std::string::npos);
  sendCommand("HEARTBEAT");
  sendCommand("START");
  step(50);
  assert(remote.mode() == EvCar::ControlMode::LinkLost);
  expectMotors(0, 0);
}

void expectStationaryTelemetry(const char *state, uint8_t pattern) {
  const std::string expected = std::string("\"type\":\"telemetry\",\"state\":\"") + state +
                               "\",\"line\":" + std::to_string(pattern) + ",\"left\":0,\"right\":0";
  assert(Serial.output.find(expected) != std::string::npos);
  expectMotors(0, 0);
}

void checkStationaryStatus(const char *state) {
  for (uint8_t pattern = 0; pattern < 8; ++pattern) {
    setSensors(pattern);
    step(10);  // Change the pin levels before requesting STATUS.
    Serial.output.clear();
    sendCommand("STATUS");
    step(20);
    assert(Serial.output.find("\"cmd\":\"STATUS\",\"ok\":true") != std::string::npos);
    expectStationaryTelemetry(state, pattern);
  }
}

void checkStationarySensors() {
  setSensors(0);
  step(20);
  expectStationaryTelemetry("IDLE", 0);
  checkStationaryStatus("IDLE");

  // Verify unsolicited telemetry also reads new sensor input without a command.
  setSensors(0b010);
  Serial.output.clear();
  step(5010);
  expectStationaryTelemetry("IDLE", 2);

  sendCommand("STOP");
  step(20);
  checkStationaryStatus("STOPPED");
  setSensors(0b100);
  Serial.output.clear();
  step(5010);
  expectStationaryTelemetry("STOPPED", 4);

  sendCommand("RESET");
  step(20);
  checkStationaryStatus("IDLE");
  assert(!remote.active());
  for (int pin : {2, 4, 5, 6}) {
    assert(TestArduino::highWrites[pin] == 0 && TestArduino::pwmWrites[pin] == 0);
  }
}
#endif

}  // namespace

int main(int argc, char **argv) {
  const std::string scenario = argc == 2 ? argv[1] : "";
  setSensors(scenario == "waiting" ? 0b000 : scenario == "steered-start" ? 0b110 : 0b010);
  for (int pin : {2, 4, 5, 6}) TestArduino::outputs[pin] = HIGH;
  setup();
  expectSafeSetup();
#if EV_BENCH_TEST
  checkBench();
  std::puts("EV sketch bench I/O tests passed.");
#elif EV_DIAGNOSTIC
  if (scenario == "waiting") {
    checkDiagnosticWait();
  } else {
    checkDiagnosticDrive(scenario == "park");
  }
  expectMotors(0, 0);
  for (int pin : {2, 4, 5, 6}) {
    assert(TestArduino::highWrites[pin] == 0 && TestArduino::pwmWrites[pin] == 0);
  }
  std::puts("EV sketch diagnostic I/O tests passed.");
#elif EV_BATTERY_DIAGNOSTIC
  if (scenario == "waiting") {
    checkBatteryWait();
  } else {
    checkBatteryDriving(scenario);
  }
  expectMotors(0, 0);
  for (int pin : {2, 4, 5, 6}) {
    assert(TestArduino::highWrites[pin] == 0 && TestArduino::pwmWrites[pin] == 0);
  }
  assert(Serial.output.empty());
  std::puts("EV sketch battery diagnostic I/O tests passed.");
#else
  if (scenario == "park" || scenario == "turn-timeout" || scenario == "turn-stop" || scenario == "turn-heartbeat") {
    checkParkingTurn(scenario);
  } else if (scenario == "remote") {
    checkRemoteCommands();
  } else if (scenario == "heartbeat") {
    checkHeartbeatLatch();
  } else if (scenario == "stationary-sensors") {
    checkStationarySensors();
  } else {
    checkDriving(scenario == "steered-start");
  }
  std::puts("EV sketch autonomous I/O tests passed.");
#endif
}
