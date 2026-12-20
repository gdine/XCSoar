// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "net/client/tim/Hotspots.hpp"
#include "Geo/Math.hpp"
#include "NMEA/Info.hpp"
#include "TestUtil.hpp"

#include <fmt/format.h>

#include <exception>
#include <string>

static constexpr GeoPoint CENTRE{
  Angle::Degrees(10.7), Angle::Degrees(48.18),
};

static bool
RejectsHotspots(std::string_view body)
{
  try {
    TIM::ParseHotspots(body, CENTRE);
    return false;
  } catch (const std::exception &) {
    return true;
  }
}

static std::string
Forecast(BrokenDateTime start, std::string_view directions)
{
  const auto timestamp = std::chrono::duration_cast<std::chrono::seconds>(
    start.FloorToHour().ToTimePoint().time_since_epoch()).count();
  return fmt::format(
    "{{\"hourly\":{{\"time\":[{},{},{}],"
    "\"wind_direction_120m\":[{}]}}}}",
    timestamp, timestamp + 3600, timestamp + 7200, directions);
}

static void
TestRequests()
{
  TIM::HotspotRequest request{CENTRE, {2026, 12, 31, 23, 45}};
  const auto wind_url = request.WindURL();
  ok1(wind_url.find("hourly=wind_direction_120m") != std::string::npos);
  ok1(wind_url.find("start_hour=2026-12-31T23:00") != std::string::npos);
  ok1(wind_url.find("end_hour=2027-01-01T01:00") != std::string::npos);

  const auto url = request.HotspotURL({11, 0, 11});
  ok1(url.find("&wind=0,11&") != std::string::npos);
  ok1(url.find("&season=11,0&time=23,0,1&") != std::string::npos);
  ok1(url.find("&bounding=47.") != std::string::npos);
  ok1(url.find("format=json") != std::string::npos);
  bool rejected = false;
  try {
    request.HotspotURL({12, 0, 0});
  } catch (const std::exception &) {
    rejected = true;
  }
  ok1(rejected);

  request.location = {Angle::Zero(), Angle::Degrees(89.9)};
  rejected = false;
  try {
    request.HotspotURL({0, 0, 0});
  } catch (const std::exception &) {
    rejected = true;
  }
  ok1(rejected);

  request.location = {Angle::Degrees(179.9), CENTRE.latitude};
  rejected = false;
  try {
    request.HotspotURL({0, 0, 0});
  } catch (const std::exception &) {
    rejected = true;
  }
  ok1(rejected);
}

static void
TestRefreshPolicy()
{
  using namespace std::chrono_literals;
  TIM::HotspotRequest request{CENTRE, {2026, 8, 7, 8, 0}};
  ok1(request.ShouldRefresh(std::nullopt, -1s, false));
  ok1(!request.ShouldRefresh(CENTRE, 59min, false));
  ok1(request.ShouldRefresh(CENTRE, 60min, false));
  ok1(!request.ShouldRefresh(CENTRE, 59s, true));
  ok1(request.ShouldRefresh(CENTRE, 60s, true));

  request.location = FindLatitudeLongitude(CENTRE, Angle::Zero(), 49999);
  ok1(!request.ShouldRefresh(CENTRE, 2min, false));
  request.location = FindLatitudeLongitude(CENTRE, Angle::Zero(), 50001);
  ok1(!request.ShouldRefresh(CENTRE, 59s, false));
  ok1(request.ShouldRefresh(CENTRE, 60s, false));
  ok1(!request.ShouldRefresh(std::nullopt, 2min, false));
}

