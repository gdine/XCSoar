// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Tracking/OGN/Glue.hpp"
#include "Device/Driver/OGN/Aprs.hpp"
#include "io/async/AsioThread.hpp"
#include "NMEA/MoreData.hpp"
#include "NMEA/Derived.hpp"
#include "net/State.hpp"
#include "TestUtil.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace std::chrono;

static std::atomic<NetState> network{NetState::CONNECTED};
static const auto main_thread = std::this_thread::get_id();
static std::atomic<bool> network_called_off_main{false};

NetState
GetNetState() noexcept
{
  if (std::this_thread::get_id() != main_thread)
    network_called_off_main = true;

  return network.load();
}

int
main()
{
  plan_tests(19 + 4 + 1 + 4);

  const int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
  if (listener < 0)
    return EXIT_FAILURE;

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) ||
      listen(listener, 4))
    return EXIT_FAILURE;

  socklen_t address_size = sizeof(address);
  if (getsockname(listener, reinterpret_cast<sockaddr *>(&address),
                  &address_size))
    return EXIT_FAILURE;

  AsioThread thread;
  thread.Start();
  {
    OGNTracking::Glue client{thread};
    OGNTracking::Settings settings;
    settings.SetDefaults();
    settings.host = "127.0.0.1";
    settings.port = ntohs(address.sin_port);
    settings.enabled = true;
    settings.flarm_id = FlarmId::FromValue(0x123456);
    client.SetSettings(settings);

    MoreData basic{};
    DerivedInfo calculated{};
    const auto tick = [&] { client.OnTimer(basic, calculated); };
    const auto accept_client = [&](seconds timeout) {
      const auto deadline = steady_clock::now() + timeout;
      while (steady_clock::now() < deadline) {
        tick();
        const int fd = accept(listener, nullptr, nullptr);
        if (fd >= 0) {
          fcntl(fd, F_SETFL, O_NONBLOCK);
          return fd;
        }
        std::this_thread::sleep_for(milliseconds{20});
      }
      return -1;
    };
    const auto read_login = [&](int fd) {
      std::string login;
      const auto deadline = steady_clock::now() + seconds{3};
      while (steady_clock::now() < deadline) {
        tick();
        char buffer[512];
        const auto n = recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (n > 0) {
          login.append(buffer, std::size_t(n));
          if (login.ends_with("\r\n"))
            break;
        }
        std::this_thread::sleep_for(milliseconds{20});
      }
      return login.starts_with("user OGN123456 pass ");
    };

    int fd = accept_client(seconds{3});
    ok1(fd >= 0);
    ok1(fd >= 0 && read_login(fd));
    if (fd >= 0) {
      constexpr char keepalive[] = "# test server keepalive\r\n";
      ok1(send(fd, keepalive, sizeof(keepalive) - 1, MSG_NOSIGNAL) ==
          sizeof(keepalive) - 1);
    } else {
      ok1(false);
    }

    /* No GPS fix: the socket watchdog must still run and reconnect. */
    const auto silent_since = steady_clock::now();
    const int replacement = accept_client(seconds{90});
    ok1(replacement >= 0);
    ok1(steady_clock::now() - silent_since >= seconds{85});
    ok1(!network_called_off_main);
    if (fd >= 0)
      close(fd);
    fd = replacement;
    ok1(fd >= 0 && read_login(fd));

    network = NetState::DISCONNECTED;
    tick();
    char buffer[512];
    ok1(fd >= 0 && recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT) == 0);
    if (fd >= 0)
      close(fd);

    network = NetState::CONNECTED;
    fd = accept_client(seconds{3});
    ok1(fd >= 0);
    ok1(fd >= 0 && read_login(fd));

    basic.gps.real = true;
    basic.time_available.Update(TimeStamp{seconds{1}});
    basic.location_available.Update(TimeStamp{seconds{1}});
    basic.location = GeoPoint{Angle::Degrees(6), Angle::Degrees(44)};
    basic.gps_altitude_available.Update(TimeStamp{seconds{1}});
    basic.gps_altitude = 1000;
    calculated.flight.flying = true;

    const auto check_position = [&](const char *suffix, bool have_vario,
                                    double expected_vario) {
      std::string line;
      const auto deadline = steady_clock::now() + seconds{7};
      while (fd >= 0 && steady_clock::now() < deadline) {
        tick();
        char data[512];
        const auto n = recv(fd, data, sizeof(data), MSG_DONTWAIT);
        if (n > 0) {
          line.append(data, std::size_t(n));
          if (line.ends_with("\r\n"))
            break;
        }
        std::this_thread::sleep_for(milliseconds{20});
      }

      ok1(line.starts_with("OGN123456>XCSOAR:/") &&
          line.ends_with(suffix));
      const auto report = OGN::ParseAprsPosition(line);
      ok1(report &&
          bool(report->traffic.altitude_available) ==
            bool(basic.gps_altitude_available) &&
          report->traffic.climb_rate_received == have_vario &&
          (!have_vario ||
           std::abs(report->traffic.climb_rate - expected_vario) < 0.01));
    };

    check_position(" id06123456\r\n", false, 0);

    basic.total_energy_vario_available.Update(TimeStamp{seconds{1}});
    basic.total_energy_vario = 0;
    check_position(" id06123456 +0fpm\r\n", true, 0);

    basic.total_energy_vario = -2;
    check_position(" id06123456 -394fpm\r\n", true, -2);

    basic.total_energy_vario_available.Clear();
    basic.gps_altitude_available.Clear();
    check_position(" id06123456\r\n", false, 0);

    basic.noncomp_vario_available.Update(TimeStamp{seconds{1}});
    basic.noncomp_vario = 1;
    check_position(" id06123456 +197fpm\r\n", true, 1);

    settings.enabled = false;
    client.SetSettings(settings);
    if (fd >= 0)
      close(fd);
    basic.gps.real = false;
    basic.time_available.Clear();
    settings.enabled = true;
    client.SetSettings(settings);
    fd = accept_client(seconds{3});
    ok1(fd >= 0 && read_login(fd));

    basic.time_available.Update(TimeStamp{seconds{1}});
    basic.alive.Update(TimeStamp{seconds{1}});
    basic.gps_altitude_available.Update(TimeStamp{seconds{1}});
    constexpr int64_t epoch = 1750000000;
    for (unsigned i = 0; i < 180; ++i) {
      const double phase = i * 12 * M_PI / 180;
      basic.location = GeoPoint{Angle::Degrees(6 + 0.0014 * std::cos(phase)),
                                Angle::Degrees(45 + 0.001 * std::sin(phase))};
      basic.gps_altitude = 1000 + i;
      basic.date_time_utc = BrokenDateTime::FromUnixTime(epoch + i);
      tick();
    }

    char pending[4096];
    if (fd >= 0)
      while (recv(fd, pending, sizeof(pending), MSG_DONTWAIT) > 0) {}

    unsigned reports = 0;
    const auto fast_deadline = steady_clock::now() + milliseconds{3300};
    while (fd >= 0 && reports < 2 && steady_clock::now() < fast_deadline) {
      tick();
      const auto n = recv(fd, pending, sizeof(pending), MSG_DONTWAIT);
      if (n > 0)
        reports += std::count(pending, pending + n, '\n');
      std::this_thread::sleep_for(milliseconds{20});
    }
    ok1(reports >= 2);

    const auto last_circle = basic.location;
    for (unsigned i = 180; i < 240; ++i) {
      basic.location = last_circle;
      basic.location.longitude += Angle::Degrees((i - 179) * 0.0002);
      basic.date_time_utc = BrokenDateTime::FromUnixTime(epoch + i);
      tick();
    }
    if (fd >= 0)
      while (recv(fd, pending, sizeof(pending), MSG_DONTWAIT) > 0) {}
    reports = 0;
    const auto slow_deadline = steady_clock::now() + seconds{2};
    while (fd >= 0 && steady_clock::now() < slow_deadline) {
      tick();
      const auto n = recv(fd, pending, sizeof(pending), MSG_DONTWAIT);
      if (n > 0)
        reports += std::count(pending, pending + n, '\n');
      std::this_thread::sleep_for(milliseconds{20});
    }
    ok1(reports == 0);
    const auto normal_deadline = steady_clock::now() + seconds{4};
    while (fd >= 0 && reports == 0 &&
           steady_clock::now() < normal_deadline) {
      tick();
      const auto n = recv(fd, pending, sizeof(pending), MSG_DONTWAIT);
      if (n > 0)
        reports += std::count(pending, pending + n, '\n');
      std::this_thread::sleep_for(milliseconds{20});
    }
    ok1(reports == 1);

    settings.enabled = false;
    client.SetSettings(settings);
    if (fd >= 0)
      close(fd);
    basic.gps.real = false;
    basic.gps.simulator = true;
    basic.time_available.Clear();
    settings.enabled = true;
    client.SetSettings(settings);
    fd = accept_client(seconds{3});
    ok1(fd >= 0 && read_login(fd));
    tick();
    ok1(fd >= 0 && recv(fd, pending, sizeof(pending), MSG_DONTWAIT) < 0);

    basic.time_available.Update(TimeStamp{seconds{1}});
    check_position(" id06123456 +197fpm\r\n", true, 1);

    client.BeginShutdown();
    if (fd >= 0)
      close(fd);
  }
  thread.Stop();
  close(listener);
  return exit_status();
}
