// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Tracking/OGN/ReportClock.hpp"
#include "Tracking/OGN/Settings.hpp"
#include "Tracking/OGN/ServerActivityClock.hpp"
#include "TestUtil.hpp"

using namespace std::chrono;

int
main()
{
  plan_tests(41 + 9 + 6);

  OGNTracking::Settings settings;
  settings.SetDefaults();
  ok1(std::string_view{settings.HostCStr()} == "monptitpc.myqnapcloud.com");
  ok1(settings.EffectivePort() == 14580);
  ok1(!settings.enabled);
  settings.host.clear();
  ok1(std::string_view{settings.HostCStr()} == "monptitpc.myqnapcloud.com");
  settings.host = "aprs.glidernet.org";
  ok1(std::string_view{settings.HostCStr()} == "aprs.glidernet.org");
  settings.SetDefaults();
  ok1(std::string_view{settings.HostCStr()} == "monptitpc.myqnapcloud.com");

  NMEAInfo basic{};
  basic.gps.real = true;
  basic.time_available.Update(TimeStamp{seconds{1}});
  basic.location_available.Update(TimeStamp{seconds{1}});
  basic.location = GeoPoint{Angle::Degrees(6), Angle::Degrees(44)};

  OGNTracking::ReportClock clock;
  const steady_clock::time_point start{seconds{100}};
  const auto due = [&](int elapsed, bool flying = false) {
    return clock.CheckUpdate(start + seconds{elapsed}, basic, flying);
  };

  ok1(due(0));
  ok1(!due(19));
  ok1(due(20));
  ok1(!due(39));
  ok1(due(40));

  ok1(!due(44, true));
  ok1(due(45, true));
  ok1(!due(49, true));
  ok1(due(50, true));

  ok1(!due(69));
  ok1(due(70));

  basic.ground_speed_available.Update(TimeStamp{seconds{1}});
  basic.ground_speed = 2;
  ok1(!due(75));
  basic.ground_speed = 2.1;
  ok1(due(75));
  ok1(!due(79));
  ok1(due(80));

  basic.gps.real = false;
  ok1(due(100, true));
  basic.time_available.Clear();
  ok1(!due(105, true));
  basic.time_available.Update(TimeStamp{seconds{1}});
  basic.location_available.Clear();
  ok1(!due(105, true));
  basic.location_available.Update(TimeStamp{seconds{1}});
  basic.location = GeoPoint::Invalid();
  ok1(!due(105, true));
  basic.location = GeoPoint{Angle::Degrees(6), Angle::Degrees(44)};
  ok1(due(105, true));
  ok1(!due(109, true));

  clock.Reset();
  ok1(due(109, true));
  ok1(!due(113, true));

  clock.Reset();
  ok1(clock.CheckUpdate(start, basic, true, false));
  ok1(!clock.CheckUpdate(start + milliseconds{999}, basic, true, true));
  ok1(clock.CheckUpdate(start + seconds{1}, basic, true, true));
  ok1(clock.CheckUpdate(start + seconds{2}, basic, true, true));
  ok1(!clock.CheckUpdate(start + seconds{3}, basic, true, false));
  ok1(clock.CheckUpdate(start + seconds{7}, basic, true, false));
  basic.ground_speed = 0;
  ok1(!clock.CheckUpdate(start + seconds{8}, basic, false, true));
  ok1(clock.CheckUpdate(start + seconds{27}, basic, false, true));
  basic.gps.real = false;
  ok1(clock.CheckUpdate(start + seconds{28}, basic, true, true));

  clock.Reset();
  ok1(clock.CheckUpdate(start, basic, true, false));
  clock.Reset();
  basic.gps.replay = true;
  ok1(clock.CheckUpdate(start, basic, true, false));
  clock.Reset();
  basic.gps.replay = false;
  basic.gps.simulator = true;
  ok1(clock.CheckUpdate(start, basic, true, false));
  clock.Reset();
  basic.gps.simulator = false;
  basic.location_available.Clear();
  ok1(!clock.CheckUpdate(start, basic, true, false));
  basic.location_available.Update(TimeStamp{seconds{1}});
  ok1(clock.CheckUpdate(start, basic, true, false));
  ok1(!clock.CheckUpdate(start + seconds{1}, basic, true, false));

  OGNTracking::ServerActivityClock activity;
  ok1(activity.Remaining(start) == steady_clock::duration::max());
  activity.Received(start);
  ok1(activity.Remaining(start) == seconds{60});
  ok1(activity.Remaining(start + seconds{59}) == seconds{1});
  ok1(activity.Remaining(start + seconds{60}) == seconds{0});
  ok1(activity.Remaining(start + seconds{61}) == seconds{0});

  activity.Received(start + seconds{20});
  ok1(activity.Remaining(start + seconds{60}) == seconds{20});
  activity.Received(start + seconds{40});
  ok1(activity.Remaining(start + seconds{80}) == seconds{20});
  ok1(activity.Remaining(start + seconds{99}) == seconds{1});
  ok1(activity.Remaining(start + seconds{100}) == seconds{0});

  activity.Reset();
  ok1(activity.Remaining(start + seconds{100}) ==
      steady_clock::duration::max());
  activity.Received(start + seconds{100});
  ok1(activity.Remaining(start + seconds{159}) == seconds{1});
  ok1(activity.Remaining(start + seconds{160}) == seconds{0});

  return exit_status();
}
