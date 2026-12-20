// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Glue.hpp"
#include "Settings.hpp"
#include "Update.hpp"
#include "Components.hpp"
#include "DataComponents.hpp"
#include "Engine/Waypoint/Waypoints.hpp"
#include "Terrain/RasterTerrain.hpp"
#include "Protection.hpp"
#include "Interface.hpp"
#include "LogFile.hpp"
#include "net/State.hpp"
#include "lib/curl/CoRequest.hxx"
#include "lib/curl/Easy.hxx"
#include "lib/curl/Global.hxx"
#include "lib/curl/Setup.hxx"
#include "co/InvokeTask.hxx"

#include <stdexcept>
#include <utility>

/**
 * Refuse files larger than this; a list of recent climbs is tiny.
 */
static constexpr curl_off_t MAX_FILE_SIZE = 1024 * 1024;

RecentClimbsGlue::RecentClimbsGlue(CurlGlobal &_curl, Source _source) noexcept
  :curl(_curl),
   source(_source),
   task(curl.GetEventLoop())
{
}

RecentClimbsSettings
RecentClimbsGlue::GetSettings() const
{
  const auto &settings = CommonInterface::GetComputerSettings();
  return source == Source::COLLABORATIVE
    ? settings.collaborative_flight.GetDisplaySettings()
    : settings.recent_climbs;
}

const char *
RecentClimbsGlue::GetLogName() const noexcept
{
  return source == Source::COLLABORATIVE
    ? "Collaborative climbs" : "Recent climbs";
}

RecentClimbsGlue::~RecentClimbsGlue() noexcept
{
  BeginShutdown();
}

void
RecentClimbsGlue::BeginShutdown() noexcept
{
  task.BeginShutdown();
  download_notify.ClearNotification();
}

void
RecentClimbsGlue::CancelDownload() noexcept
{
  task.Cancel();
  download_notify.ClearNotification();
  const std::lock_guard lock{mutex};
  pending_body.reset();
  pending_url.clear();
  pending_since.clear();
  pending_server_id.clear();
  pending_has_more = pending_reset = false;
}

void
RecentClimbsGlue::RemoveAll() noexcept
{
  downloaded.clear();
  since = RecentClimbs::INITIAL_SINCE;
  server_id.clear();
  active_max_age = 0;
  active_min_climb_rate = 0;
  next_expiry = std::chrono::system_clock::time_point::max();
  if (current.empty() || data_components == nullptr ||
      data_components->waypoints == nullptr) {
    current.clear();
    return;
  }

  RecentClimbs::UpdateResult result;
  {
    const ScopeSuspendAllThreads suspend;
    result = RecentClimbs::Update(*data_components->waypoints, current, {});
  }

  LogFmt("{}: removed {} waypoints", GetLogName(), result.removed);
  if (result.IsModified())
    TriggerMapUpdate();
}

void
RecentClimbsGlue::Refresh(const RecentClimbsSettings &settings) noexcept
{
  if (data_components == nullptr || data_components->waypoints == nullptr)
    return;

  active_max_age = RecentClimbsSettings::ClampMaxAge(settings.max_age);
  active_min_climb_rate =
    RecentClimbsSettings::ClampMinClimbRate(settings.min_climb_rate);
  auto selected = RecentClimbs::Select(downloaded,
                                      std::chrono::system_clock::now(),
                                      std::chrono::minutes{active_max_age},
                                      active_min_climb_rate);
  next_expiry = selected.next_expiry;
  if (selected.unknown_age > 0)
    LogFmt("{}: hiding {} entries with missing or invalid "
           "observation time", GetLogName(), selected.unknown_age);
  if (selected.unknown_rate > 0)
    LogFmt("{}: hiding {} entries with missing or invalid "
           "climb rate", GetLogName(), selected.unknown_rate);

  RecentClimbs::UpdateResult result;
  {
    const ScopeSuspendAllThreads suspend;
    result = RecentClimbs::Update(*data_components->waypoints, current,
                                  std::move(selected.climbs),
                                  data_components->terrain.get());
  }

  LogFmt("{}: {} added, {} removed, {} unchanged",
         GetLogName(), result.added, result.removed, result.kept);
  if (result.IsModified())
    TriggerMapUpdate();
}

