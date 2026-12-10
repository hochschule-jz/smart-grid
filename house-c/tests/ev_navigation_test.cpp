#include "../car/ev_car/navigation.h"

#include <assert.h>
#include <stdio.h>

namespace {

using EvCar::Config;
using EvCar::Drive;
using EvCar::Navigator;
using EvCar::State;

constexpr Config Defaults{};
constexpr Drive TrackingEffort[] = {
    {0, 0},
    {Defaults.straightEffort, Defaults.sharpInsideEffort},
    {Defaults.straightEffort, Defaults.straightEffort},
    {Defaults.straightEffort, Defaults.softInsideEffort},
    {Defaults.sharpInsideEffort, Defaults.straightEffort},
    {0, 0},
    {Defaults.softInsideEffort, Defaults.straightEffort},
    {0, 0},
};

void checkDrive(Drive drive, int16_t left, int16_t right) {
  assert(drive.left == left);
  assert(drive.right == right);
}

void feed(Navigator &car, uint32_t &now, uint8_t pattern, uint16_t count,
          int16_t left, int16_t right, uint16_t interval = Defaults.sampleMs) {
  for (uint16_t i = 0; i < count; ++i) {
    checkDrive(car.sample(now, pattern), left, right);
    now += interval;
  }
}

void start(Navigator &car, uint32_t &now) {
  assert(car.state() == State::Ready);
  feed(car, now, 2, 220, 0, 0);
  assert(car.state() == State::Ready);
  feed(car, now, 2, 1, Defaults.straightEffort, Defaults.straightEffort);
  assert(car.state() == State::Driving);
}

void centeredApproach(Navigator &car, uint32_t &now) {
  feed(car, now, 2, 25, Defaults.straightEffort, Defaults.straightEffort);
}

void completeTurn(Navigator &car, uint32_t &now) {
  assert(car.state() == State::Turning);
  feed(car, now, 0, EvCar::TurnSettleMs / Defaults.sampleMs - 1, 0, 0);
  for (uint16_t step = 0; step < Defaults.rotationMs / Defaults.sampleMs; ++step) {
    // Sample all eight patterns, including blank and another parking marker.
    feed(car, now, static_cast<uint8_t>(step % 8), 1, Defaults.rotationEffort, -Defaults.rotationEffort);
    assert(car.state() == State::Turning);
  }
  feed(car, now, 2, 1, 0, 0);
  assert(car.state() == State::Parked);
}

void checkPolarity() {
  for (uint8_t raw = 0; raw < 8; ++raw) {
    for (uint8_t highMask = 0; highMask < 8; ++highMask) {
      uint8_t expected = 0;
      for (uint8_t bit = 1; bit < 8; bit <<= 1) {
        if ((raw & bit) == (highMask & bit)) expected |= bit;
      }
      assert(EvCar::normalizeSensors(raw, highMask) == expected);
    }
  }
  assert(EvCar::normalizeSensors(0xff, 7) == 7);
}

void checkStartupSafety() {
  for (uint8_t pattern = 0; pattern < 8; ++pattern) {
    Navigator car(Defaults);
    uint32_t now = 0;
    feed(car, now, pattern, 220, 0, 0);
    assert(car.state() == State::Ready);
    const auto effort = TrackingEffort[pattern];
    if (effort.left) {
      feed(car, now, pattern, 1, effort.left, effort.right);
    } else {
      feed(car, now, pattern, 100, 0, 0);
      assert(car.state() == State::Ready);
      feed(car, now, 2, 20, 0, 0);
      feed(car, now, 2, 1, 200, 200);
    }
    assert(car.state() == State::Driving);
  }

  Navigator interrupted(Defaults);
  uint32_t now = 0;
  feed(interrupted, now, 7, 200, 0, 0);
  feed(interrupted, now, 2, 19, 0, 0);
  feed(interrupted, now, 6, 20, 0, 0);
  assert(interrupted.state() == State::Ready);
  feed(interrupted, now, 6, 1, 170, 200);
  assert(interrupted.state() == State::Driving);
}

void checkDrivingPatterns() {
  for (uint8_t pattern = 0; pattern < 8; ++pattern) {
    Navigator car(Defaults);
    uint32_t now = 0;
    start(car, now);
    const auto effort = TrackingEffort[pattern];
    feed(car, now, pattern, 1, effort.left, effort.right);
    if (effort.left != 0) {
      assert(car.state() == State::Driving);
    } else {
      if (pattern == 0) {
        assert(car.state() == State::Recovering);
        feed(car, now, 0, 20, 0, 0);
      }
      assert(car.state() == State::Error);
      feed(car, now, 2, 100, 0, 0);
      assert(car.state() == State::Error);
    }
  }
}

void checkParking() {
  Navigator car(Defaults);
  uint32_t now = 0;
  start(car, now);
  centeredApproach(car, now);
  feed(car, now, 7, 8, Defaults.parkingEffort, Defaults.parkingEffort);
  assert(car.state() == State::Driving);  // Only 70 ms of observed dark readings.
  feed(car, now, 7, 1, 0, 0);
  assert(car.diagnostics().reason == EvCar::BlockReason::TurnSettling);
  completeTurn(car, now);
  feed(car, now, 7, 100, 0, 0);
  feed(car, now, 2, 100, 0, 0);
  feed(car, now, 0, 100, 0, 0);
  assert(car.state() == State::Parked);

  Navigator corrected(Defaults);
  now = 0;
  start(corrected, now);
  centeredApproach(corrected, now);
  feed(corrected, now, 6, 1, Defaults.softInsideEffort, Defaults.straightEffort);
  feed(corrected, now, 7, 1, 0, 0);
  assert(corrected.state() == State::Error);

  Navigator disturbance(Defaults);
  now = 0;
  start(disturbance, now);
  centeredApproach(disturbance, now);
  feed(disturbance, now, 7, 1, Defaults.parkingEffort, Defaults.parkingEffort);
  feed(disturbance, now, 2, 1, Defaults.straightEffort, Defaults.straightEffort);
  assert(disturbance.state() == State::Driving);
  centeredApproach(disturbance, now);
  feed(disturbance, now, 7, 8, Defaults.parkingEffort, Defaults.parkingEffort);
  feed(disturbance, now, 7, 1, 0, 0);
  completeTurn(disturbance, now);

  for (uint8_t invalid = 0; invalid <= 5; invalid += 5) {
    Navigator interrupted(Defaults);
    now = 0;
    start(interrupted, now);
    centeredApproach(interrupted, now);
    feed(interrupted, now, 7, 1, Defaults.parkingEffort, Defaults.parkingEffort);
    feed(interrupted, now, invalid, 1, 0, 0);
    if (invalid == 0) {
      assert(interrupted.state() == State::Recovering);
      feed(interrupted, now, 0, 20, 0, 0);
    }
    assert(interrupted.state() == State::Error);
  }
}

void checkTurnTimeouts() {
  Config shortTurn;
  shortTurn.rotationMs = 45;  // Finish between two 10 ms navigation samples.
  shortTurn.rotationEffort = 165;
  Navigator precise(shortTurn);
  uint32_t now = 0;
  start(precise, now);
  centeredApproach(precise, now);
  feed(precise, now, 7, 8, Defaults.parkingEffort, Defaults.parkingEffort);
  feed(precise, now, 7, 1, 0, 0);
  feed(precise, now, 7, 9, 0, 0);
  feed(precise, now, 0, 5, 165, -165);
  assert(!precise.stopTurnIfDue(now - 6));
  assert(precise.stopTurnIfDue(now - 5));
  assert(precise.state() == State::Parked);
  feed(precise, now, 2, 50, 0, 0);

  const bool turnPhases[] = {false, true};
  for (bool powered : turnPhases) {
    Navigator stalled(Defaults);
    now = 0;
    start(stalled, now);
    centeredApproach(stalled, now);
    feed(stalled, now, 7, 8, Defaults.parkingEffort, Defaults.parkingEffort);
    feed(stalled, now, 7, 1, 0, 0);
    if (powered) {
      feed(stalled, now, 0, 9, 0, 0);
      feed(stalled, now, 0, 1, 200, -200);
    }
    assert(stalled.stopTurnIfDue(now + 21));
    assert(stalled.diagnostics().reason == EvCar::BlockReason::SampleGap);
    now += 21;
    feed(stalled, now, 7, 250, 0, 0);
    assert(stalled.state() == State::Error);
  }

  Navigator wraparound(Defaults);
  now = UINT32_MAX - 2900;  // Wrap while the turn is powered.
  start(wraparound, now);
  centeredApproach(wraparound, now);
  feed(wraparound, now, 7, 8, Defaults.parkingEffort, Defaults.parkingEffort);
  feed(wraparound, now, 7, 1, 0, 0);
  completeTurn(wraparound, now);
}

void checkMissedSamples() {
  Navigator centerGap(Defaults);
  uint32_t now = 0;
  feed(centerGap, now, 2, 219, 0, 0);
  now += 500;
  feed(centerGap, now, 2, 20, 0, 0);
  assert(centerGap.state() == State::Ready);
  feed(centerGap, now, 2, 1, Defaults.straightEffort, Defaults.straightEffort);
  assert(centerGap.state() == State::Driving);
  now += 3U * Defaults.sampleMs;
  feed(centerGap, now, 2, 1, 0, 0);
  assert(centerGap.state() == State::Error);

  Navigator recoveryGap(Defaults);
  now = 0;
  start(recoveryGap, now);
  feed(recoveryGap, now, 0, 1, 0, 0);
  now += 3U * Defaults.sampleMs;
  feed(recoveryGap, now, 2, 1, 0, 0);
  assert(recoveryGap.diagnostics().reason == EvCar::BlockReason::SampleGap);

  Navigator parkingGap(Defaults);
  now = 0;
  start(parkingGap, now);
  centeredApproach(parkingGap, now);
  feed(parkingGap, now, 7, 1, Defaults.parkingEffort, Defaults.parkingEffort);
  now += 2U * Defaults.sampleMs;  // 30 ms since the last sample, invalid parking dwell.
  feed(parkingGap, now, 7, 1, 0, 0);
  assert(parkingGap.state() == State::Error);
}

void checkRecoveryAndWraparound() {
  using EvCar::BlockReason;
  Navigator recovered(Defaults);
  uint32_t now = UINT32_MAX - 2230;
  start(recovered, now);
  feed(recovered, now, 0, 1, 0, 0);
  feed(recovered, now, 4, 2, 0, 0);
  feed(recovered, now, 3, 3, 0, 0);  // Reacquisition needs one stable pattern.
  feed(recovered, now, 3, 1, 200, 170);
  assert(recovered.state() == State::Driving);

  Navigator deadline(Defaults);
  now = 0;
  start(deadline, now);
  feed(deadline, now, 0, 17, 0, 0);
  feed(deadline, now, 2, 3, 0, 0);
  assert(deadline.state() == State::Recovering);
  feed(deadline, now, 2, 1, 200, 200);  // Stable on the 200 ms deadline.
  feed(deadline, now, 7, 1, 0, 0);
  assert(deadline.diagnostics().reason == BlockReason::UnqualifiedMarker);

  Navigator expired(Defaults);
  now = 0;
  start(expired, now);
  feed(expired, now, 0, 10, 0, 0);
  feed(expired, now, 2, 1, 0, 0);
  feed(expired, now, 0, 7, 0, 0);  // A brief reacquisition does not extend the window.
  feed(expired, now, 2, 3, 0, 0);
  assert(expired.diagnostics().reason == BlockReason::LineLost);
  feed(expired, now, 2, 100, 0, 0);

  Navigator newBoot(Defaults);
  now = UINT32_MAX - 1300;
  start(newBoot, now);
  centeredApproach(newBoot, now);
  feed(newBoot, now, 7, 8, Defaults.parkingEffort, Defaults.parkingEffort);
  feed(newBoot, now, 7, 1, 0, 0);
  completeTurn(newBoot, now);
}

void checkConfiguration() {
  static_assert(EvCar::validConfig(Defaults), "Defaults must compile as a safe configuration");
  Config fasterConfirmation;
  fasterConfirmation.parkConfirmMs = 30;
  Navigator car(fasterConfirmation);
  uint32_t now = 0;
  start(car, now);
  centeredApproach(car, now);
  feed(car, now, 7, 3, Defaults.parkingEffort, Defaults.parkingEffort);
  feed(car, now, 7, 1, 0, 0);
  completeTurn(car, now);

  Config badInterval;
  badInterval.sampleMs = 0;
  Navigator invalid(badInterval);
  assert(invalid.state() == State::Error);
  checkDrive(invalid.sample(0, 0), 0, 0);

  Config undersampled;
  undersampled.sampleMs = 20;
  undersampled.parkConfirmMs = 30;
  assert(!EvCar::validConfig(undersampled));

  Config badRotation;
  badRotation.rotationMs = EvCar::MaxRotationMs + 1;
  assert(!EvCar::validConfig(badRotation));
  badRotation.rotationMs = EvCar::MaxRotationMs;
  assert(EvCar::validConfig(badRotation));
  badRotation.rotationEffort = 0;
  assert(!EvCar::validConfig(badRotation));
  Navigator invalidTurn(badRotation);
  feed(invalidTurn, now, 2, 250, 0, 0);
  assert(invalidTurn.state() == State::Error);
}

void checkDiagnostics() {
  using EvCar::BlockReason;
  using EvCar::StartupPhase;
  Navigator car(Defaults);
  uint32_t now = 0;
  feed(car, now, 0, 181, 0, 0);
  assert(car.diagnostics().dwellRemainingMs == 200);
  assert(car.diagnostics().reason == BlockReason::SensorStabilizing);
  feed(car, now, 0, 20, 0, 0);
  assert(car.diagnostics().phase == StartupPhase::TrackingDwell);
  assert(car.diagnostics().reason == BlockReason::AwaitTrackingPattern);
  feed(car, now, 2, 11, 0, 0);
  assert(car.diagnostics().dwellRemainingMs == 100);
  assert(car.diagnostics().reason == BlockReason::TrackingDwell);
  feed(car, now, 0, 1, 0, 0);
  assert(car.diagnostics().dwellRemainingMs == 200);
  assert(car.diagnostics().reason == BlockReason::AwaitTrackingPattern);

  const uint8_t failures[] = {5, 7};
  const BlockReason reasons[] = {BlockReason::AmbiguousLine, BlockReason::UnqualifiedMarker};
  for (uint8_t i = 0; i < 2; ++i) {
    Navigator driving(Defaults);
    now = 0;
    start(driving, now);
    assert(driving.diagnostics().phase == StartupPhase::Complete);
    assert(driving.diagnostics().reason == BlockReason::None);
    feed(driving, now, failures[i], 1, 0, 0);
    feed(driving, now, 2, 1, 0, 0);
    assert(driving.diagnostics().state == State::Error);
    assert(driving.diagnostics().reason == reasons[i]);
  }
  Navigator late(Defaults);
  now = 0;
  start(late, now);
  now += 3U * Defaults.sampleMs;
  feed(late, now, 2, 1, 0, 0);
  assert(late.diagnostics().reason == BlockReason::SampleGap);
}

}  // namespace

int main() {
  checkPolarity();
  checkStartupSafety();
  checkDrivingPatterns();
  checkParking();
  checkTurnTimeouts();
  checkMissedSamples();
  checkRecoveryAndWraparound();
  checkConfiguration();
  checkDiagnostics();
  puts("EV navigation tests passed");
}
