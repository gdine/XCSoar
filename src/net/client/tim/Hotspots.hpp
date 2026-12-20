// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "Geo/GeoPoint.hpp"
#include "time/BrokenDateTime.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct NMEAInfo;

namespace TIM {

inline constexpr double HOTSPOT_RADIUS = 100000;
inline constexpr unsigned MAX_HOTSPOTS = 10000;

/** Historical statistics, not a live thermal observation. */
struct Hotspot {
  enum class Occurrence { FEW, MEDIUM, MANY, HOTSPOT };

  GeoPoint location;
  double climb_rate;
  std::optional<double> rating, entry_height, climb_height, ground_height;
  std::optional<double> weight;
  std::optional<Occurrence> occurrence;
  std::optional<std::array<double, 12>> wind, months;
  std::optional<std::array<double, 24>> hours;
};

/** Hourly UTC forecasts covering now through two hours ahead. */
struct HotspotRequest {
  GeoPoint location;
  BrokenDateTime time;
  std::optional<Angle> wind_direction = std::nullopt;

  /** Recenter before the aircraft leaves the downloaded area. */
  bool ShouldRefresh(std::optional<GeoPoint> previous_centre,
                     std::chrono::steady_clock::duration elapsed,
                     bool last_failed) const noexcept;

  static std::optional<HotspotRequest>
  FromNMEA(const NMEAInfo &basic,
           std::optional<Angle> calculated_wind) noexcept;

  std::string WindURL() const;
  std::string HotspotURL(const std::array<unsigned, 3> &sectors) const;

  /** XCSoar wind sectors, or no value when an online forecast is needed. */
  std::optional<std::array<unsigned, 3>> WindSectors() const;
};

/** Parse Open-Meteo's wind_direction_120m for the three requested hours. */
std::array<unsigned, 3>
ParseHotspotWind(std::string_view body, BrokenDateTime start);

/** Validate the entire response before replacing the visible layer. */
std::vector<Hotspot>
ParseHotspots(std::string_view body, GeoPoint centre);

} // namespace TIM
