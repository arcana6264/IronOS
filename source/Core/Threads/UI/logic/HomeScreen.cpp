
#include "Buttons.hpp"
#include "OperatingModes.h"
#include "ui_drawing.hpp"

bool showExitMenuTransition = false;

OperatingMode handleHomeButtons(const ButtonState buttons, guiContext *cxt) {
  if (buttons != BUTTON_NONE && cxt->scratch_state.state1 == 0) {
    return OperatingMode::HomeScreen; // Ignore button press
  } else {
    cxt->scratch_state.state1 = 1;
  }
  switch (buttons) {
  case BUTTON_NONE:
    // Do nothing
    break;
  case BUTTON_BOTH:
    break;

  case BUTTON_B_LONG:
#ifndef HS01_MINIMAL_UI
    cxt->transitionMode = TransitionAnimation::Down;
#endif
    return OperatingMode::DebugMenuReadout;
    break;
  case BUTTON_F_LONG:
#ifdef PROFILE_SUPPORT
    if (!isTipDisconnected()) {
      cxt->transitionMode = TransitionAnimation::Left;
      return OperatingMode::SolderingProfile;
    } else {
      return OperatingMode::HomeScreen;
    }
#else
#ifndef HS01_MINIMAL_UI
    cxt->transitionMode = TransitionAnimation::Left;
#endif
    return OperatingMode::TemperatureAdjust;
#endif
    break;
  case BUTTON_F_SHORT:
    if (!isTipDisconnected()) {
#ifndef HS01_MINIMAL_UI
      bool detailedView   = getSettingValue(SettingsOptions::DetailedIDLE) && getSettingValue(SettingsOptions::DetailedSoldering);
      cxt->transitionMode = detailedView ? TransitionAnimation::None : TransitionAnimation::Left;
#endif
      return OperatingMode::Soldering;
    }
    break;
  case BUTTON_B_SHORT:
#ifndef HS01_MINIMAL_UI
    cxt->transitionMode = TransitionAnimation::Right;
#endif
    return OperatingMode::SettingsMenu;
    break;
  default:
    break;
  }
  return OperatingMode::HomeScreen;
}

OperatingMode drawHomeScreen(const ButtonState buttons, guiContext *cxt) {

  currentTempTargetDegC = 0; // ensure tip is off
  getInputVoltageX10(getSettingValue(SettingsOptions::VoltageDiv), 0);
#ifdef HS01_MINIMAL_UI
  const bool tipPresent = !isTipDisconnected();
  const auto tipTempC   = TipThermoModel::getTipInC();
  const bool flipped    = OLED::getRotation();
  // Keep the right and bottom edges clear for the display shift.
  constexpr uint8_t left = 1, right = 102, footer = 22;
  if (tipPresent) {
    OLED::setCursor(flipped ? right : left, footer);
    OLED::print(translatedString(Tr->MinimalHeatAction), FontStyle::TINY);
  }
  OLED::setCursor(flipped ? left : right, footer);
  OLED::print(translatedString(Tr->MinimalMenuAction), FontStyle::TINY);

  OLED::setCursor(left, 0);
  if (!tipPresent) {
    OLED::print(translatedString(Tr->MinimalNoTipStatus), FontStyle::SMALL);
  } else if (tipTempC >= 50) {
    OLED::print(translatedString(Tr->MinimalHotStatus), FontStyle::SMALL);
    OLED::setCursor(33, 0);
    OLED::printNumber(getSettingValue(SettingsOptions::TemperatureInF) ? TipThermoModel::getTipInF() : tipTempC, 3, FontStyle::SMALL);
    OLED::printSymbolDeg(FontStyle::SMALL);
  }
#else
  uint32_t tipTemp = TipThermoModel::getTipInC();

  // Setup LCD Cursor location
  if (OLED::getRotation()) {
    OLED::setCursor(50, 0);
  } else {
    OLED::setCursor(-1, 0);
  }
  if (getSettingValue(SettingsOptions::DetailedIDLE)) {
    ui_draw_homescreen_detailed(tipTemp);
  } else {
    ui_draw_homescreen_simplified(tipTemp);
  }
#endif
  return handleHomeButtons(buttons, cxt);
}
