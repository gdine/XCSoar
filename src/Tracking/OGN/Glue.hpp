// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#pragma once

#include "Settings.hpp"
#include "ReportClock.hpp"
#include "ServerActivityClock.hpp"
#include "CollaborativeFlight/Core.hpp"
#include "event/CoarseTimerEvent.hxx"
#include "event/SocketEvent.hxx"
#include "event/net/ConnectSocket.hxx"
#include "event/net/cares/SimpleResolver.hxx"
#include "net/AllocatedSocketAddress.hxx"
#include "net/UniqueSocketDescriptor.hxx"

#include <forward_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct MoreData;
struct DerivedInfo;
class EventLoop;

namespace OGNTracking {

/**
 * APRS-IS uplink for own-ship OGN-style position reports.
 */
class Glue final : ConnectSocketHandler {
  class ResolverHandler final : public Cares::SimpleHandler {
    Glue &parent;

  public:
    explicit ResolverHandler(Glue &_parent) noexcept
      :parent(_parent) {}

    void OnResolverSuccess(
        std::forward_list<AllocatedSocketAddress> addresses) noexcept override {
      parent.resolver.reset();
      parent.TryConnect(std::move(addresses));
    }

    void OnResolverError(std::exception_ptr error) noexcept override;
  };

  friend class ResolverHandler;

  static constexpr auto CONNECT_TIMEOUT = std::chrono::seconds(15);
  static constexpr auto RECONNECT_DELAY = std::chrono::seconds(25);
  static constexpr std::size_t MAX_LINE_LENGTH = 2048;

  EventLoop &loop;
  std::unique_ptr<Cares::Channel> cares;
  ResolverHandler resolver_handler;
  std::optional<Cares::SimpleResolver> resolver;

  ConnectSocket connector;
  SocketEvent read_event;
  CoarseTimerEvent reconnect_timer;
  CoarseTimerEvent silence_timer;
  ServerActivityClock server_activity;

  Settings settings;
  bool network_connected = true;
  bool connected = false;
  bool login_sent = false;
  bool login_acknowledged = false;
  bool warned_missing_flarm = false;
  bool shutting_down = false;

  ReportClock send_clock;
  CollaborativeFlight::LiveDetector climb_detector;
  std::optional<CollaborativeFlight::Clock::time_point> last_climb_fix;
  std::chrono::steady_clock::time_point last_climb_fix_received;
  std::string rx_buffer;

public:
  explicit Glue(EventLoop &_loop) noexcept;
  ~Glue() noexcept;

  void BeginShutdown() noexcept;
  void SetSettings(const Settings &_settings) noexcept;
  void OnTimer(const MoreData &basic, const DerivedInfo &calculated) noexcept;

private:
  void InternalClose() noexcept;
  void InternalSetSettings(const Settings &_settings) noexcept;
  void InternalOnTimer(const MoreData &basic,
                       const DerivedInfo &calculated) noexcept;
  void UpdateClimb(const MoreData &basic, const DerivedInfo &calculated,
                   std::chrono::steady_clock::time_point now) noexcept;

  void MaybeConnect() noexcept;
  void BeginLookup() noexcept;
  void TryConnect(std::forward_list<AllocatedSocketAddress> addresses) noexcept;

  void CloseConnection() noexcept;
  void ScheduleReconnect() noexcept;
  void OnReconnectTimer() noexcept;
  void OnSilenceTimer() noexcept;
  void ServerDataReceived() noexcept;
  void OnReadReady(unsigned events) noexcept;
  void ConsumeInput(std::string_view chunk) noexcept;

  bool Send(std::string_view line) noexcept;
  void SendLogin(FlarmId flarm_id) noexcept;
  void SendPosition(const MoreData &basic, FlarmId flarm_id) noexcept;

  [[gnu::pure]]
  FlarmId ResolveFlarmId(const MoreData &basic) const noexcept;

  /* ConnectSocketHandler */
  void OnSocketConnectSuccess(UniqueSocketDescriptor fd) noexcept override;
  void OnSocketConnectError(std::exception_ptr error) noexcept override;
  void OnSocketConnectTimeout() noexcept override;
};

} // namespace OGNTracking
