#pragma once
#include <Preferences.h>
#include "app_config.h"

class SecurityMgr {
public:
  bool begin();
  const DeviceConfig& config() const { return cfg_; }

  bool updateConfig(const char* newPass, const char* newMode, int newSpeed, int newTx);
  bool clearAll();
  void printCredentials() const;

  static bool fromHex(const char* text, size_t len, uint8_t* out);

private:
  Preferences prefs_;
  DeviceConfig cfg_;
};
