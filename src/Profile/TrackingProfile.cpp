// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "TrackingProfile.hpp"
#include "Map.hpp"
#include "Keys.hpp"
#include "Tracking/TrackingSettings.hpp"
#include "util/NumberParser.hxx"
#include "FLARM/Id.hpp"

#include <cstdio>
#include <random>

#ifdef HAVE_TRACKING

namespace Profile {
static void Load(const ProfileMap &map, CloudSettings &settings) {
  bool bvalue;
  settings.enabled = map.Get(ProfileKeys::CloudEnabled, bvalue)
    ? (bvalue ? TriState::TRUE : TriState::FALSE)
    : TriState::UNKNOWN;

  map.Get(ProfileKeys::CloudShowTraffic, settings.show_traffic);
  map.Get(ProfileKeys::CloudShowThermals, settings.show_thermals);
  map.Get(ProfileKeys::CloudRoaming, settings.roaming);

  if (!map.Get(ProfileKeys::CloudHost, settings.host) ||
      settings.host.empty())
    settings.host = CloudSettings::DEFAULT_HOST;

  unsigned port = 0;
  if (!map.Get(ProfileKeys::CloudPort, port) ||
      port == 0 || port > 65535u)
    settings.port = CloudSettings::DEFAULT_PORT;
  else
    settings.port = port;

  const char *key = map.Get(ProfileKeys::CloudKey);
  if (key != nullptr)
    ParseIntegerTo(key, settings.key, 16);

  settings.own_flarm_ids =
    CloudSettings::ParseOwnFlarmIds(map.Get(ProfileKeys::CloudOwnFlarmId));
}

static void Load(const ProfileMap &map,
                 SkyLinesTracking::Settings &settings) {
  map.Get(ProfileKeys::SkyLinesTrackingEnabled, settings.enabled);
  map.Get(ProfileKeys::SkyLinesRoaming, settings.roaming);
  map.Get(ProfileKeys::SkyLinesTrackingInterval, settings.interval);
  map.Get(ProfileKeys::SkyLinesTrafficEnabled, settings.traffic_enabled);
  map.Get(ProfileKeys::SkyLinesNearTrafficEnabled, settings.near_traffic_enabled);

  const char *key = map.Get(ProfileKeys::SkyLinesTrackingKey);
  if (key != nullptr)
    ParseIntegerTo(key, settings.key, 16);
}

static void Load(const ProfileMap &map,
                 LiveTrack24::Settings &settings) {
  map.Get(ProfileKeys::LiveTrack24Enabled, settings.enabled);

  if (!map.Get(ProfileKeys::LiveTrack24Server, settings.server))
    settings.server = "www.livetrack24.com";
  else if (StringIsEqual(settings.server, "livexc.dhv1.de")) {
    // DHV tracking server moved to new host (#3208)
    settings.server = "livexc.dhv.de";
  }

  map.Get(ProfileKeys::LiveTrack24Username, settings.username);
  map.Get(ProfileKeys::LiveTrack24Password, settings.password);

  map.Get(ProfileKeys::LiveTrack24TrackingInterval, settings.interval);
  map.GetEnum(ProfileKeys::LiveTrack24TrackingVehicleType, settings.vehicleType);
  map.Get(ProfileKeys::LiveTrack24TrackingVehicleName, settings.vehicle_name);
}

static void Load(const ProfileMap &map,
                 OGNTracking::Settings &settings) {
  map.Get(ProfileKeys::OGNPushEnabled, settings.enabled);

  if (!map.Get(ProfileKeys::OGNPushHost, settings.host) || settings.host.empty())
    settings.host = OGNTracking::Settings::DEFAULT_HOST;

  unsigned port = 0;
  if (!map.Get(ProfileKeys::OGNPushPort, port) || port == 0 || port > 65535u)
    settings.port = OGNTracking::Settings::DEFAULT_PORT;
  else
    settings.port = port;

  map.Get(ProfileKeys::OGNPushLogin, settings.login);

  if (const char *flarm = map.Get(ProfileKeys::OGNPushFlarmId);
      flarm != nullptr && *flarm != '\0')
    settings.flarm_id = FlarmId::Parse(flarm, nullptr);
}
}

bool
Profile::EnsureCondorOGNIdentity(ProfileMap &map)
{
  const char *flarm_text = map.Get(ProfileKeys::OGNPushFlarmId);
  const char *login = map.Get(ProfileKeys::OGNPushLogin);
  const bool missing_flarm = flarm_text == nullptr || *flarm_text == '\0';
  const bool missing_login = login == nullptr || *login == '\0';
  if (!missing_flarm && !missing_login)
    return false;

  unsigned id = 0;
  if (!missing_flarm) {
    char *end;
    const FlarmId flarm_id = FlarmId::Parse(flarm_text, &end);
    if (end != flarm_text && *end == '\0' &&
        flarm_id.IsDefined() && flarm_id.Value() <= 0xffffffu)
      id = flarm_id.Value();
  }

  if (id == 0) {
    std::random_device random;
    id = std::uniform_int_distribution<unsigned>{1, 0xffffffu}(random);
  }

  if (missing_flarm) {
    char buffer[7];
    std::snprintf(buffer, sizeof(buffer), "%06X", id);
    map.Set(ProfileKeys::OGNPushFlarmId, buffer);
  }

  if (missing_login) {
    char buffer[10];
    std::snprintf(buffer, sizeof(buffer), "OGN%06X", id);
    map.Set(ProfileKeys::OGNPushLogin, buffer);
  }

  return true;
}

void
Profile::Load(const ProfileMap &map, TrackingSettings &settings)
{
  Load(map, settings.skylines);
  Load(map, settings.cloud);
  Load(map, settings.livetrack24);
  Load(map, settings.ogn);
}

#endif /* HAVE_TRACKING */
