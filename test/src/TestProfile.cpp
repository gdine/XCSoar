// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Profile/Profile.hpp"
#include "Profile/Keys.hpp"
#include "Profile/Current.hpp"
#include "Profile/File.hpp"
#include "Profile/PageProfile.hpp"
#include "PageSettings.hpp"
#include "Profile/Map.hpp"
#include "Profile/WeatherProfile.hpp"
#include "Profile/InfoBoxConfig.hpp"
#include "Profile/DeviceConfig.hpp"
#include "Profile/SystemProfile.hpp"
#include "Profile/TrackingProfile.hpp"
#include "Device/Config.hpp"
#include "InfoBoxes/InfoBoxSettings.hpp"
#include "Weather/Settings.hpp"
#include "io/FileLineReader.hpp"
#include "system/FileUtil.hpp"
#include "system/Path.hpp"
#include "TestUtil.hpp"
#include "util/StringAPI.hxx"
#include "util/StaticString.hxx"
#include "util/PrintException.hxx"

#include <stdlib.h>

static void
TestMap()
{
  Profile::Clear();

  {
    int value;
    ok1(!Profile::Exists("key1"));
    ok1(!Profile::Get("key1", value));
    Profile::Set("key1", 4);
    ok1(Profile::Exists("key1"));
    ok1(Profile::Get("key1", value));
    ok1(value == 4);
  }

  {
    short value;
    ok1(!Profile::Get("key2", value));
    Profile::Set("key2", 123);
    ok1(Profile::Get("key2", value));
    ok1(value == 123);
  }

  {
    unsigned value;
    ok1(!Profile::Get("key3", value));
    Profile::Set("key3", -42);
    ok1(Profile::Get("key3", value));
    ok1(value == -42u);
  }

  {
    bool value;
    ok1(!Profile::Get("key4", value));
    Profile::Set("key4", true);
    ok1(Profile::Get("key4", value));
    ok1(value);
    Profile::Set("key4", false);
    ok1(Profile::Get("key4", value));
    ok1(!value);
  }

  {
    double value;
    ok1(!Profile::Get("key5", value));
    Profile::Set("key5", 1.337);
    ok1(Profile::Get("key5", value));
    ok1(equals(value, 1.337));
  }
}

static void
TestWriter()
{
  Profile::Clear();
  Profile::Set("key1", 4);
  Profile::Set("key2", "value2");

  Profile::SaveFile(Path("output/TestProfileWriter.prf"));

  FileLineReaderA reader(Path("output/TestProfileWriter.prf"));

  unsigned count = 0;
  bool found1 = false, found2 = false;

  char *line;
  while ((line = reader.ReadLine()) != NULL) {
    if (StringIsEqual(line, "key1=\"4\""))
      found1 = true;
    if (StringIsEqual(line, "key2=\"value2\""))
      found2 = true;

    count++;
  }

  ok1(count == 2);
  ok1(found1);
  ok1(found2);
}

static void
TestReader()
{
  Profile::Clear();
  Profile::LoadFile(Path("test/data/TestProfileReader.prf"));

  {
    int value;
    ok1(Profile::Exists("key1"));
    ok1(Profile::Get("key1", value));
    ok1(value == 1);
  }

  {
    StaticString<32> value;
    ok1(Profile::Exists("key2"));
    ok1(Profile::Get("key2", value));
    ok1(value == "value");
  }

  {
    int value;
    ok1(Profile::Exists("key3"));
    ok1(Profile::Get("key3", value));
    ok1(value == 5);
  }
}

