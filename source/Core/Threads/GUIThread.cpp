/*
 * GUIThread.cpp
 *
 *  Created on: 19 Aug 2019
 *      Author: ralim
 */
extern "C" {
#include "FreeRTOSConfig.h"
}
#include "Buttons.hpp"
#include "I2CBB2.hpp"
#include "LIS2DH12.hpp"
#include "MMA8652FC.hpp"
#include "OLED.hpp"
#include "OperatingModeUtilities.h"
#include "OperatingModes.h"
#include "Settings.h"
#include "TipThermoModel.h"
#include "Translation.h"
#include "cmsis_os.h"
#include "configuration.h"
#include "history.hpp"
#include "main.hpp"
#include "power.hpp"
#include "settingsGUI.hpp"
#include "stdlib.h"
#include "string.h"
#include "ui_drawing.hpp"
#ifdef POW_PD
#include "USBPD.h"
#include "pd.h"
#endif

#ifndef HS01_MINIMAL_UI
#define MOVEMENT_INACTIVITY_TIME (60 * configTICK_RATE_HZ)
#define BUTTON_INACTIVITY_TIME   (60 * configTICK_RATE_HZ)
#endif

ButtonState   buttonsAtDeviceBoot;                                      // We record button state at startup, incase of jumping to debug modes
OperatingMode currentOperatingMode = OperatingMode::InitialisationDone; // Current mode we are rendering
guiContext    context;                                                  // Context passed to functions to aid in state during render passes

OperatingMode handle_post_init_state();

#ifdef HS01_MINIMAL_UI
enum class ScreenState : uint8_t { Full = 1, Half = 2, Quarter = 4, Off };
static ScreenState screenState = ScreenState::Full;

static bool isWorkScreen(OperatingMode mode) {
  return mode == OperatingMode::HomeScreen || mode == OperatingMode::Soldering;
}

static ButtonState updateScreenInactivity(ButtonState buttons) {
  static TickType_t stageStart = 0;
  static TickType_t seenMovement = 0;

  const TickType_t now = xTaskGetTickCount();
  const TickType_t movement = lastMovementTime;
  const bool moved = movement != seenMovement;
  seenMovement = movement;
  const bool buttonHeld = getButtonA() || getButtonB();
  const bool pressed = buttonHeld || buttons != BUTTON_NONE;

  const uint16_t dimSetting = getSettingValue(SettingsOptions::DisplayDimTime);
  const TickType_t dimDelay = dimSetting < 6 ? dimSetting * 10 * TICKS_SECOND : (dimSetting - 5) * TICKS_MIN;
  const TickType_t offDelay = getSettingValue(SettingsOptions::DisplayOffTime) * TICKS_MIN;
  const TickType_t elapsed = now - stageStart;
  ScreenState next = screenState;

  // Keep settings and warnings at full brightness. A press overrides simultaneous movement.
  if (pressed || !isWorkScreen(currentOperatingMode)) {
    next = ScreenState::Full;
    stageStart = now;
  } else if (moved) {
    next = ScreenState::Half;
    stageStart = now;
  } else if ((!dimDelay || screenState == ScreenState::Quarter) && offDelay && elapsed >= offDelay) {
    next = ScreenState::Off;
  } else if (dimDelay && elapsed >= dimDelay) {
    if (screenState == ScreenState::Full) {
      next = ScreenState::Half;
    } else if (screenState == ScreenState::Half) {
      next = ScreenState::Quarter;
    }
  }

  if (next != screenState) {
    stageStart = now;
    if (next != ScreenState::Off) {
      const auto brightness = getSettingValue(SettingsOptions::OLEDBrightness);
      OLED::setBrightness(brightness / static_cast<uint8_t>(next));
    }
    OLED::setDisplayState(next == ScreenState::Off ? OLED::DisplayState::OFF : OLED::DisplayState::ON);
    screenState = next;
  }

  // Buttons always pass through, so a press that wakes the screen also acts normally.
  return buttons;
}

static void refreshWorkScreen(OperatingMode drawnMode) {
  static uint8_t previousOffset = 0;
  if (screenState == ScreenState::Off) {
    return;
  }

  uint8_t offset = 0;
  if (drawnMode == currentOperatingMode && isWorkScreen(drawnMode)) {
    constexpr TickType_t shiftInterval = 30 * TICKS_SECOND;
    // Visit (0,0), (1,0), (1,1), (0,1). Each step changes one axis.
    const uint8_t phase = ((xTaskGetTickCount() - context.viewEnterTime) / shiftInterval) % 4;
    offset = phase ^ (phase >> 1);
    OLED::shiftFrame(offset & 1, offset & 2);
  }
  OLED::refresh(offset != previousOffset);
  previousOffset = offset;
}
#endif

