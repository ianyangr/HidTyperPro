#include "cmd_router.h"
#include <ArduinoJson.h>

void CmdRouter::begin(HidEngine& hid, SecurityMgr& security, TransportBle& ble) {
  hid_ = &hid;
  security_ = &security;
  ble_ = &ble;
}

void CmdRouter::publishState(const char* event, const char* reason) {
  const auto s = hid_->snapshot();
  const auto& cfg = security_->config();
  if (!reason[0] && !s.active && !s.restoring && strcmp(event, "state") == 0) reason = s.stopReason;
  char out[384];
  // The SSID is generated in SecurityMgr from the hardware identifier.
  int len = snprintf(out, sizeof(out),
    "{\"type\":\"%s\",\"reason\":\"%s\",\"usb\":%u,\"ledSync\":%u,"
    "\"caps\":%u,\"num\":%u,\"active\":%u,\"paused\":%u,\"ready\":%u,\"restoring\":%u,\"mode\":\"%s\","
    "\"speed\":%u,\"ssid\":\"%s\",\"sn\":\"%s\",\"tx\":%u,\"ver\":\"%s\",\"job\":%lu,\"nextSeq\":%lu}",
    event, reason, s.usbMounted, s.ledSynced, s.capsLock, s.numLock,
    s.active, s.paused, s.ready, s.restoring, s.mode, s.speedIdx, cfg.ssid.c_str(), cfg.serialNumber, cfg.txPowerIdx,
    FW_VERSION, static_cast<unsigned long>(s.job), static_cast<unsigned long>(s.nextSeq));
  if (len > 0 && size_t(len) < sizeof(out)) ble_->broadcastText(out, len);
}

void CmdRouter::publishAck(uint32_t job, uint32_t seq) {
  char out[80];
  const int len = snprintf(out, sizeof(out), "{\"type\":\"ack\",\"job\":%lu,\"seq\":%lu}",
                           static_cast<unsigned long>(job), static_cast<unsigned long>(seq));
  if (len > 0 && size_t(len) < sizeof(out)) ble_->broadcastText(out, len);
}

void CmdRouter::dispatch(const char* data, size_t len) {
  JsonDocument doc;
  if (deserializeJson(doc, data, len, DeserializationOption::NestingLimit(2))) return;

  const char* cmd = doc["cmd"] | "";
  const uint32_t job = doc["job"] | uint32_t(0);
  if (strcmp(cmd, "state") == 0) {
    publishState();
  } else if (strcmp(cmd, "start") == 0) {
    const auto& cfg = security_->config();
    hid_->startSession(job, doc["mode"] | cfg.defaultMode.c_str(), doc["speed"] | cfg.speedIdx);
  } else if (strcmp(cmd, "chunk") == 0 && doc["seq"].is<uint32_t>()) {
    const JsonString text = doc["data"].as<JsonString>();
    if (!text.isNull()) hid_->feedChunk(job, doc["seq"].as<uint32_t>(), text.c_str(), text.size());
  } else if (strcmp(cmd, "finish") == 0) {
    hid_->finish(job);
  } else if (strcmp(cmd, "pause") == 0) {
    hid_->pause(job);
  } else if (strcmp(cmd, "resume") == 0) {
    hid_->resume(job);
  } else if (strcmp(cmd, "stop") == 0) {
    hid_->stopSession(job);
  } else if (strcmp(cmd, "cfg") == 0) {
    if (hid_->isBusy()) { publishState("cfg_error", "busy"); return; }
    const JsonString pass = doc["pass"].as<JsonString>();
    if ((!doc["pass"].isNull() && (pass.isNull() || strlen(pass.c_str()) != pass.size())) ||
        !security_->updateConfig(pass.c_str(), doc["mode"] | static_cast<const char*>(nullptr),
                                 doc["speed"] | -1, doc["tx"] | -1)) {
      publishState("cfg_error", "invalid_config");
      return;
    }
    const auto& cfg = security_->config();
    hid_->setDefaults(cfg.defaultMode.c_str(), cfg.speedIdx);
    ble_->applyTxPower(cfg.txPowerIdx);
    publishState("cfg_saved");
  }
}
