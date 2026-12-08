#pragma once
#include <functional>
#include <Adafruit_NeoPixel.h>
#include "app_config.h"

class HwIo {
public:
  using ButtonCallback = std::function<void()>;

  HwIo();
  bool begin(std::function<bool(uint32_t)> onShortPress, ButtonCallback onDoublePress,
             ButtonCallback onCredentials, ButtonCallback onReset);
  void loop(LedMode mode);
  void triggerErrorFlash(uint32_t durationMs = 1200);
  void showResetColor();
  void feedWatchdog();

private:
  void pollButton();
  void updateLed(LedMode mode);

  Adafruit_NeoPixel rgb_;
  std::function<bool(uint32_t)> onShortPress_;
  ButtonCallback onDoublePress_, onCredentials_, onReset_;
  uint32_t sampledAt_ = 0, downAt_ = 0, lastClick_ = 0;
  bool sampledLow_ = false, btnLow_ = false, clickPending_ = false, resetTriggered_ = false;
  bool watchdogReady_ = false, resetColor_ = false;
  bool errorFlash_ = false;
  uint32_t errorEnds_ = 0, lastLed_ = 0;
};
