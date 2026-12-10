#pragma once

#include <stdint.h>

namespace HouseC {

// At 60x, one watt applied for one real millisecond is 1/60000 simulated Wh.
constexpr uint32_t ENERGY_UNITS_PER_WH = 60000;
constexpr uint8_t CAPACITY_WH = 50;
constexpr uint32_t CAPACITY = CAPACITY_WH * ENERGY_UNITS_PER_WH;
constexpr uint32_t UNITS_PER_SOC_PERCENT = CAPACITY / 100;
constexpr uint8_t HOUSEHOLD_W = 8;
constexpr uint8_t CHARGE_W = 10;
constexpr uint8_t MAX_DISCHARGE_W = 8;

enum class Scenario : uint8_t { Unset, V2h, H2v, Automatic };
enum class Mode : uint8_t { Idle, H2v, V2h };
enum class Phase : uint8_t {
  Initializing, Ready, WaitingForVehicle, VehicleDetected, VehicleDeparted,
  V2hActive, H2vActive, AutoIdle, Paused, V2hCompleted, H2vCompleted, Stopped, Blocked, Error
};
enum class Reason : uint8_t {
  None, SetupRequired, InvalidState, ScenarioConflict, NotParked, VehicleDeparted,
  ReserveReached, TargetReached, AutoChargeTarget, AutoDischargeLimit, NoDemand, AutoIdle,
  InvalidCommand, InvalidParams, ModelError
};

struct Power {
  uint8_t demand;
  uint8_t charge;
  uint8_t discharge;
};

struct SimulationState {
  Phase phase;
  Scenario scenario;
  Reason reason;
  bool vehiclePresent;
  bool initialized;
  uint32_t stored;
  uint64_t h2v;
  uint64_t v2h;
  uint64_t consumed;

  Mode mode() const;
  Power power(bool fanEnabled) const;
};

class EnergySimulation {
 public:
  explicit EnergySimulation(bool fanEnabled) : fanEnabled_(fanEnabled) {}

  const SimulationState &state() const { return state_; }
  void begin(uint32_t now);
  bool advance(uint32_t now);
  uint32_t phaseAge(uint32_t now) const { return now - phaseSince_; }
  bool departureStoppedRun() const { return afterDeparture_ == Phase::Stopped; }

  void setPresence(bool present, uint32_t now);
  Reason selectScenario(Scenario scenario, uint32_t now);
  Reason start(uint32_t now);
  Reason pause(uint32_t now);
  Reason resume(uint32_t now);
  Reason stop(uint32_t now);
  Reason reset(uint32_t now);
  Reason setCharging(bool requested, uint32_t now);

 private:
  SimulationState state_{Phase::Initializing, Scenario::Unset, Reason::None,
                         false, false, 0, 0, 0, 0};
  bool fanEnabled_;
  Mode autoDirection_ = Mode::Idle;
  Phase afterDeparture_ = Phase::Ready;
  uint32_t lastUpdate_ = 0;
  uint32_t phaseSince_ = 0;

  bool running() const;
  void enter(Phase phase, uint32_t now, Reason reason = Reason::None);
  void enterReady(uint32_t now);
  Reason startBlock() const;
  void runWhenPresent(uint32_t now);
};

}  // namespace HouseC
