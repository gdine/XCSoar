// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "CoInstance.hpp"
#include "net/client/tim/Client.hpp"
#include "net/client/tim/Thermal.hpp"
#include "net/client/tim/Hotspots.hpp"
#include "net/http/Init.hpp"
#include "co/Task.hxx"
#include "system/Args.hpp"
#include "util/PrintException.hxx"
#include "ProductName.hpp"

#include <cstdio>
#include <cstring>

struct Instance : CoInstance {
  const Net::ScopeInit net_init{GetEventLoop()};
};

int
main(int argc, char *argv[])
try {
  Args args(argc, argv, "MAX_AGE_HOURS LAT LON RADIUS | --hotspots LAT LON");
  if (args.PeekNext() != nullptr &&
      (strcmp(args.PeekNext(), "--help") == 0 ||
       strcmp(args.PeekNext(), "-h") == 0)) {
    puts("Usage: RunTimClient MAX_AGE_HOURS LAT LON RADIUS\n"
         "       RunTimClient --hotspots LAT LON\n"
         "Download live thermals, or historical hotspots using the current\n"
         "UTC time and Open-Meteo wind at 120 m (100 km radius).\n"
         "Report bugs to: " PRODUCT_BUGS_URL "\n"
         PRODUCT_NAME " home page: " PRODUCT_WEB_SITE_URL);
    return EXIT_SUCCESS;
  }
  const bool hotspots = args.PeekNext() != nullptr &&
    strcmp(args.PeekNext(), "--hotspots") == 0;
  std::chrono::hours max_age{};
  if (hotspots)
    args.Skip();
  else
    max_age = std::chrono::hours{args.ExpectNextInt()};
  const double lat = args.ExpectNextDouble();
  const double lon = args.ExpectNextDouble();
  const unsigned radius = hotspots ? 100 : args.ExpectNextInt();
  args.ExpectEnd();

  const GeoPoint location{Angle::Degrees(lon), Angle::Degrees(lat)};
  if (!location.Check())
    throw std::runtime_error("Invalid location");

  Instance instance;

  const auto print_locations = [](const auto &points) {
    for (const auto &i : points)
      printf("%f %f\n",
             i.location.latitude.Degrees(), i.location.longitude.Degrees());
  };
  if (hotspots) {
    const auto points = instance.Run(TIM::GetHotspots(
      *Net::curl, {location, BrokenDateTime::NowUTC()}));
    fprintf(stderr, "Downloaded %zu hotspots\n", points.size());
    print_locations(points);
  } else
    print_locations(instance.Run(TIM::GetThermals(
      *Net::curl, max_age, location, radius)));

  return EXIT_SUCCESS;
} catch (...) {
  PrintException(std::current_exception());
  return EXIT_FAILURE;
}
