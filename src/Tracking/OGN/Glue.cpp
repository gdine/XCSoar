// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "Glue.hpp"

#include "NMEA/Derived.hpp"
#include "NMEA/MoreData.hpp"
#include "Device/Driver/OGN/Aprs.hpp"
#include "Version.hpp"
#include "event/Call.hxx"
#include "event/net/cares/Channel.hxx"
#include "net/State.hpp"
#include "util/Exception.hxx"
#include "util/NumberParser.hxx"
#include "util/StringCompare.hxx"
#include "util/StringStrip.hxx"
#include "Units/System.hpp"
#include "Math/Util.hpp"
#include "LogFile.hpp"
#include "util/BindMethod.hxx"
#include "util/SpanCast.hxx"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

using std::string_view;

namespace OGNTracking {

static std::string
SanitizeToken(const char *s)
{
  std::string result;
  for (; *s != '\0'; ++s) {
    const char ch = *s;
    if (ch == ' ' || ch == '\t')
      result.push_back('_');
    else
      result.push_back(ch);
  }

  if (result.empty())
    result = "unknown";

  return result;
}

[[gnu::pure]]
static bool
IsCallsignChar(char ch) noexcept
{
  return (ch >= 'A' && ch <= 'Z') ||
    (ch >= '0' && ch <= '9') || ch == '-';
}

[[gnu::pure]]
static std::string
SanitizeLogin(const char *s)
{
  if (s == nullptr)
    return {};

  std::string out;
  out.reserve(OGN::MAX_CALLSIGN_LENGTH);

  for (; *s != '\0' && out.size() < OGN::MAX_CALLSIGN_LENGTH; ++s) {
    char ch = *s;
    if (ch >= 'a' && ch <= 'z')
      ch = char(ch - 'a' + 'A');
    if (IsCallsignChar(ch))
      out.push_back(ch);
  }

  return out;
}

[[gnu::pure]]
static uint16_t
MakeAprsPasscode(string_view login) noexcept
{
  uint16_t hash = 0x73e2;

  const auto dash = login.find('-');
  const auto base = dash == string_view::npos ? login : login.substr(0, dash);

  bool even = true;
  for (char ch : base) {
    if (ch >= 'a' && ch <= 'z')
      ch = char(ch - 'a' + 'A');

    if (even)
      hash ^= uint16_t(static_cast<unsigned char>(ch) << 8);
    else
      hash ^= uint16_t(static_cast<unsigned char>(ch));

    even = !even;
  }

  return hash & 0x7fff;
}

[[gnu::pure]]
static bool
FormatAprsLatitude(Angle latitude, char *buffer, std::size_t size) noexcept
{
  if (size < 10)
    return false;

  double v = std::fabs(latitude.Degrees());
  int degrees = int(v);
  double minutes = (v - degrees) * 60.;
  int minutes_int = int(minutes);
  int hundredths = iround((minutes - minutes_int) * 100.);
  if (hundredths >= 100) {
    hundredths -= 100;
    ++minutes_int;
  }
  if (minutes_int >= 60) {
    minutes_int -= 60;
    ++degrees;
  }

  const char hemi = latitude.Degrees() >= 0 ? 'N' : 'S';
  return std::snprintf(buffer, size, "%02d%02d.%02d%c",
                       degrees, minutes_int, hundredths, hemi) == 8;
}

[[gnu::pure]]
static bool
FormatAprsLongitude(Angle longitude, char *buffer, std::size_t size) noexcept
{
  if (size < 11)
    return false;

  double v = std::fabs(longitude.Degrees());
  int degrees = int(v);
  double minutes = (v - degrees) * 60.;
  int minutes_int = int(minutes);
  int hundredths = iround((minutes - minutes_int) * 100.);
  if (hundredths >= 100) {
    hundredths -= 100;
    ++minutes_int;
  }
  if (minutes_int >= 60) {
    minutes_int -= 60;
    ++degrees;
  }

  const char hemi = longitude.Degrees() >= 0 ? 'E' : 'W';
  return std::snprintf(buffer, size, "%03d%02d.%02d%c",
                       degrees, minutes_int, hundredths, hemi) == 9;
}

static bool
SelectVarioMps(const MoreData &basic, double &vario) noexcept
{
  if (basic.total_energy_vario_available) {
    vario = basic.total_energy_vario;
    return true;
  }

  if (basic.netto_vario_available) {
    vario = basic.netto_vario;
    return true;
  }

  if (basic.noncomp_vario_available) {
    vario = basic.noncomp_vario;
    return true;
  }

  return false;
}

Glue::Glue(EventLoop &_loop) noexcept
  :loop(_loop),
   resolver_handler(*this),
   connector(loop, *this),
   read_event(loop, BIND_THIS_METHOD(OnReadReady)),
   reconnect_timer(loop, BIND_THIS_METHOD(OnReconnectTimer)),
   silence_timer(loop, BIND_THIS_METHOD(OnSilenceTimer))
{
  settings.SetDefaults();
}

Glue::~Glue() noexcept
{
  BeginShutdown();
}

void
Glue::BeginShutdown() noexcept
{
  BlockingCall(loop, [this] {
    shutting_down = true;
    InternalClose();
  });
}

void
Glue::InternalClose() noexcept
{
  reconnect_timer.Cancel();
  resolver.reset();
  CloseConnection();
  cares.reset();
  connected = false;
  login_sent = false;
  login_acknowledged = false;
}

void
Glue::SetSettings(const Settings &_settings) noexcept
{
  BlockingCall(loop, [this, &_settings] {
    if (!shutting_down)
      InternalSetSettings(_settings);
  });
}

void
Glue::InternalSetSettings(const Settings &_settings) noexcept
{
  const bool endpoint_changed =
    !StringIsEqual(settings.host.c_str(), _settings.host.c_str()) ||
    settings.EffectivePort() != _settings.EffectivePort();
  const bool login_changed =
    !StringIsEqual(settings.login.c_str(), _settings.login.c_str()) ||
    settings.flarm_id != _settings.flarm_id;

  settings = _settings;

  if (!settings.enabled) {
    InternalClose();
    warned_missing_flarm = false;
    send_clock.Reset();
    climb_detector.Reset();
    last_climb_fix.reset();
    return;
  }

  if (endpoint_changed || login_changed) {
    InternalClose();
    send_clock.Reset();
  }
}

void
Glue::MaybeConnect() noexcept
{
  if (!settings.enabled || connected || connector.IsPending() ||
      resolver.has_value() || reconnect_timer.IsPending())
    return;

  if (!network_connected)
    return;

  BeginLookup();
}

void
Glue::BeginLookup() noexcept
{
  try {
    /* Android DNS servers belong to the network on which the channel
       was created. Do not retain hotspot DNS after a Wi-Fi handover. */
    cares = std::make_unique<Cares::Channel>(loop);
    LogFormat("OGN push: resolving %s:%u with current network DNS",
              settings.HostCStr(), settings.EffectivePort());
    resolver.emplace(resolver_handler, settings.EffectivePort());
    resolver->Start(*cares, settings.HostCStr());
  } catch (...) {
    LogError(std::current_exception(), "OGN push: DNS initialization failed");
    ScheduleReconnect();
  }
}

void
Glue::TryConnect(std::forward_list<AllocatedSocketAddress> addresses) noexcept
{
  for (AllocatedSocketAddress &a : addresses) {
    if (connector.IsPending())
      connector.Cancel();

    if (connector.Connect(a, CONNECT_TIMEOUT))
      return;
  }

  ScheduleReconnect();
}

void
Glue::CloseConnection() noexcept
{
  silence_timer.Cancel();
  server_activity.Reset();
  read_event.Close();

  if (connector.IsPending())
    connector.Cancel();
}

void
Glue::ScheduleReconnect() noexcept
{
  CloseConnection();
  connected = false;
  login_sent = false;
  login_acknowledged = false;
  reconnect_timer.Schedule(RECONNECT_DELAY);
}

void
Glue::OnReconnectTimer() noexcept
{
  if (!settings.enabled)
    return;

  if (!network_connected)
    return;

  BeginLookup();
}

void
Glue::ServerDataReceived() noexcept
{
  server_activity.Received(std::chrono::steady_clock::now());
  silence_timer.Schedule(ServerActivityClock::TIMEOUT);
}

void
Glue::OnSilenceTimer() noexcept
{
  if (!connected)
    return;

  const auto remaining =
    server_activity.Remaining(std::chrono::steady_clock::now());
  if (remaining > std::chrono::steady_clock::duration::zero()) {
    silence_timer.Schedule(remaining);
    return;
  }

  LogFormat("OGN push: no server data for 60 seconds; reconnecting");
  ScheduleReconnect();
}

void
Glue::OnSocketConnectSuccess(UniqueSocketDescriptor fd) noexcept
{
  reconnect_timer.Cancel();
  LogFormat("OGN push: connected to %s:%u",
            settings.HostCStr(), settings.EffectivePort());
  read_event.Open(fd.Release());
  read_event.ScheduleRead();
  connected = true;
  login_sent = false;
  login_acknowledged = false;
  rx_buffer.clear();
  ServerDataReceived();
}

void
Glue::OnSocketConnectError(std::exception_ptr error) noexcept
{
  LogFormat("OGN push: connect failed: %s",
            GetFullMessage(error).c_str());
  ScheduleReconnect();
}

void
Glue::OnSocketConnectTimeout() noexcept
{
  LogFormat("OGN push: connect timeout");
  ScheduleReconnect();
}

void
Glue::OnReadReady(unsigned events) noexcept
{
  if (events & SocketEvent::HANGUP) {
    ScheduleReconnect();
    return;
  }

  if (events & SocketEvent::ERROR) {
    ScheduleReconnect();
    return;
  }

  std::array<std::byte, 4096> buffer{};
  const ssize_t nbytes =
    read_event.GetSocket().Read(std::span<std::byte>{buffer.data(), buffer.size()});
  if (nbytes <= 0) {
    ScheduleReconnect();
    return;
  }

  ServerDataReceived();
  ConsumeInput({(const char *)buffer.data(), (std::size_t)nbytes});
}

void
Glue::ConsumeInput(string_view chunk) noexcept
{
  if (chunk.empty())
    return;

  if (rx_buffer.size() + chunk.size() > MAX_LINE_LENGTH * 4)
    rx_buffer.clear();

  rx_buffer.append(chunk.data(), chunk.size());

  std::size_t cut = 0;
  while (true) {
    const auto nl = rx_buffer.find('\n', cut);
    if (nl == std::string::npos)
      break;

    string_view line(rx_buffer.data() + cut, nl - cut);
    while (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);

    if (line.starts_with("# logresp")) {
      login_acknowledged = true;
      LogFormat("OGN push: %.*s", int(line.size()), line.data());
    }

    cut = nl + 1;
  }

  if (cut > 0)
    rx_buffer.erase(0, cut);
}

bool
Glue::Send(string_view line) noexcept
{
  if (!connected)
    return false;

  const auto n = read_event.GetSocket().WriteNoWait(AsBytes(line));
  if (n < 0 || std::size_t(n) != line.size()) {
    ScheduleReconnect();
    return false;
  }

  return true;
}

FlarmId
Glue::ResolveFlarmId(const MoreData &basic) const noexcept
{
  if (settings.flarm_id.IsDefined())
    return settings.flarm_id;

  if (basic.flarm.hardware.radio_id.IsDefined())
    return basic.flarm.hardware.radio_id;

  return FlarmId::Undefined();
}

void
Glue::SendLogin(FlarmId flarm_id) noexcept
{
  if (login_sent)
    return;

  std::string login = SanitizeLogin(settings.login.c_str());
  if (login.empty() && flarm_id.IsDefined()) {
    char flarm_hex[16];
    flarm_id.Format(flarm_hex);
    uint32_t value = 0;
    ParseIntegerTo(flarm_hex, value, 16);

    char auto_login[16];
    std::snprintf(auto_login, sizeof(auto_login), "OGN%06X", value & 0xffffffu);
    login = auto_login;
  }

  if (login.empty()) {
    if (!warned_missing_flarm) {
      warned_missing_flarm = true;
      LogFormat("OGN push: no FLARM id available; set one in Services");
    }
    return;
  }

  const uint16_t passcode = MakeAprsPasscode(login);
  const std::string vers = SanitizeToken(XCSoar_Version);

  char line[256];
  const int n = std::snprintf(line, sizeof(line),
                              "user %s pass %u vers XCSoar %s\r\n",
                              login.c_str(), unsigned(passcode), vers.c_str());
  if (n <= 0 || unsigned(n) >= sizeof(line))
    return;

  if (Send({line, std::size_t(n)}))
    login_sent = true;
}

void
Glue::SendPosition(const MoreData &basic, FlarmId flarm_id) noexcept
{
  if (!basic.location_available || !basic.time_available)
    return;

  if (!flarm_id.IsDefined()) {
    if (!warned_missing_flarm) {
      warned_missing_flarm = true;
      LogFormat("OGN push: missing FLARM id; upload suspended");
    }
    return;
  }

  warned_missing_flarm = false;

  const BrokenDateTime stamp = basic.date_time_utc.IsTimePlausible()
    ? basic.date_time_utc
    : BrokenDateTime::NowUTC();

  char lat[16], lon[16];
  if (!FormatAprsLatitude(basic.location.latitude, lat, sizeof(lat)) ||
      !FormatAprsLongitude(basic.location.longitude, lon, sizeof(lon)))
    return;

  unsigned course = 0;
  if (basic.track_available)
    course = basic.track.AsBearing().Degrees();

  unsigned speed_kt = 0;
  if (basic.ground_speed_available) {
    speed_kt = iround(Units::ToUserUnit(basic.ground_speed, Unit::KNOTS));
    if (speed_kt > 999)
      speed_kt = 999;
  }

  int altitude_m = 0;
  bool altitude_valid = false;
  if (basic.baro_altitude_available) {
    altitude_m = iround(basic.baro_altitude);
    altitude_valid = true;
  } else if (basic.gps_altitude_available) {
    altitude_m = iround(basic.gps_altitude);
    altitude_valid = true;
  }

  int altitude_ft = 0;
  if (altitude_valid) {
    altitude_ft = iround(Units::ToUserUnit(double(altitude_m), Unit::FEET));
    altitude_ft = std::clamp(altitude_ft, 0, 999999);
  }

  char climb[32] = "";
  double vario = 0;
  if (SelectVarioMps(basic, vario)) {
    const int climb_fpm =
      iround(Units::ToUserUnit(vario, Unit::FEET_PER_MINUTE));
    std::snprintf(climb, sizeof(climb), " %+dfpm", climb_fpm);
  }

  std::string source = SanitizeLogin(settings.login.c_str());
  if (source.empty()) {
    char flarm_hex[16];
    flarm_id.Format(flarm_hex);
    uint32_t value = 0;
    ParseIntegerTo(flarm_hex, value, 16);

    char auto_login[16];
    std::snprintf(auto_login, sizeof(auto_login), "OGN%06X", value & 0xffffffu);
    source = auto_login;
  }
  if (source.empty())
    return;

  const uint8_t id_meta = uint8_t((1u << 2u) | 2u); /* glider + FLARM */
  const uint32_t id_addr = flarm_id.Value() & 0xffffffu;

  if (altitude_valid) {
    char fixed[512];
    const int m = std::snprintf(
      fixed, sizeof(fixed),
      "%s>XCSOAR:/%02u%02u%02uh%s/%s'%03u/%03u/A=%06d id%02X%06X%s\r\n",
      source.c_str(),
      stamp.hour, stamp.minute, stamp.second,
      lat, lon, course % 360u, speed_kt, altitude_ft,
      unsigned(id_meta), unsigned(id_addr), climb);
    if (m > 0 && unsigned(m) < sizeof(fixed))
      Send({fixed, std::size_t(m)});
    return;
  }

  char line[512];
  const int n = std::snprintf(
    line, sizeof(line),
    "%s>XCSOAR:/%02u%02u%02uh%s/%s'%03u/%03u id%02X%06X%s\r\n",
    source.c_str(),
    stamp.hour, stamp.minute, stamp.second,
    lat, lon, course % 360u, speed_kt,
    unsigned(id_meta), unsigned(id_addr), climb);
  if (n > 0 && unsigned(n) < sizeof(line))
    Send({line, std::size_t(n)});
}

void
Glue::OnTimer(const MoreData &basic, const DerivedInfo &calculated) noexcept
{
  const bool net_connected = GetNetState() != NetState::DISCONNECTED;
  BlockingCall(loop, [this, &basic, &calculated, net_connected] {
    if (!shutting_down) {
      network_connected = net_connected;
      InternalOnTimer(basic, calculated);
    }
  });
}

void
Glue::UpdateClimb(const MoreData &basic, const DerivedInfo &calculated,
                  std::chrono::steady_clock::time_point now) noexcept
{
  if (!basic.alive || !basic.location_available || !basic.location.Check() ||
      !basic.time_available || !basic.gps_altitude_available ||
      !basic.date_time_utc.IsPlausible() || !calculated.flight.flying) {
    climb_detector.Reset();
    last_climb_fix.reset();
    return;
  }

  const auto fix_time = basic.date_time_utc.ToTimePoint();
  if (last_climb_fix && fix_time == *last_climb_fix) {
    if (now - last_climb_fix_received > std::chrono::seconds{15}) {
      climb_detector.Reset();
      last_climb_fix.reset();
    }
    return;
  }

  try {
    climb_detector.Add({fix_time, basic.location, basic.gps_altitude});
    last_climb_fix = fix_time;
    last_climb_fix_received = now;
  } catch (const std::exception &) {
    LogError(std::current_exception(), "OGN push: climb detection failed");
    climb_detector.Reset();
    last_climb_fix.reset();
  }
}

void
Glue::InternalOnTimer(const MoreData &basic,
                       const DerivedInfo &calculated) noexcept
{
  if (!settings.enabled)
    return;

  const auto now = std::chrono::steady_clock::now();
  UpdateClimb(basic, calculated, now);

  if (!network_connected) {
    if (connected || resolver.has_value() || connector.IsPending() ||
        reconnect_timer.IsPending()) {
      LogFormat("OGN push: network unavailable; waiting for connectivity");
      InternalClose();
    }
    return;
  }

  const FlarmId flarm_id = ResolveFlarmId(basic);

  MaybeConnect();
  if (!connected)
    return;

  SendLogin(flarm_id);
  if (!login_sent)
    return;

  if (!send_clock.CheckUpdate(now, basic, calculated.flight.flying,
                              climb_detector.IsClimbing()))
    return;

  SendPosition(basic, flarm_id);
}

void
Glue::ResolverHandler::OnResolverError(std::exception_ptr error) noexcept
{
  parent.resolver.reset();
  LogFormat("OGN push: DNS failed: %s",
            GetFullMessage(error).c_str());
  parent.ScheduleReconnect();
}

} // namespace OGNTracking
