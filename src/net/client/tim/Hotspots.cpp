// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Hotspots.hpp"
#include "Geo/WGS84.hpp"
#include "NMEA/Info.hpp"
#include "util/NumberParser.hpp"

#include <boost/json.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace TIM {

static unsigned
WindSector(double direction)
{
  if (!std::isfinite(direction) || direction < 0 || direction > 360)
    throw std::runtime_error("Invalid hotspot wind direction");

  // Thermalmap centres its twelve 30-degree sectors on 0, 30, ... 330.
  return static_cast<unsigned>((direction + 15) / 30) % 12;
}

bool
HotspotRequest::ShouldRefresh(std::optional<GeoPoint> previous_centre,
                              std::chrono::steady_clock::duration elapsed,
                              bool last_failed) const noexcept
{
  using namespace std::chrono;
  if (elapsed < steady_clock::duration::zero())
    return true;

  if (elapsed < minutes{1})
    return false;

  if (last_failed || elapsed >= hours{1})
    return true;

  return previous_centre &&
    previous_centre->Distance(location) >= HOTSPOT_RADIUS / 2;
}

std::optional<HotspotRequest>
HotspotRequest::FromNMEA(const NMEAInfo &basic,
                         std::optional<Angle> calculated_wind) noexcept
{
  if (!basic.location_available || !basic.time_available ||
      !basic.date_time_utc.IsPlausible() ||
      basic.gps.replay || basic.gps.simulator)
    return std::nullopt;

  HotspotRequest request{basic.location, basic.date_time_utc};
  if (calculated_wind)
    request.wind_direction = calculated_wind;
  else if (!basic.gps.real)
    return std::nullopt;

  return request;
}

std::optional<std::array<unsigned, 3>>
HotspotRequest::WindSectors() const
{
  if (!wind_direction)
    return std::nullopt;

  std::array<unsigned, 3> sectors;
  sectors.fill(WindSector(wind_direction->Degrees()));
  return sectors;
}

std::string
HotspotRequest::WindURL() const
{
  if (!location.Check() || !time.IsPlausible())
    throw std::runtime_error("Invalid hotspot request location or time");

  const auto start = time.FloorToHour();
  const auto end = start + std::chrono::hours{2};
  return fmt::format(
    "https://api.open-meteo.com/v1/forecast?"
    "latitude={:.5f}&longitude={:.5f}&hourly=wind_direction_120m"
    "&timezone=GMT&timeformat=unixtime"
    "&start_hour={:04}-{:02}-{:02}T{:02}:00"
    "&end_hour={:04}-{:02}-{:02}T{:02}:00",
    location.latitude.Degrees(), location.longitude.Degrees(),
    start.year, start.month, start.day, start.hour,
    end.year, end.month, end.day, end.hour);
}

std::string
HotspotRequest::HotspotURL(const std::array<unsigned, 3> &sectors) const
{
  if (!location.Check() || !time.IsPlausible())
    throw std::runtime_error("Invalid hotspot request location or time");

  // Bound WGS84 distances conservatively, including coordinate rounding.
  constexpr auto min_radius = WGS84::POLE_RADIUS * WGS84::POLE_RADIUS /
    WGS84::EQUATOR_RADIUS;
  const auto radius = Angle::Radians((HOTSPOT_RADIUS + 1) / min_radius);
  const auto north = location.latitude + radius;
  const auto south = location.latitude - radius;
  if (north >= Angle::QuarterCircle() || south <= -Angle::QuarterCircle())
    throw std::runtime_error("Hotspot area crosses a pole");

  const auto longitude_radius = Angle::asin(radius.sin() /
                                           location.latitude.cos());
  const auto east = location.longitude + longitude_radius;
  const auto west = location.longitude - longitude_radius;
  if (west < -Angle::HalfCircle() || east > Angle::HalfCircle())
    throw std::runtime_error("Hotspot area crosses the date line or a pole");

  std::string winds;
  std::array<bool, 12> selected{};
  for (const auto sector : sectors) {
    if (sector >= selected.size())
      throw std::runtime_error("Invalid hotspot wind sector");
    selected[sector] = true;
  }
  for (unsigned i = 0; i < selected.size(); ++i)
    if (selected[i]) {
      if (!winds.empty())
        winds += ',';
      winds += std::to_string(i);
    }

  std::string months, hours;
  const auto start = time.FloorToHour();
  unsigned previous_month = 0;
  for (unsigned i = 0; i < sectors.size(); ++i) {
    const auto t = start + std::chrono::hours{i};
    if (t.month != previous_month) {
      if (!months.empty())
        months += ',';
      months += std::to_string(t.month - 1);
      previous_month = t.month;
    }
    if (!hours.empty())
      hours += ',';
    hours += std::to_string(t.hour);
  }

  return fmt::format(
    "https://www.thermalmap.info/mapgenerator/generator.php?"
    "format=json&waypointStyle=1"
    "&bounding={0:.5f},{2:.5f};{0:.5f},{3:.5f};"
    "{1:.5f},{3:.5f};{1:.5f},{2:.5f};{0:.5f},{2:.5f}"
    "&wind={4}&season={5}&time={6}&pointsize=0",
    south.Degrees(), north.Degrees(), west.Degrees(), east.Degrees(),
    winds, months, hours);
}