static void
TestMigration()
{
  Profile::Clear();
  Profile::LoadFile(Path("test/data/TestProfileMigration.prf"));

  /* verify old keys are not present (they are consumed by migration) */
  ok1(!Profile::Exists("WPFile"));
  ok1(!Profile::Exists("AdditionalWPFile"));
  ok1(!Profile::Exists("AirspaceFile"));
  ok1(!Profile::Exists("AdditionalAirspaceFile"));
  ok1(!Profile::Exists("WatchedWPFile"));

  /* verify migrated waypoint list has primary file first */
  {
    StaticString<256> value;
    ok1(Profile::Get(ProfileKeys::WaypointFileList, value));
    ok1(value == "/path/to/main_waypoints.cup|/path/to/extra_waypoints.cup");
  }

  /* verify migrated airspace list has primary file first */
  {
    StaticString<256> value;
    ok1(Profile::Get(ProfileKeys::AirspaceFileList, value));
    ok1(value == "/path/to/main_airspace.txt|/path/to/extra_airspace.txt");
  }

  /* verify migrated watched waypoint list */
  {
    StaticString<256> value;
    ok1(Profile::Get(ProfileKeys::WatchedWaypointFileList, value));
    ok1(value == "/path/to/watched.cup");
  }

  /* verify non-migrated keys are preserved */
  {
    int value;
    ok1(Profile::Get(ProfileKeys::HomeWaypoint, value));
    ok1(value == 500);
  }
}

static void
TestWeatherPageCursorRoundTrip()
{
  PageSettings settings;
  settings.SetDefaults();

  auto &edl = settings.pages[0];
  edl.overlay = PageLayout::Overlay::EDL;
  edl.edl_time = 500000;
  edl.edl_isobar = 70000;
  edl.Normalise();

  auto &xctherm = settings.pages[1];
  xctherm.overlay = PageLayout::Overlay::XCTHERM;
  xctherm.xctherm_layer = 3;
  xctherm.xctherm_time = 15;
  xctherm.Normalise();

  settings.n_pages = 3;
  auto &skysight = settings.pages[2];
  skysight = PageLayout::Default();
  skysight.overlay = PageLayout::Overlay::SKYSIGHT;
  skysight.skysight_overlay = "wind_925";
  skysight.skysight_time = 1785542400;
  skysight.Normalise();

  Profile::Clear();
  Profile::Save(Profile::map, settings);

  PageSettings loaded;
  loaded.SetDefaults();
  Profile::Load(Profile::map, loaded);

  ok1(loaded.pages[0].edl_time == edl.edl_time);
  ok1(loaded.pages[0].edl_isobar == edl.edl_isobar);
  ok1(loaded.pages[1].xctherm_layer == xctherm.xctherm_layer);
  ok1(loaded.pages[1].xctherm_time == xctherm.xctherm_time);
  ok1(loaded.pages[2].skysight_overlay == skysight.skysight_overlay);
  ok1(loaded.pages[2].skysight_time == skysight.skysight_time);
}

static constexpr Path kLifecyclePath{"output/TestProfileLifecycle.prf"};
static constexpr Path kMissingPath{"output/TestProfileLifecycleMissing.prf"};

static bool
FileContains(Path path, const char *needle) noexcept
{
  char buffer[4096];
  if (!File::ReadString(path, buffer, sizeof(buffer)))
    return false;
  return StringFind(buffer, needle) != nullptr;
}

static void
WriteSampleProfile(Path path)
{
  Profile::Clear();
  Profile::Set("keep", "me");
  Profile::SaveFile(path);
}

/**
 * -profile= then Save() before Load() must not wipe the file (#3190).
 */
static void
TestSaveBeforeLoad()
{
  WriteSampleProfile(kLifecyclePath);
  Profile::Clear();
  Profile::SetFiles(kLifecyclePath);

  ok1(!Profile::IsModified());

  /* even a dirty map that never came from the file must not replace
     it */
  Profile::Set("wipe", "yes");
  ok1(Profile::IsModified());
  Profile::Save();

  ok1(File::Exists(kLifecyclePath));
  ok1(FileContains(kLifecyclePath, "keep=\"me\""));
  ok1(!FileContains(kLifecyclePath, "wipe"));
}

