#ifndef HOUSE_C_EV_NAVIGATION_H
#define HOUSE_C_EV_NAVIGATION_H

#include <stdint.h>

namespace EvCar {

enum class State : uint8_t { Ready, Driving, Recovering, Turning, Parked, Error };
enum class StartupPhase : uint8_t { Stabilizing, TrackingDwell, Complete };
enum class BlockReason : uint8_t {
  None, SensorStabilizing, AwaitTrackingPattern, TrackingDwell, ReacquiringLine,
  TurnSettling, Parked, LineLost, AmbiguousLine, UnqualifiedMarker, SampleGap, InvalidPattern, InvalidConfig
};

struct NavigationStatus {
  State state;
  StartupPhase phase;
  uint16_t dwellRemainingMs;
  BlockReason reason;
};

struct Drive {
  // Positive effort drives forward, negative effort drives in reverse.
  int16_t left;
  int16_t right;
};

constexpr uint16_t TurnSettleMs = 100;
constexpr uint16_t MaxRotationMs = 2000;

struct Config {
  uint16_t sampleMs = 10;
  uint16_t stabilizationMs = 2000;
  uint16_t startTrackingMs = 200;
  uint16_t recoveryWindowMs = 200;
  uint16_t reacquireMs = 30;
  uint16_t approachMs = 250;
  uint16_t parkConfirmMs = 80;
  uint8_t straightEffort = 200;
  uint8_t softInsideEffort = 170;
  uint8_t sharpInsideEffort = 140;
  uint8_t parkingEffort = 150;
  uint16_t rotationMs = 600;
  uint8_t rotationEffort = 200;
};

constexpr bool validConfig(const Config &config) {
  return config.sampleMs >= 5 && config.sampleMs <= 20 &&
         config.stabilizationMs > 0 &&
         config.startTrackingMs >= 2U * config.sampleMs &&
         config.reacquireMs >= config.sampleMs &&
         config.reacquireMs < config.recoveryWindowMs &&
         config.approachMs >= 2U * config.sampleMs &&
         config.parkConfirmMs >= 30 && config.parkConfirmMs <= 200 &&
         config.parkConfirmMs >= 2U * config.sampleMs &&
         config.sharpInsideEffort > 0 && config.sharpInsideEffort <= config.softInsideEffort &&
         config.softInsideEffort <= config.straightEffort &&
         config.parkingEffort > 0 && config.parkingEffort < config.straightEffort &&
         config.rotationMs >= config.sampleMs && config.rotationMs <= MaxRotationMs &&
         config.rotationEffort > 0;
}

// Each polarity bit is set when HIGH means dark for that channel.
constexpr uint8_t normalizeSensors(uint8_t raw, uint8_t darkHighMask) {
  return static_cast<uint8_t>(~(raw ^ darkHighMask) & 0x07U);
}

class Navigator {
 public:
  explicit Navigator(Config config);

  State state() const { return state_; }
  Drive sample(uint32_t nowMs, uint8_t pattern);
  // Check on every loop pass so the turn can end between navigation samples.
  bool stopTurnIfDue(uint32_t nowMs);
  NavigationStatus diagnostics() const;

 private:
  Drive sampleReady(uint32_t nowMs, uint8_t pattern);
  Drive sampleDriving(uint32_t nowMs, uint8_t pattern, uint8_t previous,
                      uint32_t previousDwellMs);
  Drive sampleRecovery(uint32_t nowMs, uint8_t pattern);
  Drive sampleTurning(uint32_t nowMs);
  Drive beginDriving(uint32_t nowMs, uint8_t pattern);
  Drive trackingDrive(uint8_t pattern) const;
  Drive stopWithError(BlockReason reason);

  Config config_;
  State state_;
  StartupPhase startPhase_ = StartupPhase::Stabilizing;
  BlockReason stoppedReason_ = BlockReason::None;
  uint8_t previousPattern_ = 0xff;
  uint32_t lastSampleMs_ = 0;
  uint32_t patternSinceMs_ = 0;
  uint32_t startupAtMs_ = 0;
  uint32_t lineLostAtMs_ = 0;
  uint32_t turnPhaseAtMs_ = 0;
  bool rotationPowered_ = false;
};

}  // namespace EvCar

#endif
