#pragma once
#include <functional>
#include <Adafruit_NeoPixel.h>
#include "app_config.h"

class HwIo {
public:
  using ButtonCallback = std::function<void()>;

  HwIo();
  bool begin(std::function<void(uint32_t)> onShortPress,
             ButtonCallback onCredentials, ButtonCallback onReset);
  void loop(LedMode mode);
  void triggerErrorFlash(uint32_t durationMs = 1200);
  void showResetColor();
  void feedWatchdog();

private:
  void pollButton();
  void updateLed(LedMode mode);

  Adafruit_NeoPixel rgb_;
  std::function<void(uint32_t)> onShortPress_;
  ButtonCallback onCredentials_, onReset_;
  uint32_t sampledAt_ = 0, downAt_ = 0;
  bool sampledLow_ = false, btnLow_ = false, resetTriggered_ = false;
  bool watchdogReady_ = false, resetColor_ = false;
  bool errorFlash_ = false;
  uint32_t errorEnds_ = 0, lastLed_ = 0;
};
