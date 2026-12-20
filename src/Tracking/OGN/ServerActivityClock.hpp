// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace OGNTracking {

class ServerActivityClock {
  using Clock = std::chrono::steady_clock;

  std::optional<Clock::time_point> deadline;

public:
  static constexpr auto TIMEOUT = std::chrono::seconds{60};

  void Reset() noexcept {
    deadline.reset();
  }

  void Received(Clock::time_point now) noexcept {
    deadline = now + TIMEOUT;
  }

  Clock::duration Remaining(Clock::time_point now) const noexcept {
    return deadline
      ? std::max(*deadline - now, Clock::duration::zero())
      : Clock::duration::max();
  }
};

} // namespace OGNTracking