static void
TestLoadThenSave()
{
  WriteSampleProfile(kLifecyclePath);
  Profile::Clear();
  Profile::SetFiles(kLifecyclePath);
  Profile::Load();

  ok1(!Profile::IsModified());
  ok1(Profile::Exists("keep"));

  Profile::Set("extra", "1");
  ok1(Profile::IsModified());
  Profile::Save();

  Profile::Clear();
  Profile::LoadFile(kLifecyclePath);
  ok1(Profile::Exists("keep"));
  ok1(Profile::Exists("extra"));
}

/**
 * A missing file still counts as loaded (first run).  Save() before
 * Load() must not create it; Save() after Load() and a real change
 * may.
 */
static void
TestFailedLoadThenSave()
{
  File::Delete(kMissingPath);
  Profile::Clear();
  Profile::SetFiles(kMissingPath);

  Profile::Save();
  ok1(!File::Exists(kMissingPath));

  Profile::Load();
  Profile::Save();
  ok1(!File::Exists(kMissingPath));

  Profile::Set("new", "1");
  Profile::Save();
  ok1(File::Exists(kMissingPath));

  Profile::Clear();
  Profile::LoadFile(kMissingPath);
  ok1(Profile::Exists("new"));

  File::Delete(kMissingPath);
  File::Delete(kLifecyclePath);
}

#ifdef HAVE_HTTP

static void
TestHotspotsProfile()
{
  ProfileMap map;
  WeatherSettings settings;
  settings.SetDefaults();
  map.Set(ProfileKeys::EnableHotspots, true);
  Profile::Load(map, settings);
  ok1(settings.enable_hotspots);
  map.Set(ProfileKeys::EnableHotspots, false);
  Profile::Load(map, settings);
  ok1(!settings.enable_hotspots);
}

static void
TestSkySightProfileCompatibility()
{
  {
    ProfileMap map;
    WeatherSettings settings;
    settings.SetDefaults();
    ok1(settings.skysight.auto_update);

    map.Set(ProfileKeys::SkySightAutoUpdate, false);
    Profile::Load(map, settings);
    ok1(!settings.skysight.auto_update);
  }

  {
    ProfileMap map;
    map.Set(ProfileKeys::LegacySkySightEmail, "legacy@example.com");
    map.Set(ProfileKeys::LegacySkySightPassword, "legacy-password");
    map.Set(ProfileKeys::LegacySkySightRegion, "EUROPE");

    WeatherSettings settings{};
    Profile::Load(map, settings);
    ok1(settings.skysight.email == "legacy@example.com");
    ok1(settings.skysight.password == "legacy-password");
    ok1(settings.skysight.region == "EUROPE");
  }

  {
    ProfileMap map;
    map.Set(ProfileKeys::LegacySkySightEmail, "legacy@example.com");
    map.Set(ProfileKeys::LegacySkySightPassword, "legacy-password");
    map.Set(ProfileKeys::LegacySkySightRegion, "EUROPE");
    map.Set(ProfileKeys::SkySightEmail, "canonical@example.com");
    map.Set(ProfileKeys::SkySightPassword, "canonical-password");
    map.Set(ProfileKeys::SkySightRegion, "NZ");

    WeatherSettings settings{};
    Profile::Load(map, settings);
    ok1(settings.skysight.email == "canonical@example.com");
    ok1(settings.skysight.password == "canonical-password");
    ok1(settings.skysight.region == "NZ");
  }
}

#endif

