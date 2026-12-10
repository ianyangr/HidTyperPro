#include "transport_wifi.h"
#include <WiFi.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <mbedtls/pk.h>
#include <psa/crypto.h>
#include "web_ui.h"

#if __has_include("ota_public_key.h")
#include "ota_public_key.h"
#else
static constexpr char OTA_PUBLIC_KEY[] = "";
#endif

namespace {
constexpr uint32_t WINDOW_MS = 10 * 60 * 1000;
constexpr uint32_t UPLOAD_IDLE_MS = 15000;
constexpr auto LOG_TAG = "typer-ota";

bool due(uint32_t now, uint32_t at) { return int32_t(now - at) >= 0; }

bool trustedDigest(const String& digest, const String& signature) {
  uint8_t hash[32], der[72];
  if (digest.length() != 64 || signature.length() < 16 || signature.length() > 2 * sizeof(der) ||
      !SecurityMgr::fromHex(digest.c_str(), digest.length(), hash) ||
      !SecurityMgr::fromHex(signature.c_str(), signature.length(), der) ||
      psa_crypto_init() != PSA_SUCCESS) return false;
  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  const bool ok = mbedtls_pk_parse_public_key(&key,
      reinterpret_cast<const uint8_t*>(OTA_PUBLIC_KEY), sizeof(OTA_PUBLIC_KEY)) == 0 &&
    mbedtls_pk_can_do_psa(&key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), PSA_KEY_USAGE_VERIFY_HASH) && mbedtls_pk_get_bitlen(&key) == 256 &&
    mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, sizeof(hash), der, signature.length() / 2) == 0;
  mbedtls_pk_free(&key);
  return ok;
}
}

// Override Arduino's early confirmation so the application's startup checks run first.
extern "C" bool verifyRollbackLater() { return true; }

void TransportWifi::confirmBoot(bool healthy) {
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK) return;
  if (state == ESP_OTA_IMG_NEW) {
    ESP_LOGE(LOG_TAG, "Bootloader did not transition the OTA image to pending verification");
    return;
  }
  if (state != ESP_OTA_IMG_PENDING_VERIFY) return;
  if (healthy && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) return;
  ESP_LOGE(LOG_TAG, "Boot self-test or confirmation failed");
  esp_ota_mark_app_invalid_rollback_and_reboot();
  ESP.restart();
}

TransportWifi::TransportWifi() : server_(80) {}

void TransportWifi::configure() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF);

  server_.on("/", HTTP_GET, [](AsyncWebServerRequest* req) {
    auto* response = req->beginResponse(200, "text/html; charset=utf-8", WEB_UI_HTML);
    response->addHeader("Cache-Control", "no-store");
    req->send(response);
  });
  server_.on("/info", HTTP_GET, [this](AsyncWebServerRequest* req) {
    std::lock_guard<std::mutex> lock(mutex_);
    const String json = "{\"ver\":\"" + String(FW_VERSION) + "\",\"ssid\":\"" + ssid_ + "\",\"sn\":\"" + serialNumber_ + "\"}";
    req->send(200, "application/json; charset=utf-8", json);
  });
  server_.on("/ota", HTTP_POST,
    [this](AsyncWebServerRequest* req) { complete(req); }, nullptr,
    [this](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total) {
      receive(req, data, len, index, total);
    });
  server_.onNotFound([](AsyncWebServerRequest* req) {
    req->redirect("http://192.168.4.1/");
  });
}

bool TransportWifi::start(const DeviceConfig& cfg) {
  if (active_) return true;
  if (!WiFi.mode(WIFI_AP) || !WiFi.softAP(cfg.ssid.c_str(), cfg.pass.c_str())) {
    WiFi.mode(WIFI_OFF);
    return false;
  }
  WiFi.setTxPower(cfg.txPowerIdx == 2 ? WIFI_POWER_11dBm : WIFI_POWER_5dBm);
  if (!dns_.start(53, "*", WiFi.softAPIP())) {
    WiFi.mode(WIFI_OFF);
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ssid_ = cfg.ssid;
    memcpy(serialNumber_, cfg.serialNumber, sizeof(serialNumber_));
    closesAt_ = millis() + WINDOW_MS;
    active_ = true;
  }
  server_.begin();
  return true;
}

