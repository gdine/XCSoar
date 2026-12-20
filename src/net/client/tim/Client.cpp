// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Client.hpp"
#include "Thermal.hpp"
#include "Hotspots.hpp"
#include "lib/curl/CoStreamRequest.hxx"
#include "lib/curl/Easy.hxx"
#include "lib/curl/Setup.hxx"
#include "lib/curl/Slist.hxx"
#include "json/ParserOutputStream.hxx"
#include "util/SpanCast.hxx"

#include <stdexcept>

namespace {

/**
 * thermalmap.info encodes locations as {"lon":..,"lat":..} objects.
 * Do not register a global boost::json::value_to<GeoPoint> for this;
 * json/Geo.hpp already provides GeoJSON [lon, lat] array conversion.
 */
[[gnu::pure]]
GeoPoint
ParseThermalMapLocation(const boost::json::object &json)
{
  GeoPoint gp{
    Angle::Degrees(json.at("lon").to_number<double>()),
    Angle::Degrees(json.at("lat").to_number<double>()),
  };
  if (!gp.Check())
    throw std::runtime_error("Invalid location");
  return gp;
}

} // namespace

namespace TIM {

namespace {

class HotspotResponse final : public OutputStream {
public:
  std::string body;

  void Write(std::span<const std::byte> data) override {
    if (data.size() > 8 * 1024 * 1024 - body.size())
      throw std::runtime_error("Hotspot response exceeds size limit");
    body.append(ToStringView(data));
  }
};

Co::Task<std::string>
DownloadHotspotResponse(CurlGlobal &curl, const std::string &url,
                        bool thermalmap)
{
  CurlSlist headers;
  if (thermalmap)
    headers.Append("X-Requested-With: thermalmap");

  CurlEasy easy{url.c_str()};
  Curl::Setup(easy);
  easy.SetFailOnError();
  easy.SetConnectTimeout(15);
  easy.SetTimeout(60);
  easy.SetRequestHeaders(headers.Get());
  if (thermalmap)
    easy.SetOption(CURLOPT_REFERER,
                   "https://www.thermalmap.info/thermalmap.php");

  HotspotResponse output;
  const auto response =
    co_await Curl::CoStreamRequest(curl, std::move(easy), output);
  if (response.status != 200)
    throw std::runtime_error("Unexpected hotspot HTTP status");
  if (output.body.empty())
    throw std::runtime_error(thermalmap
                             ? "Empty Thermalmap hotspot response"
                             : "Empty Open-Meteo wind response");
  co_return std::move(output.body);
}

} // namespace

Co::Task<std::vector<Hotspot>>
GetHotspots(CurlGlobal &curl, HotspotRequest request)
{
  auto sectors = request.WindSectors();
  if (!sectors) {
    const auto wind_url = request.WindURL();
    const auto forecast = co_await DownloadHotspotResponse(curl, wind_url, false);
    sectors = ParseHotspotWind(forecast, request.time);
  }
  const auto hotspot_url = request.HotspotURL(*sectors);
  const auto body = co_await DownloadHotspotResponse(curl, hotspot_url, true);
  co_return ParseHotspots(body, request.location);
}

static auto
tag_invoke(boost::json::value_to_tag<Thermal>,
           const boost::json::value &jv)
{
  const auto &json = jv.as_object();
  Thermal thermal;
  thermal.time = std::chrono::system_clock::from_time_t(json.at("time").to_number<uint64_t>());
  thermal.location = ParseThermalMapLocation(json);
  thermal.climb_rate = json.at("climbRate").to_number<double>();
  return thermal;
}

Co::Task<std::vector<Thermal>>
GetThermals(CurlGlobal &curl, std::chrono::hours max_age,
            GeoPoint location, unsigned radius)
{
  assert(location.IsValid());
  assert(radius > 0);

  char url[256];
  snprintf(url, sizeof(url),
           "https://www.thermalmap.info/api/live/thermals/?maxAge=%u&lat=%f&lon=%f&radius=%u",
           (unsigned)max_age.count(),
           location.latitude.Degrees(),
           location.longitude.Degrees(),
           radius);

  CurlEasy easy{url};
  Curl::Setup(easy);
  easy.SetFailOnError();

  Json::ParserOutputStream parser;
  const auto response =
    co_await Curl::CoStreamRequest(curl, std::move(easy), parser);

  co_return boost::json::value_to<std::vector<Thermal>>(parser.Finish());
}

} // namespace TIM