void
RecentClimbsGlue::OnTimer(const RecentClimbsSettings &settings) noexcept
{
  if (task.IsShuttingDown())
    return;

  if (!settings.enabled || settings.url.empty()) {
    CancelDownload();
    active_url.clear();
    clock.Reset();
    RemoveAll();
    return;
  }

  if (settings.url != active_url) {
    /* new file: drop a download of the old one and fetch at once */
    CancelDownload();
    RemoveAll();
    active_url = settings.url;
    clock.Reset();
  }

  if (active_max_age !=
      RecentClimbsSettings::ClampMaxAge(settings.max_age) ||
      active_min_climb_rate !=
      RecentClimbsSettings::ClampMinClimbRate(settings.min_climb_rate) ||
      std::chrono::system_clock::now() >= next_expiry)
    Refresh(settings);

  if (GetNetState() == NetState::DISCONNECTED)
    return;

  if (task.IsRunning())
    return;

  if (!clock.CheckUpdate(RecentClimbsSettings::ClampInterval(settings.interval)))
    return;

  task.Start(Download(settings.url, since, server_id),
             BIND_THIS_METHOD(OnCompletion));
}

Co::InvokeTask
RecentClimbsGlue::Download(std::string configured_url,
                           std::string requested_since,
                           std::string previous_server_id)
{
  const bool incremental = source == Source::RECENT;
  bool reset = false;
  while (true) {
    const auto url = incremental
      ? RecentClimbs::MakeIncrementalUrl(configured_url, requested_since)
      : RecentClimbs::ResolveDownloadUrl(configured_url);

    CurlEasy easy{url.c_str()};
    Curl::Setup(easy);
    easy.SetFailOnError();
    easy.SetOption(CURLOPT_FOLLOWLOCATION, 1L);
    easy.SetOption(CURLOPT_MAXREDIRS, 5L);
    easy.SetOption(CURLOPT_MAXFILESIZE_LARGE, MAX_FILE_SIZE);
    easy.SetTimeout(60);

    auto response = co_await Curl::CoRequest(curl, std::move(easy));
    std::string next_since, next_server_id;
    bool has_more = false;
    if (incremental) {
      const auto cursor = response.headers.find("x-next-since");
      const auto identity = response.headers.find("x-server-id");
      const auto more = response.headers.find("x-has-more");
      if (response.status != 200 ||
          cursor == response.headers.end() || cursor->second.empty() ||
          cursor->second.size() > 128 ||
          identity == response.headers.end() || identity->second.empty() ||
          more == response.headers.end() ||
          (more->second != "true" && more->second != "false"))
        throw std::runtime_error("Invalid recent climbs API response headers");
      next_since = cursor->second;
      next_server_id = identity->second;
      has_more = more->second == "true";
      /* Validate escaping before committing the cursor for the next query. */
      RecentClimbs::MakeIncrementalUrl(configured_url, next_since);
      if (has_more && next_since == requested_since)
        throw std::runtime_error("Recent climbs API cursor did not advance");

      if (!previous_server_id.empty() &&
          next_server_id != previous_server_id) {
        if (reset)
          throw std::runtime_error("Recent climbs API server keeps changing");
        LogString("Recent climbs: server changed; restarting incremental sync");
        requested_since = RecentClimbs::INITIAL_SINCE;
        previous_server_id = next_server_id;
        reset = true;
        continue;
      }
    }

    {
      const std::lock_guard lock{mutex};
      pending_body = std::move(response.body);
      pending_url = std::move(configured_url);
      pending_since = std::move(next_since);
      pending_server_id = std::move(next_server_id);
      pending_has_more = has_more;
      pending_reset = reset;
    }
    break;
  }

  download_notify.SendNotification();
}

void
RecentClimbsGlue::OnCompletion(std::exception_ptr error) noexcept
{
  if (error) {
    LogFmt("{}: download failed", GetLogName());
    LogError(error);
  }
}

void
RecentClimbsGlue::OnDownloadNotification() noexcept
{
  std::optional<std::string> body;
  std::string url, next_since, next_server_id;
  bool has_more, reset;
  {
    const std::lock_guard lock{mutex};
    body = std::exchange(pending_body, std::nullopt);
    url = std::move(pending_url);
    next_since = std::move(pending_since);
    next_server_id = std::move(pending_server_id);
    has_more = pending_has_more;
    reset = pending_reset;
  }

  if (!body || task.IsShuttingDown())
    return;

  const auto settings = GetSettings();
  if (!settings.enabled || url != settings.url)
    /* settings changed while downloading */
    return;

  if (data_components == nullptr || data_components->waypoints == nullptr)
    return;

  std::vector<Waypoint> climbs;
  try {
    climbs = RecentClimbs::Parse(*body, source == Source::RECENT);
    if (source == Source::RECENT)
      climbs = reset
        ? RecentClimbs::Merge({}, std::move(climbs),
                              std::chrono::system_clock::now())
        : RecentClimbs::Merge(downloaded, std::move(climbs),
                              std::chrono::system_clock::now());
  } catch (...) {
    LogFmt("{}: invalid CUP file", GetLogName());
    LogError(std::current_exception());
    return;
  }

  downloaded = std::move(climbs);
  since = std::move(next_since);
  server_id = std::move(next_server_id);
  if (has_more)
    clock.Reset();
  Refresh(settings);
}