OperatingMode guiHandleDraw(void) {
  OLED::clearScreen(); // Clear ready for render pass
  // Read button state
  ButtonState buttons = getButtonState();
#ifdef HS01_MINIMAL_UI
  buttons = updateScreenInactivity(buttons);
#else
  // Enforce screen on if buttons pressed, movement, hot tip etc
  if (buttons != BUTTON_NONE) {
    OLED::setDisplayState(OLED::DisplayState::ON);
  } else {
    // Buttons are none; check if we can sleep display
    uint32_t tipTemp = TipThermoModel::getTipInC();
    if ((tipTemp < 50) && getSettingValue(SettingsOptions::Sensitivity) &&
        (((xTaskGetTickCount() - lastMovementTime) > MOVEMENT_INACTIVITY_TIME) && ((xTaskGetTickCount() - lastButtonTime) > BUTTON_INACTIVITY_TIME))) {
      OLED::setDisplayState(OLED::DisplayState::OFF);
      setStatusLED(LED_OFF);
    } else {
      OLED::setDisplayState(OLED::DisplayState::ON);
    }
    if (currentOperatingMode != OperatingMode::Soldering && currentOperatingMode != OperatingMode::SolderingProfile) {
      // Not in soldering mode, so set this based on temp
      if (tipTemp > 55) {
        setStatusLED(LED_COOLING_STILL_HOT);
      } else {
        setStatusLED(LED_STANDBY);
      }
    }
  }
#endif
  // Dispatch button state to gui mode
  OperatingMode newMode = currentOperatingMode;
  switch (currentOperatingMode) {
  case OperatingMode::StartupWarnings:
    newMode = showWarnings(buttons, &context);
    break;
  case OperatingMode::UsbPDDebug:
#ifdef HAS_POWER_DEBUG_MENU
    newMode = showPDDebug(buttons, &context);
    break;
#else
    newMode = OperatingMode::InitialisationDone;
#endif
#ifdef HS01_MINIMAL_UI
  case OperatingMode::Start:
    if (getSettingValue(SettingsOptions::AutoStartMode) == autoStartMode_t::SOLDER && !isTipDisconnected()) {
      newMode = OperatingMode::Soldering;
    } else {
      newMode = OperatingMode::HomeScreen;
    }
    break;
#else
  case OperatingMode::StartupLogo:
    showBootLogo();
#ifdef BUZZER_STARTUP_CHIRP
    // Short start-up chirp. Done here rather than in postRToSInit(): that runs right before the USB-PD
    // negotiation starts, and delaying it there makes strict sources hard-reset VBUS.
    setBuzzer(true);
    osDelay(TICKS_100MS);
    setBuzzer(false);
#endif

    if (getSettingValue(SettingsOptions::AutoStartMode) == autoStartMode_t::SLEEP) {
      lastMovementTime = lastButtonTime = 0; // We mask the values so that sleep goes until user moves again or presses a button
      newMode                           = OperatingMode::Sleeping;
    } else if (getSettingValue(SettingsOptions::AutoStartMode) == autoStartMode_t::SOLDER) {
      lastMovementTime = lastButtonTime = xTaskGetTickCount(); // Move forward so we dont go to sleep
      newMode                           = OperatingMode::Soldering;
    } else if (getSettingValue(SettingsOptions::AutoStartMode) == autoStartMode_t::ZERO) {
      lastMovementTime = lastButtonTime = 0; // We mask the values so that sleep goes until user moves again or presses a button
      newMode                           = OperatingMode::Hibernating;
    } else {
      newMode = OperatingMode::HomeScreen;
    }

    break;
#endif
  default:
    /* Fallthrough */
  case OperatingMode::HomeScreen:
    newMode = drawHomeScreen(buttons, &context);
    break;
  case OperatingMode::Soldering:
    context.scratch_state.state4 = 0;
    newMode                      = gui_solderingMode(buttons, &context);
    break;
#if !defined(HS01_MINIMAL_UI) || defined(PROFILE_SUPPORT)
  case OperatingMode::SolderingProfile:
    newMode = gui_solderingProfileMode(buttons, &context);
    break;
#endif
#ifndef HS01_MINIMAL_UI
  case OperatingMode::Sleeping:
    newMode = gui_SolderingSleepingMode(buttons, &context);
    break;
#endif
  case OperatingMode::TemperatureAdjust:
    newMode = gui_solderingTempAdjust(buttons, &context);
    break;
  case OperatingMode::DebugMenuReadout:
    newMode = showDebugMenu(buttons, &context);
    break;
  case OperatingMode::CJCCalibration:
    newMode = performCJCC(buttons, &context);
    break;
  case OperatingMode::SettingsMenu:
    newMode = gui_SettingsMenu(buttons, &context);
    break;
  case OperatingMode::InitialisationDone:
    newMode = handle_post_init_state();
    break;
#ifndef HS01_MINIMAL_UI
  case OperatingMode::Hibernating:
    context.scratch_state.state4 = 1;
    gui_SolderingSleepingMode(buttons, &context);
    if (lastButtonTime > 0 || lastMovementTime > 0) {
      newMode = OperatingMode::Soldering;
    }
    break;
#endif
  case OperatingMode::ThermalRunaway:
#ifdef HS01_MINIMAL_UI
    if (buttons != BUTTON_NONE) {
      newMode = OperatingMode::HomeScreen;
    } else {
      OLED::printWholeScreen(translatedString(Tr->WarningThermalRunaway));
    }
#else
    newMode = OperatingMode::HomeScreen;
#endif
    break;
  };
  return newMode;
}
void guiRenderLoop(void) {
#ifdef HS01_MINIMAL_UI
  const OperatingMode drawnMode = currentOperatingMode;
#endif
  OperatingMode newMode = guiHandleDraw(); // This does the screen drawing

  // Post draw we handle any state transitions

  if (newMode != currentOperatingMode) {
    setBuzzer(false); // Ensure buzzer is stopped when changing screen
    context.viewEnterTime = xTaskGetTickCount();
    context.previousMode  = currentOperatingMode;
#ifndef HS01_MINIMAL_UI
    // If the previous mode is the startup logo; we dont want to return to it, but instead dispatch out to either home or soldering
    if (currentOperatingMode == OperatingMode::StartupLogo) {
      if (getSettingValue(SettingsOptions::AutoStartMode)) {
        context.previousMode = OperatingMode::Soldering;
      } else {
        newMode = OperatingMode::HomeScreen;
      }
    }
#endif
    memset(&context.scratch_state, 0, sizeof(context.scratch_state));
    currentOperatingMode = newMode;
  }

#ifdef HS01_MINIMAL_UI
  refreshWorkScreen(drawnMode);
#else
  // If the transition marker is set, we need to make the next draw occur to the secondary buffer so we have something to transition to
  if (context.transitionMode != TransitionAnimation::None) {
    OLED::useSecondaryFramebuffer(true);
    // Now we need to fill the secondary buffer with the _next_ frame to transistion to
    guiHandleDraw();
    OLED::useSecondaryFramebuffer(false);
    // Now dispatch the transition
    switch (context.transitionMode) {
    case TransitionAnimation::Down:
      OLED::transitionScrollDown(context.viewEnterTime);
      break;
    case TransitionAnimation::Left:
      OLED::transitionSecondaryFramebuffer(false, context.viewEnterTime);
      break;
    case TransitionAnimation::Right:
      OLED::transitionSecondaryFramebuffer(true, context.viewEnterTime);
      break;
    case TransitionAnimation::Up:
      OLED::transitionScrollUp(context.viewEnterTime);

    case TransitionAnimation::None:
    default:
      break; // Do nothing on unknown
    }

    context.transitionMode = TransitionAnimation::None; // Clear transition flag
  }
  // Render done, draw it out
  OLED::refresh();
#endif
}

