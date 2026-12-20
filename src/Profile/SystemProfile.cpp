// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "SystemProfile.hpp"
#include "DeviceConfig.hpp"
#include "Map.hpp"
#include "Keys.hpp"
#include "SystemSettings.hpp"
#include "Device/Features.hpp"
#include "RecentClimbs/Settings.hpp"
#include "LogFile.hpp"

#include <string>

static constexpr const char *OGN_HOST = "aprsc.duckdns.org";
static constexpr unsigned OGN_PORT = 14580;
static constexpr const char *FLY_RECEIVER_DEFAULTED =
  "FlyOGNReceiverDefaulted";

static bool
IsDeviceSlotUnused(const ProfileMap &map, unsigned index)
{
  const std::string number = index == 0 ? "" : std::to_string(index + 1);
  const std::string prefix = "Port" + number;
  const std::string speed = "Speed" + number + "Index";
  std::string device = "DeviceA";
  device.back() += index;

  for (const auto &[key, value] : map) {
    if (key == device || key == speed ||
        (key.starts_with(prefix) && key.size() > prefix.size() &&
         (key[prefix.size()] < '0' || key[prefix.size()] > '9')))
      return false;
  }

  return true;
}

void
Profile::ApplyFlyDefaults(ProfileMap &map)
{
  if (!map.Exists(ProfileKeys::OGNPushEnabled))
    map.Set(ProfileKeys::OGNPushEnabled, true);
  if (!map.Exists(ProfileKeys::OGNPushHost))
    map.Set(ProfileKeys::OGNPushHost, OGN_HOST);
  if (!map.Exists(ProfileKeys::OGNPushPort))
    map.Set(ProfileKeys::OGNPushPort, OGN_PORT);
  if (!map.Exists(ProfileKeys::RecentClimbsEnabled))
    map.Set(ProfileKeys::RecentClimbsEnabled, true);
  if (!map.Exists(ProfileKeys::RecentClimbsURL))
    map.Set(ProfileKeys::RecentClimbsURL, RecentClimbsSettings::DEFAULT_URL);

  bool have_receiver = false;
  for (unsigned i = 0; i < NUMDEV; ++i) {
    DeviceConfig config;
    config.Clear();
    GetDeviceConfig(map, i, config);
    if (config.port_type != DeviceConfig::PortType::OGN_APRS)
      continue;

    have_receiver = true;
    const std::string prefix =
      i == 0 ? "Port" : "Port" + std::to_string(i + 1);
    if (!map.Exists(prefix + "OGNAPRSHost"))
      map.Set(prefix + "OGNAPRSHost", OGN_HOST);
    if (!map.Exists(prefix + "OGNAPRSPort"))
      map.Set(prefix + "OGNAPRSPort", OGN_PORT);
  }

  if (map.Exists(FLY_RECEIVER_DEFAULTED))
    return;

  if (!have_receiver) {
    /* Preserve the built-in serial and internal GPS defaults. */
#ifdef HAVE_INTERNAL_GPS
    constexpr unsigned first_slot = 0;
#else
    constexpr unsigned first_slot = 1;
#endif
    for (unsigned i = first_slot; i < INTERNAL_DEVICE_SLOT; ++i) {
      if (!IsDeviceSlotUnused(map, i))
        continue;

      DeviceConfig config;
      config.Clear();
      config.port_type = DeviceConfig::PortType::OGN_APRS;
      config.ogn_aprs_host = OGN_HOST;
      config.ogn_aprs_port = OGN_PORT;
      SetDeviceConfig(map, i, config);
      have_receiver = true;
      break;
    }

    if (!have_receiver)
      LogString("No unused device slot for the default OGN traffic receiver");
  }

  map.Set(FLY_RECEIVER_DEFAULTED, true);
}

void
Profile::Load(const ProfileMap &map, SystemSettings &settings)
{
  for (unsigned i = 0; i < settings.devices.size(); ++i)
    GetDeviceConfig(map, i, settings.devices[i]);
}