static void
TestFlightSources()
{
  NMEAInfo basic{};
  basic.clock = TimeStamp{FloatDuration{1}};
  basic.location = CENTRE;
  basic.date_time_utc = {2018, 7, 1, 12, 30};
  basic.time_available.Update(basic.clock);
  basic.gps.real = true;
  std::optional<Angle> wind = Angle::Degrees(220);
  ok1(!TIM::HotspotRequest::FromNMEA(basic, wind));

  basic.location_available.Update(basic.clock);
  basic.external_wind = {Angle::Degrees(90), 5};
  basic.external_wind_available.Update(basic.clock);
  auto request = TIM::HotspotRequest::FromNMEA(basic, wind);
  ok1((request && request->WindSectors() ==
       std::array<unsigned, 3>{7, 7, 7}));
  wind.reset();
  request = TIM::HotspotRequest::FromNMEA(basic, wind);
  ok1(request && !request->WindSectors());

  basic.gps.real = false;
  ok1(!TIM::HotspotRequest::FromNMEA(basic, wind));
  basic.external_wind_available.Clear();
  wind = Angle::Degrees(220);
  request = TIM::HotspotRequest::FromNMEA(basic, wind);
  ok1(request && request->location == CENTRE &&
      request->time.ToTimePoint() == basic.date_time_utc.ToTimePoint());
  const auto sectors = request ? request->WindSectors() : std::nullopt;
  ok1((sectors == std::array<unsigned, 3>{7, 7, 7}));
  ok1(request && sectors && request->HotspotURL(*sectors)
      .find("&wind=7&season=6&time=12,13,14&") != std::string::npos);

  basic.gps.replay = true;
  ok1(!TIM::HotspotRequest::FromNMEA(basic, wind));
  basic.gps.replay = false;
  basic.gps.simulator = true;
  ok1(!TIM::HotspotRequest::FromNMEA(basic, wind));
  basic.gps.simulator = false;
  basic.time_available.Clear();
  ok1(!TIM::HotspotRequest::FromNMEA(basic, wind));
  basic.time_available.Update(basic.clock);
  basic.date_time_utc = BrokenDateTime::Invalid();
  ok1(!TIM::HotspotRequest::FromNMEA(basic, wind));
}

static void
TestWind()
{
  const BrokenDateTime start{2026, 12, 31, 23, 45};
  auto sectors = TIM::ParseHotspotWind(Forecast(start, "0,14.9,15"), start);
  ok1((sectors == std::array<unsigned, 3>{0, 0, 1}));
  sectors = TIM::ParseHotspotWind(Forecast(start, "344.9,345,360"), start);
  ok1((sectors == std::array<unsigned, 3>{11, 0, 0}));
  for (const auto *directions : {"null,10,20", "-1,10,20", "361,10,20",
                                  "0,10", "0,10,20,30"}) {
    bool rejected = false;
    try {
      TIM::ParseHotspotWind(Forecast(start, directions), start);
    } catch (const std::exception &) {
      rejected = true;
    }
    ok1(rejected);
  }
  bool rejected = false;
  try {
    TIM::ParseHotspotWind(Forecast(start, "0,10,20"),
                          start + std::chrono::hours{1});
  } catch (const std::exception &) {
    rejected = true;
  }
  ok1(rejected);
}

