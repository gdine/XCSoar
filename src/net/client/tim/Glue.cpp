// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Glue.hpp"
#include "Client.hpp"
#include "Thermal.hpp"
#include "Hotspots.hpp"
#include "NMEA/Info.hpp"
#include "NMEA/Derived.hpp"
#include "lib/curl/Global.hxx"
#include "LogFile.hpp"
#include "net/State.hpp"
#include "Protection.hpp"
#include "Language/Language.hpp"
#include "Message.hpp"

namespace TIM {

Glue::Glue(CurlGlobal &_curl, Source _source) noexcept
  :curl(_curl),
   source(_source),
   task(curl.GetEventLoop())
{
}

Glue::~Glue() noexcept
{
  BeginShutdown();
}

void
Glue::BeginShutdown() noexcept
{
  task.BeginShutdown();
  notify.ClearNotification();
}

void
Glue::OnTimer(const NMEAInfo &basic, const DerivedInfo &calculated,
               bool enabled) noexcept
{
  if (task.IsShuttingDown())
    return;

  if (!enabled) {
    task.Cancel();
    notify.ClearNotification();
    clock.Reset();
    bool removed;
    {
      const auto lock = Lock();
      removed = !thermals.empty() || !hotspots.empty();
      thermals.clear();
      hotspots.clear();
      hotspot_centre.reset();
      valid_until = BrokenDateTime::Invalid();
      update_failed = false;
    }
    if (removed)
      TriggerMapUpdate();
    return;
  }

  const auto time = basic.date_time_utc;
  if (source == Source::HOTSPOTS) {
    bool removed = false;
    {
      const auto lock = Lock();
      if (std::chrono::steady_clock::now() >= expires ||
          (valid_until.IsPlausible() && time.IsPlausible() &&
           !(time < valid_until))) {
        removed = !hotspots.empty();
        hotspots.clear();
      }
    }
    if (removed)
      TriggerMapUpdate();
  }

  if (!basic.location_available ||
      (source == Source::LIVE && !basic.gps.real))
    return;

  HotspotRequest request{basic.location, time};
  if (source == Source::HOTSPOTS) {
    const auto wind = calculated.wind_available
      ? std::optional{calculated.wind.bearing} : std::nullopt;
    const auto selected = HotspotRequest::FromNMEA(basic, wind);
    if (!selected)
      return;
    request = *selected;
  }

  if (GetNetState() == NetState::DISCONNECTED)
    /* no link; do not start ThermalInfoMap request (see SkyLines Glue) */
    return;

  if (task.IsRunning())
    /* still running */
    return;

  if (source == Source::HOTSPOTS) {
    const auto lock = Lock();
    if (!request.ShouldRefresh(hotspot_centre, clock.Elapsed(), update_failed))
      return;
  } else if (clock.IsDefined() && !clock.Check(std::chrono::minutes{1}))
    return;

  clock.Update();

  // TODO for some privacy, don't transmit exact location
  task.Start(Start(request), BIND_THIS_METHOD(OnCompletion));
}

Co::InvokeTask
Glue::Start(HotspotRequest request)
{
  const auto started = std::chrono::steady_clock::now();
  if (source == Source::HOTSPOTS)
    LogFmt("Hotspots: requesting month {}, UTC hour {}, using {} wind",
           request.time.month, request.time.hour,
           request.wind_direction ? "XCSoar" : "Open-Meteo");

  if (source == Source::HOTSPOTS) {
    auto downloaded = co_await TIM::GetHotspots(curl, request);
    LogFmt("Downloaded {} hotspots from ThermalInfoMap", downloaded.size());
    const auto lock = Lock();
    hotspots = std::move(downloaded);
    hotspot_centre = request.location;
    valid_until = request.time + std::chrono::hours{2};
    expires = started + std::chrono::hours{2};
  } else {
    auto downloaded = co_await GetThermals(curl, std::chrono::hours(1),
                                          request.location, 20);
    LogDebug("Downloaded {} thermals from ThermalInfoMap", downloaded.size());
    const auto lock = Lock();
    thermals = std::move(downloaded);
  }
}

void
Glue::OnCompletion(std::exception_ptr error) noexcept
{
  if (error)
    LogError(error, source == Source::HOTSPOTS
             ? "Hotspots request failed" : "ThermalInfoMap request failed");

  if (source == Source::HOTSPOTS) {
    {
      const auto lock = Lock();
      update_failed = error != nullptr;
    }
    notify.SendNotification();
  }
}

void
Glue::OnNotification() noexcept
{
  bool failed;
  {
    const auto lock = Lock();
    failed = update_failed;
  }
  if (failed)
    Message::AddMessage(_("Hotspots: update failed"));
  TriggerMapUpdate();
}

} // namespace TIM
