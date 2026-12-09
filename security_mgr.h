#pragma once
#include <Preferences.h>
#include "app_config.h"

enum class AuthVerifyResult : uint8_t {
  OK_EXISTING = 0,  // 老主人日常重连：免按 BOOT 键直接放行
  OK_NEW_BIND,      // 首次绑定或换新主人：需按 BOOT 键确认后再持久化新 epoch
  NOT_PROVISIONED,
  EPOCH_REVOKED,    // 旧主人凭证已被新代数吊销
  INVALID_PROOF
};

class SecurityMgr {
public:
  bool begin();
  const DeviceConfig& config() const { return cfg_; }

  bool updateConfig(const char* newPass, const char* newMode, int newSpeed, int newTx);
  bool clearAll(); // 仅清空用户配置 typer_cfg，绝不抹除 factory 分区
  void printCredentials() const;

  // 出厂分区与离线 HMAC-SHA256 鉴权
  bool             provisionFactory(const char* sn, const char* kDev);
  bool             isProvisioned() const { return provisioned_; }
  uint32_t         bindEpoch() const { return bindEpoch_; }
  AuthVerifyResult verifyAuth(uint32_t incomingEpoch, const char* proofHex, const char* nonceHex) const;
  bool             commitEpoch(uint32_t newEpoch);

  static bool fromHex(const char* text, size_t len, uint8_t* out);

private:
  bool   loadFactory();
  String hmacSha256Hex(const String& key, const String& msg) const;
  bool   constantTimeEq(const String& a, const char* b, size_t bLen) const;

  Preferences  prefs_;
  DeviceConfig cfg_;

  bool     provisioned_ = false;
  String   kDev_;
  uint32_t bindEpoch_   = 0;
};