std::array<unsigned, 3>
ParseHotspotWind(std::string_view body, BrokenDateTime start)
{
  if (!start.IsPlausible())
    throw std::runtime_error("Invalid hotspot forecast time");

  const auto json = boost::json::parse(body);
  const auto &hourly = json.at("hourly").as_object();
  const auto &times = hourly.at("time").as_array();
  const auto &directions = hourly.at("wind_direction_120m").as_array();
  if (times.size() != directions.size() || times.size() > 72)
    throw std::runtime_error("Invalid hotspot wind forecast arrays");

  std::array<unsigned, 3> sectors{};
  for (unsigned h = 0; h < sectors.size(); ++h) {
    const auto expected = std::chrono::duration_cast<std::chrono::seconds>(
      (start.FloorToHour() + std::chrono::hours{h})
      .ToTimePoint().time_since_epoch()).count();
    const auto it = std::find_if(times.begin(), times.end(),
                                [expected](const auto &t) {
      return t.template to_number<int64_t>() == expected;
    });
    if (it == times.end())
      throw std::runtime_error("Missing hotspot wind forecast hour");

    const double direction =
      directions[it - times.begin()].to_number<double>();
    sectors[h] = WindSector(direction);
  }
  return sectors;
}

static std::optional<double>
OptionalNumber(const boost::json::object &object, const char *key,
               double minimum, double maximum)
{
  const auto *value = object.if_contains(key);
  if (value == nullptr || value->is_null())
    return std::nullopt;

  double number;
  if (value->is_string()) {
    const auto &text = value->as_string();
    char *end;
    number = ParseDouble(text.c_str(), &end);
    if (end == text.c_str() || end != text.c_str() + text.size())
      throw std::runtime_error("Invalid hotspot numeric text");
  } else
    number = value->to_number<double>();

  if (!std::isfinite(number) || number < minimum || number > maximum)
    throw std::runtime_error("Invalid hotspot statistic");
  return number;
}

template<std::size_t N>
static std::optional<std::array<double, N>>
OptionalDistribution(const boost::json::object &object, const char *key)
{
  const auto *value = object.if_contains(key);
  if (value == nullptr || value->is_null())
    return std::nullopt;

  const auto &array = value->as_array();
  if (array.size() != N)
    throw std::runtime_error("Invalid hotspot distribution length");

  std::array<double, N> result;
  for (std::size_t i = 0; i < N; ++i) {
    const auto number = array[i].to_number<double>();
    if (!std::isfinite(number) || number < 0 || number > 100)
      throw std::runtime_error("Invalid hotspot distribution percentage");
    result[i] = number;
  }
  return result;
}

static std::optional<Hotspot::Occurrence>
ParseOccurrence(const boost::json::object &object)
{
  const auto *value = object.if_contains("count");
  if (value == nullptr || value->is_null())
    return std::nullopt;

  const auto &array = value->as_array();
  if (array.size() != 3)
    throw std::runtime_error("Invalid hotspot occurrence");

  const auto &name = array[1].as_string();
  if (name == "hotspotPopupCountFew")
    return Hotspot::Occurrence::FEW;
  if (name == "hotspotPopupCountMedium")
    return Hotspot::Occurrence::MEDIUM;
  if (name == "hotspotPopupCountMany")
    return Hotspot::Occurrence::MANY;
  if (name == "hotspotPopupCountHotspot")
    return Hotspot::Occurrence::HOTSPOT;
  throw std::runtime_error("Unknown hotspot occurrence category");
}

std::vector<Hotspot>
ParseHotspots(std::string_view body, GeoPoint centre)
{
  if (!centre.Check())
    throw std::runtime_error("Invalid hotspot centre");

  const auto json = boost::json::parse(body);
  const auto &array = json.as_array();
  if (array.size() > MAX_HOTSPOTS)
    throw std::runtime_error("Too many hotspots");

  std::vector<Hotspot> result;
  result.reserve(array.size());
  for (const auto &value : array) {
    const auto &object = value.as_object();
    Hotspot hotspot{};
    hotspot.location = {
      Angle::Degrees(object.at("lon").to_number<double>()),
      Angle::Degrees(object.at("lat").to_number<double>()),
    };
    const double rate = object.at("dVario").to_number<double>();
    if (!hotspot.location.Check() || !std::isfinite(rate) ||
        rate < -100 || rate > 100)
      throw std::runtime_error("Invalid hotspot location or climb rate");

    hotspot.climb_rate = rate;
    hotspot.rating = OptionalNumber(object, "bDis", 0, 100);
    hotspot.entry_height =
      OptionalNumber(object, "einstiegUGnd", -1000, 20000);
    hotspot.climb_height = OptionalNumber(object, "dSteigen", -20000, 20000);
    hotspot.ground_height = OptionalNumber(object, "gndHe", -1000, 10000);
    hotspot.weight = OptionalNumber(object, "bSum", 0, 10000);
    hotspot.occurrence = ParseOccurrence(object);
    hotspot.wind = OptionalDistribution<12>(object, "wind");
    hotspot.hours = OptionalDistribution<24>(object, "times");
    hotspot.months = OptionalDistribution<12>(object, "months");
    if (centre.Distance(hotspot.location) <= HOTSPOT_RADIUS)
      result.push_back(std::move(hotspot));
  }
  return result;
}

} // namespace TIM
