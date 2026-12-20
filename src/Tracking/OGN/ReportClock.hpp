// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "NMEA/Info.hpp"
#include "time/PeriodClock.hpp"

namespace OGNTracking {

class ReportClock : private PeriodClock {
public:
  using PeriodClock::Reset;

  bool CheckUpdate(std::chrono::steady_clock::time_point now,
                   const NMEAInfo &basic, bool flying,
                   bool climbing = false) noexcept {
    if (!basic.time_available ||
        !basic.location_available || !basic.location.Check())
      return false;

    const auto interval = std::chrono::seconds{
      flying && climbing ? 1 : flying || basic.MovementDetected() ? 5 : 20};
    if (IsDefined() && !Check(now, interval))
      return false;

    Update(now);
    return true;
  }
};

} // namespace OGNTracking
