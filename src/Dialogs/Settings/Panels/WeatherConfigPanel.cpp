// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The XCSoar Project

#include "WeatherConfigPanel.hpp"
#include "Profile/Keys.hpp"
#include "Profile/Profile.hpp"
#include "Weather/Settings.hpp"
#include "Weather/Features.hpp"
#include "Widget/RowFormWidget.hpp"
#include "net/http/Features.hpp"
#include "Interface.hpp"
#include "Language/Language.hpp"
#include "UIGlobals.hpp"

#include <string_view>

enum ControlIndex {
#ifdef HAVE_HTTP
  ENABLE_TIM,
#endif
};

class WeatherConfigPanel final
  : public RowFormWidget {
  const bool hotspots;

public:
  explicit WeatherConfigPanel(bool _hotspots = false)
    :RowFormWidget(UIGlobals::GetDialogLook()), hotspots(_hotspots) {}

public:
  void Prepare(ContainerWindow &parent, const PixelRect &rc) noexcept override;
  bool Save(bool &changed) noexcept override;
};

void
WeatherConfigPanel::Prepare(ContainerWindow &parent,
                            const PixelRect &rc) noexcept
{
#if defined(HAVE_PCMET) || defined(HAVE_HTTP)
  const auto &settings = CommonInterface::GetComputerSettings().weather;
#endif

  RowFormWidget::Prepare(parent, rc);

#ifdef HAVE_HTTP
  if (hotspots) {
    AddBoolean(_("Hotspots"),
               _("Experimental: download historical hotspots within 100 km "
                 "in FLY or Condor mode. Uses XCSoar's wind when available; "
                 "FLY falls back to Open-Meteo wind at 120 m. "
                 "Condor uses its simulated date/time. "
                 "Selects the next two hours and refreshes hourly or "
                 "after travelling 50 km. "
                 "The flight position is sent to the data providers."),
               settings.enable_hotspots);
    AddMultiLine(_("Thermal Information Map (thermalmap.info), ODbL data; "
                   "wind forecasts by Open-Meteo (open-meteo.com), "
                   "CC BY 4.0. Historical hotspots are not a forecast "
                   "of active thermals."));
  } else
    AddBoolean(_("Thermal Information Map"),
               _("Show thermal locations downloaded from Thermal Information Map (thermalmap.info)."),
               settings.enable_tim);
#endif
}

bool
WeatherConfigPanel::Save(bool &_changed) noexcept
{
  bool changed = false;

#if defined(HAVE_PCMET) || defined(HAVE_HTTP)
  auto &settings = CommonInterface::SetComputerSettings().weather;
#endif

#ifdef HAVE_HTTP
  if (hotspots)
    changed |= SaveValue(ENABLE_TIM, ProfileKeys::EnableHotspots,
                         settings.enable_hotspots);
  else
    changed |= SaveValue(ENABLE_TIM, ProfileKeys::EnableThermalInformationMap,
                         settings.enable_tim);
#endif

  _changed |= changed;
  return true;
}

std::unique_ptr<Widget>
CreateWeatherConfigPanel()
{
  return std::make_unique<WeatherConfigPanel>();
}

std::unique_ptr<Widget>
CreateHotspotsConfigPanel()
{
  return std::make_unique<WeatherConfigPanel>(true);
}
