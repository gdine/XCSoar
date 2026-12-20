// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "co/Task.hxx"

#include <chrono>
#include <vector>

struct GeoPoint;
class CurlGlobal;

/**
 * Client for ThermalInfoMap (https://thermalmap.info/api-doc.php)
 */
namespace TIM {

struct Thermal;
struct Hotspot;
struct HotspotRequest;

Co::Task<std::vector<Thermal>>
GetThermals(CurlGlobal &curl, std::chrono::hours max_age,
            GeoPoint location, unsigned radius);

/** Fetch Open-Meteo wind, then Thermalmap's filtered historical hotspots. */
Co::Task<std::vector<Hotspot>>
GetHotspots(CurlGlobal &curl, HotspotRequest request);

} // namespace TIM
