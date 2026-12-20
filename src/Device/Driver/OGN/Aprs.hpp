// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "FLARM/Traffic.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace OGN {

/**
 * One aircraft position received from the OGN APRS-IS network.
 */
struct AprsReport {
  /** 24 bit device address */
  uint32_t address;

  /** Seconds of the UTC day of the beacon, if known */
  std::optional<unsigned> beacon_time;

  /** The report was relayed from SafeSky (tocall "OGNSKY") */
  bool safesky_relay;

  /**
   * The decoded target with absolute location and GPS altitude (MSL).
   * #FlarmTraffic::valid is not set.
   */
  FlarmTraffic traffic;
};

/**
 * Parse one OGN APRS aircraft position line.  Returns std::nullopt for
 * server comments, receiver beacons, aircraft which requested no
 * tracking and malformed lines.
 */
[[gnu::pure]]
std::optional<AprsReport>
ParseAprsPosition(std::string_view line) noexcept;

/**
 * Was #beacon sent before #reference?  Several receivers relay the
 * same beacon, sometimes late.  Times are seconds of the UTC day;
 * midnight wrap-around is handled.
 */
[[gnu::const]]
bool
IsOlderBeacon(unsigned beacon, unsigned reference) noexcept;

/**
 * Maximum length of an APRS-IS login callsign including the SSID.
 */
static constexpr std::size_t MAX_CALLSIGN_LENGTH = 9;

/**
 * Build a nine-character APRS-IS login callsign from #random:
 * "XCS", four decimal digits, "-", and an SSID from 0 to 9.
 * The aircraft registration is not used.
 */
std::string
MakeAprsCallsign(unsigned random);

/**
 * Build the APRS-IS range filter ("r/LAT/LON/RADIUS").
 */
std::string
MakeAprsRangeFilter(double latitude, double longitude, unsigned radius_km);

} // namespace OGN