static void
TestInfoBoxCustomText()
{
  /* a quotation mark or a line break cannot be stored; other
     characters, including '|', can */
  {
    InfoBoxCustomText text{};

    ok1(InfoBoxCustomText::AssignLine(text.title, "a|b\"c\n"));
    ok1(text.title == "a|bc");

    /* the same text again is not a modification */
    ok1(!InfoBoxCustomText::AssignLine(text.title, "a|bc"));

    /* a null string clears the line, like an empty one */
    ok1(InfoBoxCustomText::AssignLine(text.title, nullptr));
    ok1(text.title.empty());
  }

  /* each line is its own profile value */
  {
    ProfileMap map;

    InfoBoxSettings::Panel panel;
    panel.Clear();
    panel.contents[0] = InfoBoxFactory::e_CustomText;
    panel.text[0].title = "Page";
    panel.text[0].value = "Cruise";
    panel.text[0].comment = "one more thing";

    Profile::Save(map, panel, 7);

    ok1(map.Get("InfoBoxPanel7Title0") != nullptr &&
        StringIsEqual(map.Get("InfoBoxPanel7Title0"), "Page"));
    ok1(map.Get("InfoBoxPanel7Value0") != nullptr &&
        StringIsEqual(map.Get("InfoBoxPanel7Value0"), "Cruise"));
    ok1(map.Get("InfoBoxPanel7Comment0") != nullptr &&
        StringIsEqual(map.Get("InfoBoxPanel7Comment0"), "one more thing"));

    /* a slot without text does not add a value */
    ok1(map.Get("InfoBoxPanel7Title1") == nullptr);

    InfoBoxSettings settings;
    settings.SetDefaults();
    Profile::Load(map, settings);

    ok1(settings.panels[7].text[0].title == "Page");
    ok1(settings.panels[7].text[0].value == "Cruise");
    ok1(settings.panels[7].text[0].comment == "one more thing");
  }

  /* a missing line stays empty */
  {
    ProfileMap map;
    map.Set("InfoBoxPanel7Title0", "only a title");

    InfoBoxSettings settings;
    settings.SetDefaults();
    Profile::Load(map, settings);

    ok1(settings.panels[7].text[0].title == "only a title");
    ok1(settings.panels[7].text[0].value.empty());
    ok1(settings.panels[7].text[0].comment.empty());
  }
}

static void
TestOgnAprsEndpointProfile()
{
  ProfileMap map;

  DeviceConfig config{};
  config.Clear();
  config.port_type = DeviceConfig::PortType::OGN_APRS;
  config.ogn_aprs_host = "aprs.example.net";
  config.ogn_aprs_port = 14590;
  Profile::SetDeviceConfig(map, 0, config);

  ok1(StringIsEqual(map.Get("PortOGNAPRSHost"), "aprs.example.net"));
  unsigned port;
  ok1(map.Get("PortOGNAPRSPort", port) && port == 14590);

  DeviceConfig loaded{};
  loaded.Clear();
  Profile::GetDeviceConfig(map, 0, loaded);
  ok1(StringIsEqual(loaded.ogn_aprs_host.c_str(), "aprs.example.net"));
  ok1(loaded.ogn_aprs_port == 14590);
  char label[128];
  ok1(StringIsEqual(loaded.GetPortName(label, sizeof(label)),
                    "OGN aprs.example.net:14590"));

  ProfileMap legacy_map;
  DeviceConfig legacy{};
  legacy.Clear();
  legacy.ogn_aprs_host = "stale.example.net";
  legacy.ogn_aprs_port = 12345;
  legacy_map.Set("PortTCPPort", 4353u);
  Profile::GetDeviceConfig(legacy_map, 0, legacy);
  ok1(legacy.ogn_aprs_host == "aprs.glidernet.org");
  ok1(legacy.ogn_aprs_port == 14580);

  legacy_map.Set("PortOGNAPRSHost", "");
  Profile::GetDeviceConfig(legacy_map, 0, legacy);
  ok1(legacy.ogn_aprs_host == "aprs.glidernet.org");
}

