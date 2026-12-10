#pragma once
#include <mutex>
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include "security_mgr.h"

class TransportWifi {
public:
  TransportWifi();
  void configure();
  bool start(const DeviceConfig& cfg);
  bool stop();
  bool loop(); // True when the maintenance hotspot closes.
  bool active() const { return active_; }
  static void confirmBoot(bool healthy);

private:
  void receive(AsyncWebServerRequest*, uint8_t*, size_t len, size_t offset, size_t total);
  void complete(AsyncWebServerRequest*);
  void cancelUpload();
  void stopNetwork();

  DNSServer dns_;
  AsyncWebServer server_;
  std::mutex mutex_;
  bool active_ = false, rebootPending_ = false;
  uint32_t closesAt_ = 0, rebootAt_ = 0, lastWrite_ = 0;
  AsyncWebServerRequest* owner_ = nullptr;
  size_t expected_ = 0, written_ = 0;
  String ssid_;
  char serialNumber_[19]{};
};
