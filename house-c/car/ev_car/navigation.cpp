#include "navigation.h"

namespace EvCar {
namespace {

constexpr Drive Stopped{0, 0};
constexpr uint8_t Blank = 0;
constexpr uint8_t Right = 1;
constexpr uint8_t Center = 2;
constexpr uint8_t CenterRight = 3;
constexpr uint8_t Left = 4;
constexpr uint8_t Ambiguous = 5;
constexpr uint8_t CenterLeft = 6;
constexpr uint8_t Marker = 7;
constexpr uint8_t Unobserved = 0xff;

bool isTrackingPattern(uint8_t pattern) {
  return pattern >= Right && pattern <= CenterLeft && pattern != Ambiguous;
}

uint16_t remainingMs(uint16_t duration, uint32_t elapsed) {
  return elapsed < duration ? static_cast<uint16_t>(duration - elapsed) : 0;
}

}  // namespace

Navigator::Navigator(Config config)
    : config_(config), state_(validConfig(config_) ? State::Ready : State::Error),
      stoppedReason_(state_ == State::Error ? BlockReason::InvalidConfig : BlockReason::None) {}

Drive Navigator::sample(uint32_t nowMs, uint8_t pattern) {
  stopTurnIfDue(nowMs);
  if (state_ == State::Parked || state_ == State::Error) return Stopped;
  if (pattern > Marker) return stopWithError(BlockReason::InvalidPattern);
  if (state_ == State::Turning) {
    lastSampleMs_ = nowMs;
    return sampleTurning(nowMs);
  }

  const uint32_t gapMs = nowMs - lastSampleMs_;
  if ((state_ == State::Driving || state_ == State::Recovering) && gapMs > 3U * config_.sampleMs) {
    return stopWithError(BlockReason::SampleGap);
  }

  // Allow loop jitter, but never let a gap larger than two periods satisfy a dwell.
  if (previousPattern_ == Unobserved) startupAtMs_ = nowMs;
  const uint8_t previous = gapMs <= 2U * config_.sampleMs ? previousPattern_ : Unobserved;
  const uint32_t previousDwellMs = lastSampleMs_ - patternSinceMs_;
  if (previous != pattern) patternSinceMs_ = nowMs;
  lastSampleMs_ = nowMs;
  previousPattern_ = pattern;

  if (state_ == State::Ready) return sampleReady(nowMs, pattern);
  if (state_ == State::Recovering) return sampleRecovery(nowMs, pattern);
  return sampleDriving(nowMs, pattern, previous, previousDwellMs);
}

NavigationStatus Navigator::diagnostics() const {
  if (state_ == State::Error) {
    return {state_, startPhase_, 0, stoppedReason_};
  }
  if (state_ == State::Parked) return {state_, startPhase_, 0, BlockReason::Parked};
  if (state_ == State::Driving) return {state_, startPhase_, 0, BlockReason::None};
  if (state_ == State::Recovering) {
    return {state_, startPhase_, remainingMs(config_.recoveryWindowMs, lastSampleMs_ - lineLostAtMs_),
            BlockReason::ReacquiringLine};
  }
  if (state_ == State::Turning) {
    const uint16_t duration = rotationPowered_ ? config_.rotationMs : TurnSettleMs;
    return {state_, startPhase_, remainingMs(duration, lastSampleMs_ - turnPhaseAtMs_),
            rotationPowered_ ? BlockReason::None : BlockReason::TurnSettling};
  }

  if (startPhase_ == StartupPhase::Stabilizing) {
    return {state_, startPhase_, remainingMs(config_.stabilizationMs, lastSampleMs_ - startupAtMs_),
            BlockReason::SensorStabilizing};
  }
  if (!isTrackingPattern(previousPattern_)) {
    return {state_, startPhase_, config_.startTrackingMs, BlockReason::AwaitTrackingPattern};
  }
  return {state_, startPhase_, remainingMs(config_.startTrackingMs, lastSampleMs_ - patternSinceMs_),
          BlockReason::TrackingDwell};
}

Drive Navigator::sampleReady(uint32_t nowMs, uint8_t pattern) {
  if (startPhase_ == StartupPhase::Stabilizing) {
    if (nowMs - startupAtMs_ < config_.stabilizationMs) return Stopped;
    startPhase_ = StartupPhase::TrackingDwell;
    // Samples taken while the sensors are settling cannot qualify the start.
    patternSinceMs_ = nowMs;
  }
  if (isTrackingPattern(pattern) && nowMs - patternSinceMs_ >= config_.startTrackingMs) {
    startPhase_ = StartupPhase::Complete;
    return beginDriving(nowMs, pattern);
  }
  return Stopped;
}

Drive Navigator::sampleDriving(uint32_t nowMs, uint8_t pattern, uint8_t previous,
                               uint32_t previousDwellMs) {
  if (pattern == Blank) {
    state_ = State::Recovering;
    lineLostAtMs_ = nowMs;
    return Stopped;
  }
  if (pattern == Ambiguous) return stopWithError(BlockReason::AmbiguousLine);
  if (pattern == Marker) {
    if (previous != Marker &&
        (previous != Center || previousDwellMs < config_.approachMs)) {
      return stopWithError(BlockReason::UnqualifiedMarker);
    }
    if (nowMs - patternSinceMs_ >= config_.parkConfirmMs) {
      state_ = State::Turning;
      turnPhaseAtMs_ = nowMs;
      return Stopped;
    }
    return {config_.parkingEffort, config_.parkingEffort};
  }
  return trackingDrive(pattern);
}

Drive Navigator::sampleRecovery(uint32_t nowMs, uint8_t pattern) {
  const uint32_t elapsed = nowMs - lineLostAtMs_;
  if (elapsed > config_.recoveryWindowMs) return stopWithError(BlockReason::LineLost);
  if (pattern == Ambiguous) return stopWithError(BlockReason::AmbiguousLine);
  if (pattern == Marker) return stopWithError(BlockReason::UnqualifiedMarker);
  if (isTrackingPattern(pattern) && nowMs - patternSinceMs_ >= config_.reacquireMs) {
    return beginDriving(nowMs, pattern);
  }
  if (elapsed == config_.recoveryWindowMs) return stopWithError(BlockReason::LineLost);
  return Stopped;
}

bool Navigator::stopTurnIfDue(uint32_t nowMs) {
  if (state_ != State::Turning) return false;
  if (nowMs - lastSampleMs_ > 3U * config_.sampleMs) {
    stopWithError(BlockReason::SampleGap);
    return true;
  }
  if (rotationPowered_ && nowMs - turnPhaseAtMs_ >= config_.rotationMs) {
    state_ = State::Parked;
    return true;
  }
  return false;
}

Drive Navigator::sampleTurning(uint32_t nowMs) {
  if (!rotationPowered_) {
    if (nowMs - turnPhaseAtMs_ < TurnSettleMs) return Stopped;
    rotationPowered_ = true;
    turnPhaseAtMs_ = nowMs;
  }
  const int16_t effort = config_.rotationEffort;
  return {effort, static_cast<int16_t>(-effort)};
}

Drive Navigator::beginDriving(uint32_t nowMs, uint8_t pattern) {
  state_ = State::Driving;
  // Only time actively driving can qualify a centered parking approach.
  patternSinceMs_ = nowMs;
  return trackingDrive(pattern);
}

Drive Navigator::trackingDrive(uint8_t pattern) const {
  switch (pattern) {
    case Center:
      return {config_.straightEffort, config_.straightEffort};
    case Left:
      return {config_.sharpInsideEffort, config_.straightEffort};
    case CenterLeft:
      return {config_.softInsideEffort, config_.straightEffort};
    case Right:
      return {config_.straightEffort, config_.sharpInsideEffort};
    case CenterRight:
      return {config_.straightEffort, config_.softInsideEffort};
    default:
      return Stopped;
  }
}

Drive Navigator::stopWithError(BlockReason reason) {
  state_ = State::Error;
  stoppedReason_ = reason;
  return Stopped;
}

}  // namespace EvCar