static void
TestHotspots()
{
  const auto points = TIM::ParseHotspots(
    "[{\"lat\":48.18,\"lon\":10.7,\"dVario\":2.2},"
    "{\"lat\":49.18,\"lon\":10.7,\"dVario\":1}]", CENTRE);
  ok1(points.size() == 1);
  ok1(equals(points.front().climb_rate, 2.2));
  ok1(points.front().location == CENTRE);
  ok1(TIM::ParseHotspots("[]", CENTRE).empty());
  ok1(RejectsHotspots(""));
  ok1(RejectsHotspots("<html>Error</html>"));
  ok1(RejectsHotspots("{\"error\":\"unavailable\"}"));
  ok1(RejectsHotspots("[{\"lat\":91,\"lon\":10,\"dVario\":1}]"));
  ok1(RejectsHotspots("[{\"lat\":48,\"lon\":181,\"dVario\":1}]"));
  ok1(RejectsHotspots("[{\"lat\":48,\"lon\":10,\"dVario\":null}]"));
  ok1(RejectsHotspots("[{\"lat\":48,\"lon\":10,\"dVario\":101}]"));
  ok1(RejectsHotspots("[{\"lat\":48,\"lon\":10}]"));

  const auto inside = FindLatitudeLongitude(CENTRE, Angle::Zero(), 99999);
  const auto outside = FindLatitudeLongitude(CENTRE, Angle::Zero(), 100001);
  const auto boundary = TIM::ParseHotspots(fmt::format(
    "[{{\"lat\":{},\"lon\":{},\"dVario\":1}},"
    "{{\"lat\":{},\"lon\":{},\"dVario\":1}}]",
    inside.latitude.Degrees(), inside.longitude.Degrees(),
    outside.latitude.Degrees(), outside.longitude.Degrees()), CENTRE);
  ok1(boundary.size() == 1);
  ok1(!boundary.empty() && boundary.front().location.Distance(inside) < 0.1);

  std::string oversized = "[";
  for (unsigned i = 0; i <= TIM::MAX_HOTSPOTS; ++i) {
    if (i > 0)
      oversized += ',';
    oversized += "{\"lat\":48,\"lon\":10,\"dVario\":1}";
  }
  oversized += ']';
  ok1(RejectsHotspots(oversized));
}

static void
TestHotspotStatistics()
{
  const auto points = TIM::ParseHotspots(R"([
    {"lat":48.18,"lon":10.7,"dVario":2.2,
     "bDis":"34","bSum":7.1,
     "count":["#1fa000","hotspotPopupCountMany",2],
     "einstiegUGnd":232,"dSteigen":511,"gndHe":598,
     "wind":[2,7,5,11,5,3,6,6,10,15,15,10],
     "times":[0,0,0,0,0,0,0,0,0,1,1,11,26,25,7,16,6,2,0,0,0,0,0,0],
     "months":[0,0,0,3,11,24,23,34,2,0,0,0]}
  ])", CENTRE);
  const auto &point = points.at(0);
  ok1(point.rating == 34 && point.weight == 7.1);
  ok1(point.occurrence == TIM::Hotspot::Occurrence::MANY);
  ok1(point.entry_height == 232 && point.climb_height == 511 &&
      point.ground_height == 598);
  ok1(point.wind && point.wind->front() == 2 && point.wind->back() == 10);
  ok1(point.hours && (*point.hours)[12] == 26 && point.hours->back() == 0);
  ok1(point.months && (*point.months)[7] == 34 &&
      point.months->front() == 0);

  const auto missing = TIM::ParseHotspots(
    "[{\"lat\":48.18,\"lon\":10.7,\"dVario\":1,\"bDis\":null,"
    "\"wind\":null,\"count\":null}]", CENTRE);
  const auto &unknown = missing.at(0);
  ok1(!unknown.rating && !unknown.occurrence && !unknown.entry_height &&
      !unknown.climb_height && !unknown.ground_height && !unknown.weight &&
      !unknown.wind && !unknown.hours && !unknown.months);

  for (const auto field : {
      R"("bDis":"34oops")", R"("bDis":"nan")", R"("bDis":101)",
      R"("einstiegUGnd":{})", R"("gndHe":10001)",
      R"("count":["red","unknown",0])", R"("count":[])",
      R"("wind":[0])", R"("times":[0])",
      R"("months":[0,0,0,0,0,0,0,0,0,0,0,101])",
      R"("wind":[0,0,0,0,0,0,0,0,0,0,0,-1])",
      R"("months":[0,0,0,0,0,0,0,0,0,0,0,null])",
    })
    ok1(RejectsHotspots(fmt::format(
      "[{{\"lat\":48.18,\"lon\":10.7,\"dVario\":1,{}}}]", field)));
}

int
main()
{
  plan_tests(10 + 9 + 11 + 8 + 15 + 19);
  TestRequests();
  TestRefreshPolicy();
  TestFlightSources();
  TestWind();
  TestHotspots();
  TestHotspotStatistics();
  return exit_status();
}