static void
TestFlyDefaults()
{
  ProfileMap map;
  Profile::ApplyFlyDefaults(map);
  bool enabled = false;
  unsigned port = 0;
  ok1(map.Get(ProfileKeys::OGNPushEnabled, enabled) && enabled);
  ok1(StringIsEqual(map.Get(ProfileKeys::OGNPushHost), "aprsc.duckdns.org"));
  ok1(map.Get(ProfileKeys::OGNPushPort, port) && port == 14580);
  ok1(map.Get(ProfileKeys::RecentClimbsEnabled, enabled) && enabled);
  ok1(StringIsEqual(map.Get(ProfileKeys::RecentClimbsURL),
                    "https://recentclimbs.duckdns.org/api/climbs.cup"));
  DeviceConfig receiver;
  receiver.Clear();
  Profile::GetDeviceConfig(map, 1, receiver);
  ok1(receiver.port_type == DeviceConfig::PortType::OGN_APRS);
  ok1(receiver.ogn_aprs_host == "aprsc.duckdns.org");
  ok1(receiver.ogn_aprs_port == 14580);
  ok1(!map.Exists("PortType"));

  const Path path{"output/TestFlyDefaults.prf"};
  Profile::SaveFile(map, path);
  ProfileMap reloaded;
  Profile::LoadFile(reloaded, path);
  ok1(reloaded.Get(ProfileKeys::OGNPushEnabled, enabled) && enabled);
  ok1(StringIsEqual(reloaded.Get("Port2Type"), "ogn_aprs"));
  ok1(reloaded.Exists("FlyOGNReceiverDefaulted"));
  File::Delete(path);

  map.Set(ProfileKeys::OGNPushEnabled, false);
  map.Set(ProfileKeys::OGNPushHost, "custom.example");
  map.Set(ProfileKeys::OGNPushPort, 1234u);
  map.Set(ProfileKeys::RecentClimbsEnabled, false);
  map.Set(ProfileKeys::RecentClimbsURL, "https://example.org/climbs.cup");
  receiver.port_type = DeviceConfig::PortType::DISABLED;
  Profile::SetDeviceConfig(map, 1, receiver);
  Profile::ApplyFlyDefaults(map);
  ok1(map.Get(ProfileKeys::OGNPushEnabled, enabled) && !enabled);
  ok1(StringIsEqual(map.Get(ProfileKeys::OGNPushHost), "custom.example"));
  ok1(map.Get(ProfileKeys::OGNPushPort, port) && port == 1234);
  ok1(map.Get(ProfileKeys::RecentClimbsEnabled, enabled) && !enabled);
  ok1(StringIsEqual(map.Get(ProfileKeys::RecentClimbsURL),
                    "https://example.org/climbs.cup"));
  ok1(StringIsEqual(map.Get("Port2Type"), "disabled"));
  ok1(!map.Exists("Port3Type"));

  ProfileMap existing;
  existing.Set("Port2Type", "ogn_aprs");
  existing.Set("Port2OGNAPRSHost", "receiver.example");
  existing.Set("Port2Enabled", false);
  Profile::ApplyFlyDefaults(existing);
  ok1(StringIsEqual(existing.Get("Port2OGNAPRSHost"), "receiver.example"));
  ok1(existing.Get("Port2OGNAPRSPort", port) && port == 14580);
  ok1(existing.Get("Port2Enabled", enabled) && !enabled);
  ok1(!existing.Exists("Port3Type"));

  ProfileMap partial;
  partial.Set("Port2Type", "disabled");
  partial.Set("Speed3Index", 4u);
  partial.Set("Port4BluetoothMAC", "configured");
  partial.Set("DeviceE", "Generic");
  Profile::ApplyFlyDefaults(partial);
  ok1(StringIsEqual(partial.Get("Port2Type"), "disabled"));
  ok1(!partial.Exists("Port3Type"));
  ok1(!partial.Exists("Port4Type"));
  ok1(!partial.Exists("Port5Type"));
  ok1(StringIsEqual(partial.Get("Port6Type"), "ogn_aprs"));

  ProfileMap full;
  for (unsigned i = 2; i <= 7; ++i)
    full.Set("Port" + std::to_string(i) + "Type", "disabled");
  Profile::ApplyFlyDefaults(full);
  ok1(!full.Exists("Port8Type"));
  full.Remove("Port2Type");
  Profile::ApplyFlyDefaults(full);
  ok1(!full.Exists("Port2Type"));
}

