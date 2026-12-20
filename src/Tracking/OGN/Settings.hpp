// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "FLARM/Id.hpp"
#include "util/StaticString.hxx"

namespace OGNTracking {

struct Settings {
  static constexpr const char *DEFAULT_HOST = "monptitpc.myqnapcloud.com";
  static constexpr unsigned DEFAULT_PORT = 14580;

  bool enabled = false;

  /** APRS-IS hostname. */
  StaticString<64> host;

  /** APRS-IS TCP port. */
  unsigned port = DEFAULT_PORT;

  /**
   * APRS login callsign (optional). If empty, a synthetic OGN id is
   * generated from #flarm_id or the device radio id.
   */
  StaticString<16> login;

  /**
   * Optional FLARM / ICAO hex address override used in APRS "id"
   * field and synthetic login generation.
   */
  FlarmId flarm_id = FlarmId::Undefined();

  void SetDefaults() noexcept {
    enabled = false;
    host = DEFAULT_HOST;
    port = DEFAULT_PORT;
    login.clear();
    flarm_id = FlarmId::Undefined();
  }

  [[gnu::pure]]
  const char *HostCStr() const noexcept {
    return host.empty() ? DEFAULT_HOST : host.c_str();
  }

  [[gnu::pure]]
  unsigned EffectivePort() const noexcept {
    return port > 0 && port <= 65535u ? port : DEFAULT_PORT;
  }

  [[gnu::pure]]
  FlarmId GetOwnFlarmId() const noexcept {
    return enabled
      ? FlarmId::FromValue(flarm_id.Value() & 0xffffffu)
      : FlarmId::Undefined();
  }
};

} // namespace OGNTracking
