#include "hw_io.h"
#include <cmath>
#include <esp_task_wdt.h>

namespace {
constexpr uint32_t DEBOUNCE_MS = 25, DOUBLE_MS = 400, CREDENTIALS_MS = 2000, RESET_MS = 8000;
}

HwIo::HwIo() : rgb_(RGB_COUNT, PIN_RGB, NEO_GRB + NEO_KHZ800) {}

bool HwIo::begin(std::function<bool(uint32_t)> onShortPress, ButtonCallback onDoublePress,
                 ButtonCallback onCredentials, ButtonCallback onReset) {
  onShortPress_ = std::move(onShortPress);
  onDoublePress_ = std::move(onDoublePress);
  onCredentials_ = std::move(onCredentials);
  onReset_ = std::move(onReset);
  pinMode(PIN_BTN, INPUT_PULLUP);
  const bool rgbReady = rgb_.begin();
  rgb_.setBrightness(80);
  rgb_.show();

  const esp_task_wdt_config_t config = {WDT_TIMEOUT_SEC * 1000, 0, true};
  esp_err_t result = esp_task_wdt_reconfigure(&config);
  if (result == ESP_ERR_INVALID_STATE) result = esp_task_wdt_init(&config);
  watchdogReady_ = result == ESP_OK &&
    (esp_task_wdt_status(nullptr) == ESP_OK || esp_task_wdt_add(nullptr) == ESP_OK);
  return watchdogReady_ && rgbReady;
}

void HwIo::feedWatchdog() {
  if (watchdogReady_) esp_task_wdt_reset();
}

void HwIo::triggerErrorFlash(uint32_t durationMs) {
  errorFlash_ = true;
  errorEnds_ = millis() + durationMs;
}

void HwIo::showResetColor() {
  resetColor_ = true;
  rgb_.setPixelColor(0, rgb_.Color(150, 0, 150));
  rgb_.show();
}

void HwIo::loop(LedMode mode) {
  pollButton();
  updateLed(mode);
}

void HwIo::pollButton() {
  const uint32_t now = millis();
  const bool low = digitalRead(PIN_BTN) == LOW;
  if (low != sampledLow_) { sampledLow_ = low; sampledAt_ = now; }

  if (low != btnLow_ && now - sampledAt_ >= DEBOUNCE_MS) {
    btnLow_ = low;
    if (low) {
      downAt_ = now;
      resetTriggered_ = false;
    } else if (!resetTriggered_) {
      const uint32_t held = now - downAt_;
      if (held >= CREDENTIALS_MS) {
        clickPending_ = false;
        if (onCredentials_) onCredentials_();
      } else if (onShortPress_ && onShortPress_(downAt_)) {
        clickPending_ = false;
      } else if (clickPending_ && now - lastClick_ <= DOUBLE_MS) {
        clickPending_ = false;
        if (onDoublePress_) onDoublePress_();
      } else {
        clickPending_ = true;
        lastClick_ = now;
      }
    }
  }
  if (btnLow_ && low && !resetTriggered_ && now - downAt_ >= RESET_MS) {
    resetTriggered_ = true;
    clickPending_ = false;
    if (onReset_) onReset_();
  }
}

void HwIo::updateLed(LedMode mode) {
  const uint32_t now = millis();
  if (resetColor_ || now - lastLed_ < 30) return;
  lastLed_ = now;

  uint32_t color = 0;
  if (errorFlash_ && int32_t(now - errorEnds_) < 0) {
    color = ((now / 120) % 2 == 0) ? rgb_.Color(120, 0, 0) : 0;
  } else {
    errorFlash_ = false;
    switch (mode) {
      case LedMode::DISCONNECTED: {
        const uint8_t b = uint8_t((sin(now / 600.0) + 1.0) * 35.0) + 5;
        color = rgb_.Color(0, 0, b);
        break;
      }
      case LedMode::PAIRING:
        color = ((now / 250) % 2 == 0) ? rgb_.Color(65, 0, 100) : 0;
        break;
      case LedMode::PAUSED: color = rgb_.Color(70, 50, 0); break;
      case LedMode::TYPING: {
        const uint8_t c = uint8_t((sin(now / 220.0) + 1.0) * 45.0) + 10;
        color = rgb_.Color(0, c, c);
        break;
      }
      case LedMode::READY: color = rgb_.Color(0, 55, 10); break;
    }
  }
  rgb_.setPixelColor(0, color);
  rgb_.show();
}