#ifdef HAVE_TRACKING
static void
TestCondorOGNIdentity()
{
  ProfileMap map;
  ok1(Profile::EnsureCondorOGNIdentity(map));
  const std::string flarm = map.Get(ProfileKeys::OGNPushFlarmId);
  const std::string login = map.Get(ProfileKeys::OGNPushLogin);
  char *end;
  const auto id = strtoul(flarm.c_str(), &end, 16);
  ok1(flarm.size() == 6 && *end == '\0' && id > 0 && id <= 0xffffffu);
  ok1(login == "OGN" + flarm);
  ok1(!Profile::EnsureCondorOGNIdentity(map));
  ok1(flarm == map.Get(ProfileKeys::OGNPushFlarmId) &&
      login == map.Get(ProfileKeys::OGNPushLogin));

  ProfileMap empty_values;
  empty_values.Set(ProfileKeys::OGNPushLogin, "");
  empty_values.Set(ProfileKeys::OGNPushFlarmId, "");
  ok1(Profile::EnsureCondorOGNIdentity(empty_values));
  ok1(strlen(empty_values.Get(ProfileKeys::OGNPushFlarmId)) == 6 &&
      strlen(empty_values.Get(ProfileKeys::OGNPushLogin)) == 9);

  ProfileMap existing_id;
  existing_id.Set(ProfileKeys::OGNPushFlarmId, "ABC");
  ok1(Profile::EnsureCondorOGNIdentity(existing_id));
  ok1(StringIsEqual(existing_id.Get(ProfileKeys::OGNPushFlarmId), "ABC"));
  ok1(StringIsEqual(existing_id.Get(ProfileKeys::OGNPushLogin), "OGN000ABC"));

  ProfileMap existing_login;
  existing_login.Set(ProfileKeys::OGNPushLogin, "MYCALL");
  ok1(Profile::EnsureCondorOGNIdentity(existing_login));
  ok1(StringIsEqual(existing_login.Get(ProfileKeys::OGNPushLogin), "MYCALL"));
  ok1(strlen(existing_login.Get(ProfileKeys::OGNPushFlarmId)) == 6);

  ProfileMap existing_both;
  existing_both.Set(ProfileKeys::OGNPushLogin, "MYCALL");
  existing_both.Set(ProfileKeys::OGNPushFlarmId, "ABC");
  ok1(!Profile::EnsureCondorOGNIdentity(existing_both));
  ok1(StringIsEqual(existing_both.Get(ProfileKeys::OGNPushLogin), "MYCALL") &&
      StringIsEqual(existing_both.Get(ProfileKeys::OGNPushFlarmId), "ABC"));

  ProfileMap invalid_id;
  invalid_id.Set(ProfileKeys::OGNPushFlarmId, "invalid");
  ok1(Profile::EnsureCondorOGNIdentity(invalid_id));
  ok1(StringIsEqual(invalid_id.Get(ProfileKeys::OGNPushFlarmId), "invalid") &&
      strlen(invalid_id.Get(ProfileKeys::OGNPushLogin)) == 9);
}
#endif

int main()
try {
  plan_tests(50
             + 5 + 5 + 4
             + 15
             + 8
             + 30
#ifdef HAVE_TRACKING
             + 17
#endif
#ifdef HAVE_HTTP
             + 8 + 2
#endif
             );

  TestMap();
  TestWriter();
  TestReader();
  TestMigration();
  TestWeatherPageCursorRoundTrip();
  TestInfoBoxCustomText();
  TestSaveBeforeLoad();
  TestLoadThenSave();
  TestFailedLoadThenSave();
  TestOgnAprsEndpointProfile();
  TestFlyDefaults();
#ifdef HAVE_TRACKING
  TestCondorOGNIdentity();
#endif
#ifdef HAVE_HTTP
  TestHotspotsProfile();
  TestSkySightProfileCompatibility();
#endif

  return exit_status();
} catch (...) {
  PrintException(std::current_exception());
  return EXIT_FAILURE;
}
