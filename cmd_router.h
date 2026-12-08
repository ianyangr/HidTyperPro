#pragma once
#include "hid_engine.h"
#include "transport_ble.h"

class CmdRouter {
public:
  void begin(HidEngine& hid, SecurityMgr& security, TransportBle& ble);
  void dispatch(const char* data, size_t len);
  void publishState(const char* event = "state", const char* reason = "");
  void publishAck(uint32_t job, uint32_t seq);

private:
  HidEngine* hid_ = nullptr;
  SecurityMgr* security_ = nullptr;
  TransportBle* ble_ = nullptr;
};
