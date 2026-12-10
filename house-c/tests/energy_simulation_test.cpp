#include "../sketch/house_c_consumer/energy_simulation.h"

#include <assert.h>
#include <stdio.h>

using namespace HouseC;

void prepare(EnergySimulation &model, Scenario scenario, uint32_t now = 0) {
  model.begin(now);
  assert(model.selectScenario(scenario, now) == Reason::None);
  assert(model.reset(now) == Reason::None);
}

void checkPower(const EnergySimulation &model, uint8_t demand, uint8_t charge, uint8_t discharge) {
  const Power power = model.state().power(true);
  assert(power.demand == demand && power.charge == charge && power.discharge == discharge);
  assert(power.charge == 0 || power.discharge == 0);
  assert(power.discharge <= power.demand);
}

void checkManualRuns() {
  EnergySimulation v2h(true);
  prepare(v2h, Scenario::V2h);
  assert(v2h.state().stored == 90 * UNITS_PER_SOC_PERCENT);
  assert(v2h.start(0) == Reason::None);
  assert(v2h.state().phase == Phase::WaitingForVehicle);
  checkPower(v2h, 0, 0, 0);
  v2h.advance(1000);
  assert(v2h.state().v2h == 0);
  v2h.setPresence(true, 1000);
  checkPower(v2h, 8, 0, 8);
  v2h.advance(225999);
  assert(v2h.state().phase == Phase::V2hActive);
  v2h.advance(226013);
  assert(v2h.state().phase == Phase::V2hCompleted);
  assert(v2h.state().stored == 30 * UNITS_PER_SOC_PERCENT);
  assert(v2h.state().v2h == 30 * ENERGY_UNITS_PER_WH);
  assert(v2h.state().consumed == v2h.state().v2h && v2h.state().h2v == 0);
  checkPower(v2h, 0, 0, 0);

  EnergySimulation h2v(true);
  prepare(h2v, Scenario::H2v);
  h2v.setPresence(true, 0);
  assert(h2v.start(0) == Reason::None);
  checkPower(h2v, 8, 10, 0);
  h2v.advance(179999);
  assert(h2v.state().phase == Phase::H2vActive);
  h2v.advance(180013);
  assert(h2v.state().phase == Phase::H2vCompleted);
  assert(h2v.state().stored == 80 * UNITS_PER_SOC_PERCENT);
  assert(h2v.state().h2v == 30 * ENERGY_UNITS_PER_WH);
  assert(h2v.state().consumed == 24 * ENERGY_UNITS_PER_WH && h2v.state().v2h == 0);
  checkPower(h2v, 0, 0, 0);
}

void checkAutomaticRuns() {
  EnergySimulation mid(true);
  prepare(mid, Scenario::Automatic);
  mid.setPresence(true, 0);
  assert(mid.start(0) == Reason::None);
  assert(mid.state().phase == Phase::AutoIdle);
  checkPower(mid, 8, 0, 0);

  EnergySimulation low(true);
  prepare(low, Scenario::H2v);
  low.setPresence(true, 0);
  low.start(0);
  low.advance(60000);
  assert(low.state().stored == 40 * UNITS_PER_SOC_PERCENT);
  low.stop(60000);
  low.selectScenario(Scenario::Automatic, 60000);
  low.start(60000);
  checkPower(low, 8, 10, 0);
  low.advance(90000);
  low.pause(90000);
  const uint32_t storedWhilePaused = low.state().stored;
  const uint64_t useWhilePaused = low.state().consumed;
  low.advance(95000);
  assert(low.state().stored == storedWhilePaused && low.state().consumed == useWhilePaused);
  low.resume(95000);
  checkPower(low, 8, 10, 0);  // Resumes its latch inside the deadband.
  low.advance(125001);
  assert(low.state().stored == 60 * UNITS_PER_SOC_PERCENT);
  assert(low.state().phase == Phase::AutoIdle);
  assert(low.state().reason == Reason::AutoChargeTarget);
  low.advance(250000);
  assert(low.state().phase == Phase::AutoIdle && low.state().stored == 60 * UNITS_PER_SOC_PERCENT);

  EnergySimulation high(true);
  prepare(high, Scenario::V2h);
  high.setPresence(true, 0);
  high.start(0);
  high.advance(75000);
  assert(high.state().stored == 70 * UNITS_PER_SOC_PERCENT);
  high.stop(75000);
  high.selectScenario(Scenario::Automatic, 75000);
  high.start(75000);
  checkPower(high, 8, 0, 8);
  high.advance(131251);
  assert(high.state().stored == 55 * UNITS_PER_SOC_PERCENT);
  assert(high.state().phase == Phase::AutoIdle);
  assert(high.state().reason == Reason::AutoDischargeLimit);
  high.advance(250000);
  assert(high.state().stored == 55 * UNITS_PER_SOC_PERCENT);

  EnergySimulation noFan(false);
  prepare(noFan, Scenario::V2h);
  noFan.setPresence(true, 0);
  assert(noFan.start(0) == Reason::NoDemand);
  noFan.selectScenario(Scenario::Automatic, 0);
  noFan.start(0);
  assert(noFan.state().phase == Phase::AutoIdle && noFan.state().power(false).demand == 0);
}

