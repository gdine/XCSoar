// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "net/AsyncTask.hpp"
#include "thread/Mutex.hxx"
#include "event/DeferEvent.hxx"
#include "time/PeriodClock.hpp"
#include "time/BrokenDateTime.hpp"
#include "Geo/GeoPoint.hpp"
#include "ui/event/Notify.hpp"

#include <optional>
#include <vector>

struct NMEAInfo;
struct DerivedInfo;
class CurlGlobal;

/**
 * Client for ThermalInfoMap (https://thermalmap.info/api-doc.php)
 */
namespace TIM {

struct Thermal;
struct Hotspot;
struct HotspotRequest;

class Glue {
public:
  enum class Source { LIVE, HOTSPOTS };

private:
  CurlGlobal &curl;
  const Source source;

  PeriodClock clock;

  mutable Mutex mutex;

  std::vector<Thermal> thermals;
  std::vector<Hotspot> hotspots;
  std::optional<GeoPoint> hotspot_centre;
  BrokenDateTime valid_until = BrokenDateTime::Invalid();
  std::chrono::steady_clock::time_point expires{};
  bool update_failed = false;

  Net::AsyncTask task;
  UI::Notify notify{[this]{ OnNotification(); }};

public:
  explicit Glue(CurlGlobal &_curl, Source _source = Source::LIVE) noexcept;
  ~Glue() noexcept;

  void BeginShutdown() noexcept;

  auto Lock() const noexcept {
    return std::lock_guard{mutex};
  }

  /**
   * Must lock the #mutex while accessing the returned reference.
   */
  const auto &Get() const noexcept {
    return thermals;
  }

  /** Must hold Lock() while accessing the returned reference. */
  const auto &GetHotspots() const noexcept {
    return hotspots;
  }

  void OnTimer(const NMEAInfo &basic, const DerivedInfo &calculated,
               bool enabled = true) noexcept;

private:
  Co::InvokeTask Start(HotspotRequest request);
  void OnCompletion(std::exception_ptr error) noexcept;
  void OnNotification() noexcept;
};

} // namespace TIM