OperatingMode handle_post_init_state() {
#ifdef HAS_POWER_DEBUG_MENU
#ifdef DEBUG_POWER_MENU_BUTTON_B
  if (buttonsAtDeviceBoot == BUTTON_B_LONG || buttonsAtDeviceBoot == BUTTON_B_SHORT) {
#else
  if (buttonsAtDeviceBoot == BUTTON_F_LONG || buttonsAtDeviceBoot == BUTTON_F_SHORT) {
#endif
    buttonsAtDeviceBoot = BUTTON_NONE;
    return OperatingMode::UsbPDDebug;
  }
#endif

  if (getSettingValue(SettingsOptions::CalibrateCJC) > 0) {
    return OperatingMode::CJCCalibration;
  }

  return OperatingMode::StartupWarnings;
}

/* StartGUITask function */
void startGUITask(void const *argument) {
  (void)argument;
  prepareTranslations();

  OLED::initialize(); // start up the LCD
  OLED::setBrightness(getSettingValue(SettingsOptions::OLEDBrightness));
  OLED::setInverseDisplay(getSettingValue(SettingsOptions::OLEDInversion));

#ifndef HS01_MINIMAL_UI
  ui_pre_render_assets();
#endif
  getTipRawTemp(1); // reset filter
  memset(&context, 0, sizeof(context));

  OLED::setRotation(getSettingValue(SettingsOptions::OrientationMode) & 1);

  // Read boot button state
  if (getButtonA()) {
    buttonsAtDeviceBoot = BUTTON_F_LONG;
  }
  if (getButtonB()) {
    buttonsAtDeviceBoot = BUTTON_B_LONG;
  }

  TickType_t startRender = xTaskGetTickCount();
  for (;;) {
    guiRenderLoop();
    resetWatchdog();
    vTaskDelayUntil(&startRender, TICKS_100MS * 4 / 10); // Try and maintain 20-25fps ish update rate, way to fast but if we can its nice
  }
}
