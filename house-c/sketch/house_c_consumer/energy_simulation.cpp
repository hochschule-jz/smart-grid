#include "energy_simulation.h"

namespace HouseC {
namespace {

constexpr uint32_t RESERVE = 30 * UNITS_PER_SOC_PERCENT;
constexpr uint32_t CHARGE_TARGET = 80 * UNITS_PER_SOC_PERCENT;
constexpr uint32_t AUTO_CHARGE_START = 40 * UNITS_PER_SOC_PERCENT;
constexpr uint32_t AUTO_CHARGE_STOP = 60 * UNITS_PER_SOC_PERCENT;
constexpr uint32_t AUTO_DISCHARGE_START = 70 * UNITS_PER_SOC_PERCENT;
constexpr uint32_t AUTO_DISCHARGE_STOP = 55 * UNITS_PER_SOC_PERCENT;
constexpr uint8_t DISCHARGE_W = HOUSEHOLD_W < MAX_DISCHARGE_W ? HOUSEHOLD_W : MAX_DISCHARGE_W;
constexpr uint32_t STARTUP_MESSAGE_MS = 1000;
constexpr uint32_t DEPARTURE_MESSAGE_MS = 1500;

}  // namespace

Mode SimulationState::mode() const {
  if (vehiclePresent) {
    if (phase == Phase::H2vActive) return Mode::H2v;
    if (phase == Phase::V2hActive) return Mode::V2h;
  }
  return Mode::Idle;
}

Power SimulationState::power(bool fanEnabled) const {
  const Mode direction = mode();
  const bool showLoad = phase == Phase::VehicleDetected || phase == Phase::AutoIdle || direction != Mode::Idle;
  const uint8_t demand = fanEnabled && vehiclePresent && showLoad ? HOUSEHOLD_W : 0;
  return {demand, direction == Mode::H2v ? CHARGE_W : uint8_t{0},
          direction == Mode::V2h && demand > 0 ? DISCHARGE_W : uint8_t{0}};
}

void EnergySimulation::begin(uint32_t now) {
  lastUpdate_ = phaseSince_ = now;
}

bool EnergySimulation::running() const {
  return state_.phase == Phase::WaitingForVehicle || state_.phase == Phase::H2vActive ||
         state_.phase == Phase::V2hActive || state_.phase == Phase::AutoIdle;
}

void EnergySimulation::enter(Phase phase, uint32_t now, Reason reason) {
  if (state_.phase != phase) phaseSince_ = now;
  state_.phase = phase;
  state_.reason = reason;
}

void EnergySimulation::enterReady(uint32_t now) {
  enter(state_.vehiclePresent ? Phase::VehicleDetected : Phase::Ready, now);
}

bool EnergySimulation::advance(uint32_t now) {
  const Phase previous = state_.phase;
  const uint32_t elapsed = now - lastUpdate_;
  lastUpdate_ = now;

  if (state_.initialized && elapsed > 0 && state_.phase != Phase::Error) {
    if (state_.stored > CAPACITY) {
      enter(Phase::Error, now, Reason::ModelError);
      return true;
    }

    const Power power = state_.power(fanEnabled_);
    uint64_t householdUse = uint64_t{power.demand} * elapsed;
    const bool charging = power.charge > 0;
    if (charging || power.discharge > 0) {
      const bool automatic = state_.scenario == Scenario::Automatic;
      const uint32_t target = charging ? (automatic ? AUTO_CHARGE_STOP : CHARGE_TARGET)
                                       : (automatic ? AUTO_DISCHARGE_STOP : RESERVE);
      const uint32_t remaining = charging ? target - state_.stored : state_.stored - target;
      const uint8_t rate = charging ? power.charge : power.discharge;
      const uint64_t requested = uint64_t{rate} * elapsed;
      const uint32_t moved = requested < remaining ? static_cast<uint32_t>(requested) : remaining;
      if (charging) {
        state_.stored += moved;
        state_.h2v += moved;
      } else {
        state_.stored -= moved;
        state_.v2h += moved;
      }

      if (moved == remaining) {
        if (!automatic) {
          // A manual run also switches off its load at the completion boundary.
          householdUse = (uint64_t{moved} * power.demand + rate / 2) / rate;
        }
        autoDirection_ = Mode::Idle;
        const Reason limit = automatic ? (charging ? Reason::AutoChargeTarget : Reason::AutoDischargeLimit)
                                       : (charging ? Reason::TargetReached : Reason::ReserveReached);
        const Phase completed = charging ? Phase::H2vCompleted : Phase::V2hCompleted;
        enter(automatic ? Phase::AutoIdle : completed, now, limit);
      }
    }
    state_.consumed += householdUse;
  }

  if (state_.phase == Phase::Initializing && phaseAge(now) >= STARTUP_MESSAGE_MS) {
    enterReady(now);
  } else if (state_.phase == Phase::VehicleDeparted && phaseAge(now) >= DEPARTURE_MESSAGE_MS) {
    enter(afterDeparture_, now,
          afterDeparture_ == Phase::Stopped ? Reason::VehicleDeparted : Reason::None);
  }
  return previous != state_.phase;
}

void EnergySimulation::setPresence(bool present, uint32_t now) {
  if (state_.vehiclePresent == present) return;
  const Phase previous = state_.phase;
  state_.vehiclePresent = present;
  if (previous == Phase::Error) return;

  if (!present) {
    afterDeparture_ = running() || previous == Phase::Paused || previous == Phase::Stopped ||
                              previous == Phase::V2hCompleted || previous == Phase::H2vCompleted
                          ? Phase::Stopped : Phase::Ready;
    autoDirection_ = Mode::Idle;
    enter(Phase::VehicleDeparted, now, Reason::VehicleDeparted);
  } else if (previous == Phase::WaitingForVehicle) {
    runWhenPresent(now);
  } else if (previous == Phase::Initializing || previous == Phase::Ready || previous == Phase::Blocked ||
             previous == Phase::VehicleDeparted) {
    if (previous == Phase::VehicleDeparted && afterDeparture_ == Phase::Stopped) {
      enter(Phase::Stopped, now, Reason::VehicleDeparted);
      return;
    }
    enterReady(now);
  }
}

Reason EnergySimulation::selectScenario(Scenario scenario, uint32_t now) {
  if (scenario == Scenario::Unset) return Reason::InvalidParams;
  if (running() || state_.phase == Phase::Paused || state_.phase == Phase::Error) return Reason::InvalidState;
  state_.scenario = scenario;
  autoDirection_ = Mode::Idle;
  enterReady(now);
  return Reason::None;
}

Reason EnergySimulation::startBlock() const {
  if (!state_.initialized || state_.scenario == Scenario::Unset) return Reason::SetupRequired;
  if (state_.scenario == Scenario::H2v && state_.stored >= CHARGE_TARGET) return Reason::TargetReached;
  if (state_.scenario == Scenario::V2h) {
    if (state_.stored <= RESERVE) return Reason::ReserveReached;
    if (!fanEnabled_) return Reason::NoDemand;
  }
  return Reason::None;
}

void EnergySimulation::runWhenPresent(uint32_t now) {
  if (!state_.vehiclePresent) {
    enter(Phase::WaitingForVehicle, now, Reason::NotParked);
    return;
  }

  if (state_.scenario == Scenario::V2h) enter(Phase::V2hActive, now);
  else if (state_.scenario == Scenario::H2v) enter(Phase::H2vActive, now);
  else {
    if (autoDirection_ == Mode::Idle) {
      if (state_.stored <= AUTO_CHARGE_START) autoDirection_ = Mode::H2v;
      else if (state_.stored >= AUTO_DISCHARGE_START && fanEnabled_) autoDirection_ = Mode::V2h;
    }
    if (autoDirection_ == Mode::H2v) enter(Phase::H2vActive, now);
    else if (autoDirection_ == Mode::V2h) enter(Phase::V2hActive, now);
    else enter(Phase::AutoIdle, now, Reason::AutoIdle);
  }
}

Reason EnergySimulation::start(uint32_t now) {
  if (running() || state_.phase == Phase::Paused || state_.phase == Phase::Error) return Reason::InvalidState;
  const Reason blocked = startBlock();
  if (blocked != Reason::None) {
    enter(Phase::Blocked, now, blocked);
    return blocked;
  }
  autoDirection_ = Mode::Idle;
  runWhenPresent(now);
  return Reason::None;
}

Reason EnergySimulation::pause(uint32_t now) {
  if (!running()) return Reason::InvalidState;
  enter(Phase::Paused, now);
  return Reason::None;
}

Reason EnergySimulation::resume(uint32_t now) {
  if (state_.phase != Phase::Paused) return Reason::InvalidState;
  runWhenPresent(now);
  return Reason::None;
}

Reason EnergySimulation::stop(uint32_t now) {
  if (state_.phase == Phase::Error) return Reason::InvalidState;
  autoDirection_ = Mode::Idle;
  enter(Phase::Stopped, now);
  return Reason::None;
}

Reason EnergySimulation::reset(uint32_t now) {
  if (running() || state_.phase == Phase::Paused) return Reason::InvalidState;
  if (state_.scenario == Scenario::Unset) return Reason::SetupRequired;
  const uint8_t initialSoc = state_.scenario == Scenario::V2h ? 90 :
                             state_.scenario == Scenario::H2v ? 20 : 50;
  state_.stored = initialSoc * UNITS_PER_SOC_PERCENT;
  state_.h2v = state_.v2h = state_.consumed = 0;
  state_.initialized = true;
  autoDirection_ = Mode::Idle;
  enterReady(now);
  return Reason::None;
}

Reason EnergySimulation::setCharging(bool requested, uint32_t now) {
  if (state_.scenario == Scenario::Unset) {
    return requested ? Reason::SetupRequired : Reason::None;
  }
  if (state_.scenario != Scenario::H2v) return Reason::ScenarioConflict;
  if (requested) {
    if (state_.phase == Phase::H2vActive || state_.phase == Phase::WaitingForVehicle) return Reason::None;
    return start(now);
  }
  if (running() || state_.phase == Phase::Paused) return stop(now);
  if (state_.phase == Phase::Blocked) enterReady(now);
  return Reason::None;
}

}  // namespace HouseC