void TransportWifi::cancelUpload() {
  if (Update.isRunning()) Update.abort();
  owner_ = nullptr;
  expected_ = written_ = 0;
}

void TransportWifi::receive(AsyncWebServerRequest* req, uint8_t* data, size_t len,
                            size_t offset, size_t total) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!active_ || rebootPending_ || due(millis(), closesAt_) || !len) return;
  if (offset == 0) {
    if (owner_) { req->setAttribute("ota_status", 409L); return; }
    if (!OTA_PUBLIC_KEY[0]) { req->setAttribute("ota_status", 503L); return; }
    const auto* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot || total < sizeof(esp_image_header_t) || total > slot->size ||
        total != req->contentLength()) {
      req->setAttribute("ota_status", 413L);
      return;
    }
    if (req->contentType() != "application/octet-stream" || data[0] != ESP_IMAGE_HEADER_MAGIC) {
      req->setAttribute("ota_status", 415L);
      return;
    }
    const auto* hash = req->getHeader("X-Image-SHA256");
    const auto* signature = req->getHeader("X-Image-Signature");
    if (!hash || !signature || !trustedDigest(hash->value(), signature->value())) {
      req->setAttribute("ota_status", 403L);
      return;
    }
    if (!Update.begin(total, U_FLASH) || !Update.setSHA256(hash->value().c_str())) {
      cancelUpload();
      req->setAttribute("ota_status", 500L);
      return;
    }
    owner_ = req;
    expected_ = total;
    req->onDisconnect([this, req]() {
      std::lock_guard<std::mutex> lock(mutex_);
      if (owner_ == req) cancelUpload();
    });
  }
  if (owner_ != req) return;
  if (offset != written_ || total != expected_ || len > expected_ - written_ ||
      Update.write(data, len) != len) {
    req->setAttribute("ota_status", 422L);
    cancelUpload();
    return;
  }
  written_ += len;
  lastWrite_ = millis();
}

void TransportWifi::complete(AsyncWebServerRequest* req) {
  long status = req->getAttribute("ota_status", 400L);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ == req) {
      if (active_ && !due(millis(), closesAt_) && written_ == expected_ && Update.end()) {
        status = 200;
        rebootPending_ = true;
        rebootAt_ = millis() + 750;
      } else {
        status = 422;
      }
      cancelUpload();
    }
  }
  const char* message;
  switch (status) {
    case 200: message = "OK"; break;
    case 403: message = "Firmware signature verification failed"; break;
    case 409: message = "Another update is in progress"; break;
    case 413: message = "Image does not fit the OTA partition"; break;
    case 415: message = "Expected a signed ESP32 application image"; break;
    case 422: message = "Upload incomplete or image verification failed"; break;
    case 503: message = "OTA public key is not configured"; break;
    default: message = "Update unavailable or upload invalid"; break;
  }
  req->send(status, "text/plain; charset=utf-8", message);
}

bool TransportWifi::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (rebootPending_) return false;
    if (!active_) return true;
    active_ = false;
    cancelUpload();
  }
  stopNetwork();
  return true;
}

void TransportWifi::stopNetwork() {
  dns_.stop();
  server_.end();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

bool TransportWifi::loop() {
  if (!active_) return false;
  bool close = false, reboot = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint32_t now = millis();
    if (owner_ && now - lastWrite_ >= UPLOAD_IDLE_MS) cancelUpload();
    reboot = rebootPending_ && due(now, rebootAt_);
    close = reboot || (!rebootPending_ && due(now, closesAt_));
    if (close) {
      active_ = false;
      cancelUpload();
    }
  }
  if (close) stopNetwork();
  else dns_.processNextRequest();
  if (reboot) ESP.restart();
  return close;
}
