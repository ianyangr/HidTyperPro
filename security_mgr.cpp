#include "security_mgr.h"
#include <bootloader_random.h>
#include <esp_random.h>
#include <psa/crypto.h>

static constexpr const char* FACTORY_NS = "factory";
static constexpr const char* DEV_FALLBACK_KEY = "DEV_ONLY_REPLACE_IN_PRODUCTION_32B_SECRET_KEY";

bool SecurityMgr::begin() {
  if (!prefs_.begin("typer_cfg", false)) return false;

  const uint64_t mac = ESP.getEfuseMac() & 0xffffffffffffULL;
  if (!mac) return false;
  snprintf(cfg_.serialNumber, sizeof(cfg_.serialNumber), "TP2612%012llX",
           static_cast<unsigned long long>(mac));

  loadFactory();

  constexpr size_t nameSuffixLength = 5;
  const size_t snLen = strlen(cfg_.serialNumber);
  const char* suffix = snLen >= nameSuffixLength ? (cfg_.serialNumber + snLen - nameSuffixLength) : cfg_.serialNumber;
  cfg_.ssid = String("AirKey-") + suffix;
  cfg_.pass = prefs_.getString("pass", "");
  cfg_.defaultMode = prefs_.getString("mode", "word");
  cfg_.speedIdx = prefs_.getUChar("speed", 1);
  cfg_.txPowerIdx = prefs_.getUChar("tx", 0);
  if (cfg_.speedIdx > 2) cfg_.speedIdx = 1;
  if (cfg_.txPowerIdx > 2) cfg_.txPowerIdx = 0;

  if (cfg_.pass.length() < 8 || cfg_.pass.length() > 63 || cfg_.pass == "12345678") {
    uint64_t random = 0;
    bootloader_random_enable();
    esp_fill_random(&random, sizeof(random));
    bootloader_random_disable();
    char pass[17];
    snprintf(pass, sizeof(pass), "%016llx", static_cast<unsigned long long>(random));
    cfg_.pass = pass;
    if (prefs_.putString("pass", cfg_.pass) != cfg_.pass.length()) return false;
  }
  if (prefs_.isKey("ble_key")) prefs_.remove("ble_key");
  return true;
}

bool SecurityMgr::loadFactory() {
  Preferences f;
  if (f.begin(FACTORY_NS, true)) {
    const String sn = f.getString("sn", "");
    const String k = f.getString("k_dev", "");
    const uint32_t ep = f.getUInt("epoch", 0);
    f.end();

    if (sn.length() >= 16 && sn.length() <= 18) {
      strncpy(cfg_.serialNumber, sn.c_str(), sizeof(cfg_.serialNumber) - 1);
      cfg_.serialNumber[sizeof(cfg_.serialNumber) - 1] = '\0';
    }
    bindEpoch_ = ep;
    if (k.length() >= 16) {
      kDev_ = k;
      provisioned_ = true;
      return true;
    }
  }

#if ALLOW_DEV_FACTORY_FALLBACK
  kDev_ = DEV_FALLBACK_KEY;
  provisioned_ = true;
  return true;
#else
  provisioned_ = false;
  return false;
#endif
}

bool SecurityMgr::provisionFactory(const char* sn, const char* kDev) {
  if (!sn || !kDev) return false;
  const size_t snLen = strlen(sn);
  const size_t kLen = strlen(kDev);
  if (snLen < 16 || snLen > 18 || kLen < 16) return false;

  Preferences f;
  if (!f.begin(FACTORY_NS, false)) return false;
  const bool ok = f.putString("sn", sn) == snLen &&
                  f.putString("k_dev", kDev) == kLen &&
                  f.putUInt("epoch", 0) == 4;
  f.end();
  if (!ok) return false;

  strncpy(cfg_.serialNumber, sn, sizeof(cfg_.serialNumber) - 1);
  cfg_.serialNumber[sizeof(cfg_.serialNumber) - 1] = '\0';
  kDev_ = kDev;
  bindEpoch_ = 0;
  provisioned_ = true;
  return true;
}

bool SecurityMgr::commitEpoch(uint32_t newEpoch) {
  if (newEpoch <= bindEpoch_) return true;
  Preferences f;
  if (!f.begin(FACTORY_NS, false)) return false;
  const bool ok = f.putUInt("epoch", newEpoch) == 4;
  f.end();
  if (ok) bindEpoch_ = newEpoch;
  return ok;
}

String SecurityMgr::hmacSha256Hex(const String& key, const String& msg) const {
  if (psa_crypto_init() != PSA_SUCCESS) return {};

  constexpr psa_algorithm_t algorithm = PSA_ALG_HMAC(PSA_ALG_SHA_256);
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
  psa_set_key_algorithm(&attributes, algorithm);

  mbedtls_svc_key_id_t keyId = MBEDTLS_SVC_KEY_ID_INIT;
  const psa_status_t imported = psa_import_key(&attributes,
    reinterpret_cast<const uint8_t*>(key.c_str()), key.length(), &keyId);
  if (imported != PSA_SUCCESS) return {};

  uint8_t out[32];
  size_t outLen = 0;
  const psa_status_t computed = psa_mac_compute(keyId, algorithm,
    reinterpret_cast<const uint8_t*>(msg.c_str()), msg.length(), out, sizeof(out), &outLen);
  const psa_status_t destroyed = psa_destroy_key(keyId);
  if (computed != PSA_SUCCESS || outLen != sizeof(out) || destroyed != PSA_SUCCESS) return {};

  char hex[65];
  for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", out[i]);
  hex[64] = '\0';
  return String(hex);
}

bool SecurityMgr::constantTimeEq(const String& a, const char* b, size_t bLen) const {
  if (!b || a.length() != bLen) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < bLen; ++i) {
    char c = b[i];
    if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
    diff |= static_cast<uint8_t>(a[i]) ^ static_cast<uint8_t>(c);
  }
  return diff == 0;
}

AuthVerifyResult SecurityMgr::verifyAuth(uint32_t incomingEpoch, const char* proofHex, const char* nonceHex) const {
  if (!provisioned_) return AuthVerifyResult::NOT_PROVISIONED;
  if (!proofHex || !nonceHex || strlen(proofHex) != 64 || !nonceHex[0]) return AuthVerifyResult::INVALID_PROOF;
  if (incomingEpoch == 0 || incomingEpoch < bindEpoch_) return AuthVerifyResult::EPOCH_REVOKED;

  const String sessionKey = hmacSha256Hex(kDev_, String(cfg_.serialNumber) + "|" + String(incomingEpoch));
  if (sessionKey.length() != 64) return AuthVerifyResult::INVALID_PROOF;
  const String expected = hmacSha256Hex(sessionKey, String(nonceHex));
  if (!constantTimeEq(expected, proofHex, 64)) return AuthVerifyResult::INVALID_PROOF;

  return (incomingEpoch > bindEpoch_) ? AuthVerifyResult::OK_NEW_BIND : AuthVerifyResult::OK_EXISTING;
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

// 仅清空用户配置，保留 factory 分区的序列号、根密钥与绑定代数
bool SecurityMgr::clearAll() { return prefs_.clear(); }

void SecurityMgr::printCredentials() const {
#if ARDUINO_USB_CDC_ON_BOOT && !ARDUINO_USB_MODE
  if (!Serial) return;
  Serial.printf("\n%s\nS/N: %s\nBind Epoch: %lu\nMaintenance Wi-Fi password: %s\n",
                cfg_.ssid.c_str(), cfg_.serialNumber,
                static_cast<unsigned long>(bindEpoch_), cfg_.pass.c_str());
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
