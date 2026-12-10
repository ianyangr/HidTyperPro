#pragma once
#include "hid_engine.h"
#include "transport_ble.h"

class TransportWifi;

class CmdRouter {
public:
  void begin(HidEngine& hid, SecurityMgr& security, TransportBle& ble, TransportWifi& wifi);
  void dispatch(const char* data, size_t len);
  void publishState(const char* event = "state", const char* reason = "");
  void publishHotspotState();
  void publishAck(uint32_t job, uint32_t seq);

private:
  void publishHotspotResult(uint32_t request, const char* reason);

  HidEngine* hid_ = nullptr;
  SecurityMgr* security_ = nullptr;
  TransportBle* ble_ = nullptr;
  TransportWifi* wifi_ = nullptr;
};
