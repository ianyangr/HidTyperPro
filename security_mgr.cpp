#include "security_mgr.h"
#include <bootloader_random.h>
#include <esp_random.h>

bool SecurityMgr::begin() {
  if (!prefs_.begin("typer_cfg", false)) return false;

  const uint64_t mac = ESP.getEfuseMac() & 0xffffffffffffULL;
  if (!mac) return false;
  snprintf(cfg_.serialNumber, sizeof(cfg_.serialNumber), "TP2612%012llX",
           static_cast<unsigned long long>(mac));

  constexpr size_t nameSuffixLength = 5;
  const char* suffix = cfg_.serialNumber + sizeof(cfg_.serialNumber) - 1 - nameSuffixLength;
  cfg_.ssid = String("AirKey-") + suffix;
  cfg_.pass = prefs_.getString("pass", "");
  cfg_.defaultMode = prefs_.getString("mode", "word");
  cfg_.speedIdx = prefs_.getUChar("speed", 1);
  cfg_.txPowerIdx = prefs_.getUChar("tx", 0);
  if (cfg_.speedIdx > 2) cfg_.speedIdx = 1;
  if (cfg_.txPowerIdx > 2) cfg_.txPowerIdx = 0;

  if (cfg_.pass.length() < 8 || cfg_.pass.length() > 63 || cfg_.pass == "12345678") {
    uint64_t random = 0;
    // At boot both radios are off. Enable the internal hardware entropy source.
    bootloader_random_enable();
    esp_fill_random(&random, sizeof(random));
    bootloader_random_disable();
    char pass[17];
    snprintf(pass, sizeof(pass), "%016llx", static_cast<unsigned long long>(random));
    cfg_.pass = pass;
    if (prefs_.putString("pass", cfg_.pass) != cfg_.pass.length()) return false;
  }
  if (prefs_.isKey("ble_key")) prefs_.remove("ble_key"); // Retire the old enrollment secret.
  return true;
}

bool SecurityMgr::updateConfig(const char* pass, const char* mode, int speed, int tx) {
  if (pass) {
    const size_t len = strlen(pass);
    if (len < 8 || len > 63) return false;
    for (size_t i = 0; i < len; ++i) if (pass[i] < 32 || pass[i] > 126) return false;
    if (cfg_.pass != pass) {
      if (prefs_.putString("pass", pass) != len) return false;
      cfg_.pass = pass;
    }
  }
  if (mode && (strcmp(mode, "word") == 0 || strcmp(mode, "win") == 0 || strcmp(mode, "ascii") == 0)) {
    if (cfg_.defaultMode != mode && !prefs_.putString("mode", mode)) return false;
    cfg_.defaultMode = mode;
  }
  if (speed >= 0 && speed <= 2 && speed != cfg_.speedIdx) {
    if (!prefs_.putUChar("speed", speed)) return false;
    cfg_.speedIdx = speed;
  }
  if (tx >= 0 && tx <= 2 && tx != cfg_.txPowerIdx) {
    if (!prefs_.putUChar("tx", tx)) return false;
    cfg_.txPowerIdx = tx;
  }
  return true;
}

bool SecurityMgr::clearAll() { return prefs_.clear(); }

void SecurityMgr::printCredentials() const {
#if ARDUINO_USB_CDC_ON_BOOT && !ARDUINO_USB_MODE
  if (!Serial) return;
  Serial.printf("\n%s\nS/N: %s\nMaintenance Wi-Fi password: %s\n",
                cfg_.ssid.c_str(), cfg_.serialNumber, cfg_.pass.c_str());
#endif
}

bool SecurityMgr::fromHex(const char* text, size_t len, uint8_t* out) {
  if (len % 2) return false;
  auto digit = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < len; i += 2) {
    int hi = digit(text[i]), lo = digit(text[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i / 2] = (hi << 4) | lo;
  }
  return true;
}