void checkLifecycleAndOverrides() {
  EnergySimulation model(true);
  model.begin(0);
  assert(!model.state().initialized && !model.state().vehiclePresent);
  assert(model.start(0) == Reason::SetupRequired);
  assert(model.reset(0) == Reason::SetupRequired);
  model.selectScenario(Scenario::V2h, 0);
  model.reset(0);
  model.start(0);
  assert(model.pause(0) == Reason::None);
  assert(model.resume(0) == Reason::None && model.state().phase == Phase::WaitingForVehicle);
  model.setPresence(true, 0);
  assert(model.selectScenario(Scenario::H2v, 0) == Reason::InvalidState);
  assert(model.reset(0) == Reason::InvalidState);
  assert(model.setCharging(true, 0) == Reason::ScenarioConflict);
  assert(model.setCharging(false, 0) == Reason::ScenarioConflict);
  checkPower(model, 8, 0, 8);
  model.advance(2003);
  const SimulationState beforeDeparture = model.state();
  model.setPresence(false, 2003);
  checkPower(model, 0, 0, 0);
  assert(model.departureStoppedRun() && model.state().phase == Phase::VehicleDeparted);
  model.advance(5000);
  assert(model.state().phase == Phase::Stopped);
  assert(model.state().stored == beforeDeparture.stored && model.state().v2h == beforeDeparture.v2h);
  model.setPresence(true, 5000);
  assert(model.state().phase == Phase::Stopped);
  assert(model.resume(5000) == Reason::InvalidState);
  model.selectScenario(Scenario::H2v, 5000);
  assert(model.state().stored == beforeDeparture.stored && model.state().v2h == beforeDeparture.v2h);
  model.reset(5000);
  assert(model.state().stored == 20 * UNITS_PER_SOC_PERCENT);
  assert(model.state().h2v == 0 && model.state().v2h == 0 && model.state().consumed == 0);
  assert(model.setCharging(true, 5000) == Reason::None);
  assert(model.setCharging(false, 5000) == Reason::None);
  assert(model.state().phase == Phase::Stopped && model.state().scenario == Scenario::H2v);
}

void checkElapsedClockWrap() {
  EnergySimulation model(true);
  constexpr uint32_t start = UINT32_MAX - 999;
  prepare(model, Scenario::V2h, start);
  model.setPresence(true, start);
  model.start(start);
  model.advance(1000);
  assert(model.state().v2h == 8 * 2000U);
}

int main() {
  checkManualRuns();
  checkAutomaticRuns();
  checkLifecycleAndOverrides();
  checkElapsedClockWrap();
  puts("Energy simulation assertions passed.");
}
