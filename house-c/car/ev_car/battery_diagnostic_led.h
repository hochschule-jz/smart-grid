#ifndef HOUSE_C_EV_BATTERY_DIAGNOSTIC_LED_H
#define HOUSE_C_EV_BATTERY_DIAGNOSTIC_LED_H

#include "navigation.h"

namespace EvCar {

class BatteryDiagnosticLed {
 public:
  void observe(const NavigationStatus &status, uint32_t nowMs) {
    const Indication next = indicationFor(status);
    if (next == Indication::Driving) drove_ = true;
    if (next != indication_) {
      indication_ = next;
      changedAtMs_ = nowMs;
    }
  }

  bool isOn(uint32_t nowMs) const {
    if (indication_ == Indication::Driving) return true;

    constexpr uint16_t drivePulseMs = 1200;
    constexpr uint16_t drivePrefixMs = 1700;
    constexpr uint16_t groupMs = 2500;
    constexpr uint16_t flashCycleMs = 280;
    uint32_t phase = nowMs - changedAtMs_;
    if (drove_ && indication_ != Indication::Turning) {
      // Remember the drive request for this boot and repeat it before the stop code.
      phase %= drivePrefixMs + groupMs;
      if (phase < drivePrefixMs) return phase < drivePulseMs;
      phase -= drivePrefixMs;
    } else {
      phase %= groupMs;
    }
    return phase < static_cast<uint32_t>(indication_) * flashCycleMs &&
           phase % flashCycleMs < flashCycleMs / 2;
  }

 private:
  // The value of each non-driving indication is its short-flash count.
  enum class Indication : uint8_t {
    Driving = 0, Stabilizing = 1, TrackingDwell = 2, Turning = 3,
    LineLost = 4, Parked = 5, SampleGap = 6, OtherError = 7
  };

  static Indication indicationFor(const NavigationStatus &status) {
    switch (status.state) {
      case State::Ready:
        if (status.phase == StartupPhase::TrackingDwell) return Indication::TrackingDwell;
        return Indication::Stabilizing;
      case State::Driving: return Indication::Driving;
      case State::Recovering: return Indication::LineLost;
      case State::Turning: return Indication::Turning;
      case State::Parked: return Indication::Parked;
      case State::Error:
        if (status.reason == BlockReason::LineLost) return Indication::LineLost;
        if (status.reason == BlockReason::SampleGap) return Indication::SampleGap;
        return Indication::OtherError;
    }
    return Indication::OtherError;
  }

  Indication indication_ = Indication::Stabilizing;
  uint32_t changedAtMs_ = 0;
  bool drove_ = false;
};

}  // namespace EvCar

#endif
