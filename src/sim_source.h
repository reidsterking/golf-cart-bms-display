// Simulated battery data, used until the Bluetooth decoder exists and for
// design review. Replace by a real data source without touching the UI.
#pragma once
#include "model.h"

// Fixed presets for screenshots: 0 driving, 1 charging near full,
// 2 low and hot, 3 battery 2 sends nothing, 4 the real build today
// (module linked, no decoder yet), 5 module not found, 6 charging at one third,
// 7 parked and idle.
void sim_scenario(Snapshot &s, int id);

// Continuously changing demo data for running on the device.
void sim_step(Snapshot &s, uint32_t nowMs);
