// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "OGNPushConfigPanel.hpp"
#include "Profile/Keys.hpp"
#include "Language/Language.hpp"
#include "Tracking/Features.hpp"
#include "Tracking/TrackingSettings.hpp"
#include "Widget/RowFormWidget.hpp"
#include "Form/DataField/Boolean.hpp"
#include "Form/DataField/Listener.hpp"
#include "Interface.hpp"
#include "UIGlobals.hpp"
#include "Profile/Profile.hpp"
#include "util/StringStrip.hxx"
#include "FLARM/Id.hpp"

#include <cstring>

#ifdef HAVE_TRACKING

enum ControlIndex {
  OGN_ENABLED,
  OGN_HOST,
  OGN_PORT,
  OGN_LOGIN,
  OGN_FLARM_ID,
};

class OGNPushConfigPanel final
  : public RowFormWidget, DataFieldListener {
public:
  OGNPushConfigPanel()
    :RowFormWidget(UIGlobals::GetDialogLook()) {}

  void SetEnabled(bool enabled);

  void Prepare(ContainerWindow &parent, const PixelRect &rc) noexcept override;
  bool Save(bool &changed) noexcept override;

private:
  void OnModified(DataField &df) noexcept override;
};

void
OGNPushConfigPanel::SetEnabled(bool enabled)
{
  SetRowEnabled(OGN_HOST, enabled);
  SetRowEnabled(OGN_PORT, enabled);
  SetRowEnabled(OGN_LOGIN, enabled);
  SetRowEnabled(OGN_FLARM_ID, enabled);
}

void
OGNPushConfigPanel::OnModified(DataField &df) noexcept
{
  if (IsDataField(OGN_ENABLED, df)) {
    const DataFieldBoolean &dfb = (const DataFieldBoolean &)df;
    SetEnabled(dfb.GetValue());
  }
}

void
OGNPushConfigPanel::Prepare(ContainerWindow &parent,
                            const PixelRect &rc) noexcept
{
  const TrackingSettings &settings =
    CommonInterface::GetComputerSettings().tracking;

  RowFormWidget::Prepare(parent, rc);

  AddBoolean(_("Enable"),
             _("Push own aircraft positions to the configured APRS-IS "
               "server, including simulator and replay positions. Prevent "
               "simulated traffic from reaching live aviation feeds."),
             settings.ogn.enabled, this);

  AddText(_("Server"),
          _("APRS-IS hostname."),
          settings.ogn.host.c_str());
  SetExpertRow(OGN_HOST);

  AddInteger(_("Port"),
             _("APRS-IS TCP port."),
             "%u", "%u", 1, 65535, 1, int(settings.ogn.port));
  SetExpertRow(OGN_PORT);

  AddText(_("Login callsign"),
          _("APRS login callsign/SSID (optional). Leave blank to "
            "generate OGNxxxxxx from FLARM id."),
          settings.ogn.login.c_str());

  char flarm_id_text[16] = "";
  if (settings.ogn.flarm_id.IsDefined())
    settings.ogn.flarm_id.Format(flarm_id_text);

  AddText(C_("Setting", "FLARM ID"),
          _("Hex FLARM / ICAO address used in APRS id field "
            "(e.g. DDA85C). Leave blank to use the device radio id."),
          flarm_id_text);

  SetEnabled(settings.ogn.enabled);
}

bool
OGNPushConfigPanel::Save(bool &_changed) noexcept
{
  bool changed = false;

  TrackingSettings &settings =
    CommonInterface::SetComputerSettings().tracking;

  changed |= SaveValue(OGN_ENABLED, ProfileKeys::OGNPushEnabled,
                       settings.ogn.enabled);


  if (SaveValue(OGN_HOST, ProfileKeys::OGNPushHost, settings.ogn.host)) {
    if (settings.ogn.host.empty())
      settings.ogn.host = OGNTracking::Settings::DEFAULT_HOST;
    changed = true;
  }

  if (SaveValueInteger(OGN_PORT, ProfileKeys::OGNPushPort, settings.ogn.port)) {
    if (settings.ogn.port == 0 || settings.ogn.port > 65535u)
      settings.ogn.port = OGNTracking::Settings::DEFAULT_PORT;
    changed = true;
  }

  changed |= SaveValue(OGN_LOGIN, ProfileKeys::OGNPushLogin,
                       settings.ogn.login);

  StaticString<16> flarm_id_text;
  if (SaveValue(OGN_FLARM_ID, flarm_id_text)) {
    const std::string_view text = Strip(std::string_view{flarm_id_text.c_str()});
    if (text.empty()) {
      if (settings.ogn.flarm_id.IsDefined()) {
        settings.ogn.flarm_id = FlarmId::Undefined();
        Profile::Set(ProfileKeys::OGNPushFlarmId, "");
        changed = true;
      }
    } else {
      char buffer[16];
      if (text.size() < sizeof(buffer)) {
        memcpy(buffer, text.data(), text.size());
        buffer[text.size()] = '\0';

        char *endptr;
        const FlarmId parsed = FlarmId::Parse(buffer, &endptr);
        if (parsed.IsDefined() && endptr != buffer && *endptr == '\0' &&
            parsed != settings.ogn.flarm_id) {
          settings.ogn.flarm_id = parsed;
          char formatted[16];
          parsed.Format(formatted);
          Profile::Set(ProfileKeys::OGNPushFlarmId, formatted);
          changed = true;
        }
      }
    }
  }

  _changed |= changed;
  return true;
}

#endif /* HAVE_TRACKING */

std::unique_ptr<Widget>
CreateOGNPushConfigPanel()
{
#ifdef HAVE_TRACKING
  return std::make_unique<OGNPushConfigPanel>();
#else
  return nullptr;
#endif
}
