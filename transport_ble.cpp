#include "transport_ble.h"
#include <ArduinoJson.h>
#include <esp_random.h>
#include <algorithm>

namespace {
constexpr size_t HEADER = 4;
constexpr uint16_t FINAL = 0x8000;
constexpr uint32_t LINK_MS = 20000;       // 给首次系统配对弹窗预留充足确认时间
constexpr uint32_t AUTH_MS = 18000;
constexpr uint32_t BUTTON_MS = 30000;
constexpr uint32_t CONFIRMED_MS = 10000;
constexpr uint32_t FAIL_HOLD_MS = 350;

bool encryptedLink(const NimBLEConnInfo& conn) {
  return conn.isEncrypted() && conn.getSecKeySize() == 16;
}

uint16_t read16(const uint8_t* data) { return uint16_t(data[0]) | (uint16_t(data[1]) << 8); }

bool due(uint32_t now, uint32_t at) { return static_cast<int32_t>(now - at) >= 0; }
}

void TransportBle::configure(SecurityMgr& security, Action ready, Action lost, Message message) {
  security_ = &security;
  onReady_ = std::move(ready);
  onLost_ = std::move(lost);
  onMessage_ = std::move(message);
}

bool TransportBle::begin() {
  if (server_) return true;
  const auto& cfg = security_->config();
  if (!NimBLEDevice::init(cfg.ssid.c_str())) return false;
  NimBLEDevice::setMTU(247);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  // 开启 Bonding + Secure Connections：同台手机仅首次弹一次配对框，后续全部自动静默加密
  NimBLEDevice::setSecurityAuth(true, false, true);
  applyTxPower(cfg.txPowerIdx);
  server_ = NimBLEDevice::createServer();
  if (!server_) { end(); return false; }
  server_->setCallbacks(this, false);
  server_->advertiseOnDisconnect(false);
  auto* service = server_->createService(BLE_SERVICE_UUID);
  if (!service) { end(); return false; }
  auto* rx = service->createCharacteristic(BLE_CHAR_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC, 244);
  // 去掉 txChar_ 上的 READ_ENC，防止 GATT 发现或订阅阶段提前触发冲突配对；Notify 仍在 encrypted_ 通过后才推送
  txChar_ = service->createCharacteristic(BLE_CHAR_TX_UUID,
    NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ, 244);
  if (!rx || !txChar_) { end(); return false; }
  rx->setCallbacks(this);
  txChar_->setCallbacks(this);
  auto* advertising = NimBLEDevice::getAdvertising();
  advertising->enableScanResponse(true);
  advertising->addServiceUUID(BLE_SERVICE_UUID);
  advertising->setName(cfg.ssid.c_str());
  if (advertising->start()) return true;
  end();
  return false;
}

bool TransportBle::end() {
  if (NimBLEDevice::isInitialized() && !NimBLEDevice::deinit(true)) return false;
  server_ = nullptr;
  txChar_ = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    peer_ = NO_PEER;
    subscribed_ = encrypted_ = rxEnabled_ = authFailed_ = disconnectPending_ = false;
    ++generation_;
    resetRx();
  }
  resetSession();
  return true;
}

void TransportBle::clearBonds() {
  if (NimBLEDevice::isInitialized()) NimBLEDevice::deleteAllBonds();
}

void TransportBle::applyTxPower(uint8_t index) {
  if (NimBLEDevice::isInitialized()) NimBLEDevice::setPower(index == 2 ? 9 : index == 1 ? 3 : 0);
}

void TransportBle::resetRx() {
  rxHead_ = rxCount_ = 0;
  rxFrame_ = lastRxFrame_ = 0;
  rx_[0].len = 0;
}

void TransportBle::onConnect(NimBLEServer* server, NimBLEConnInfo& conn) {
  const uint16_t handle = conn.getConnHandle();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (peer_ == NO_PEER) {
      peer_ = handle;
      mtu_ = 23;
      subscribed_ = rxEnabled_ = authFailed_ = false;
      encrypted_ = encryptedLink(conn);
      connectedAt_ = millis();
      ++generation_;
      resetRx();
      return;
    }
  }
  server->disconnect(handle);
}

void TransportBle::onDisconnect(NimBLEServer*, NimBLEConnInfo& conn, int) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (conn.getConnHandle() != peer_) return;
  peer_ = NO_PEER;
  subscribed_ = encrypted_ = rxEnabled_ = authFailed_ = false;
  disconnectPending_ = true;
  ++generation_;
  resetRx();
}

void TransportBle::onMTUChange(uint16_t mtu, NimBLEConnInfo& conn) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (conn.getConnHandle() == peer_) mtu_ = mtu;
}

void TransportBle::onSubscribe(NimBLECharacteristic* ch, NimBLEConnInfo& conn, uint16_t value) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (ch != txChar_ || conn.getConnHandle() != peer_) return;
  subscribed_ = (value & 1) != 0;
  encrypted_ = encryptedLink(conn);
}

void TransportBle::onAuthenticationComplete(NimBLEConnInfo& conn) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (conn.getConnHandle() != peer_) return;
  encrypted_ = encryptedLink(conn);
  if (!encrypted_) authFailed_ = true;
}

void TransportBle::onWrite(NimBLECharacteristic* ch, NimBLEConnInfo& conn) {
  const auto& value = ch->getValue();
  const uint8_t* bytes = value.data();
  if (value.size() <= HEADER) return;
  const uint16_t frame = read16(bytes);
  const uint16_t flags = read16(bytes + 2);
  const size_t offset = flags & ~FINAL;
  const size_t len = value.size() - HEADER;

  std::lock_guard<std::mutex> lock(mutex_);
  if (conn.getConnHandle() != peer_ || !subscribed_ || !rxEnabled_ ||
      !encrypted_ || !encryptedLink(conn) || frame == 0 || frame == lastRxFrame_) return;
  if (rxCount_ == RX_QUEUE || offset + len > RX_LIMIT) return;
  auto& slot = rx_[(rxHead_ + rxCount_) % RX_QUEUE];
  if (offset == 0 && frame != rxFrame_) {
    rxFrame_ = frame;
    slot.len = 0;
  }
  if (frame != rxFrame_ || slot.len != offset) return;
  memcpy(slot.data + offset, bytes + HEADER, len);
  slot.len += len;
  if (flags & FINAL) {
    slot.data[slot.len] = '\0';
    ++rxCount_;
    lastRxFrame_ = frame;
    rxFrame_ = 0;
  }
}

void TransportBle::resetSession() {
  const bool wasApproved = phase_ == Phase::Confirmed || phase_ == Phase::Ready;
  phase_ = Phase::AwaitingLink;
  txHead_ = txCount_ = txOffset_ = 0;
  txFrame_ = 1;
  txFailures_ = 0;
  pendingEpoch_ = 0;
  subscribedAt_ = 0;
  securityRequested_ = false;
  nonce_[0] = '\0';
  txAt_ = controlAt_ = millis();
  if (wasApproved && onLost_) onLost_();
}

void TransportBle::generateNonce() {
  uint8_t raw[16];
  esp_fill_random(raw, sizeof(raw));
  for (int i = 0; i < 16; ++i) snprintf(nonce_ + i * 2, 3, "%02x", raw[i]);
  nonce_[32] = '\0';
}

void TransportBle::queueAuthChallenge() {
  const auto& cfg = security_->config();
  char buf[192];
  const int len = snprintf(buf, sizeof(buf),
    "{\"type\":\"auth_challenge\",\"sn\":\"%s\",\"ssid\":\"%s\",\"epoch\":%lu,\"nonce\":\"%s\"}",
    cfg.serialNumber, cfg.ssid.c_str(),
    static_cast<unsigned long>(security_->bindEpoch()), nonce_);
  if (len > 0 && size_t(len) < sizeof(buf)) queueText(buf, len);
}

void TransportBle::queueAuthOk() {
  const auto& cfg = security_->config();
  char buf[128];
  const int len = snprintf(buf, sizeof(buf),
    "{\"type\":\"auth_ok\",\"sn\":\"%s\",\"epoch\":%lu}",
    cfg.serialNumber, static_cast<unsigned long>(security_->bindEpoch()));
  if (len > 0 && size_t(len) < sizeof(buf)) queueText(buf, len);
}

void TransportBle::handleAuthMessage(const char* data, size_t len, uint32_t now) {
  JsonDocument doc;
  if (deserializeJson(doc, data, len, DeserializationOption::NestingLimit(2))) return;
  if (strcmp(doc["cmd"] | "", "auth") != 0) return;

  const uint32_t incomingEpoch = doc["epoch"] | uint32_t(0);
  const char* proof = doc["proof"] | "";
  const auto result = security_->verifyAuth(incomingEpoch, proof, nonce_);

  if (result == AuthVerifyResult::OK_EXISTING) {
    nonce_[0] = '\0';
    phase_ = Phase::Confirmed;
    confirmedAt_ = now;
    queueAuthOk();
    controlAt_ = now + 350;
    if (onReady_) onReady_();
    return;
  }

  if (result == AuthVerifyResult::OK_NEW_BIND) {
    nonce_[0] = '\0';
    pendingEpoch_ = incomingEpoch;
    phase_ = Phase::AwaitingButton;
    pairStartedAt_ = controlAt_ = now;
    return;
  }

  const char* reason = "invalid";
  if (result == AuthVerifyResult::EPOCH_REVOKED) reason = "revoked";
  else if (result == AuthVerifyResult::NOT_PROVISIONED) reason = "not_provisioned";

  char failBuf[96];
  const int n = snprintf(failBuf, sizeof(failBuf), "{\"type\":\"auth_fail\",\"reason\":\"%s\"}", reason);
  if (n > 0 && size_t(n) < sizeof(failBuf)) queueText(failBuf, n);
  phase_ = Phase::Failing;
  failAt_ = now + FAIL_HOLD_MS;
}

bool TransportBle::confirmPairing(uint32_t pressedAt) {
  if (phase_ != Phase::AwaitingButton) return false;
  const uint32_t now = millis();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation_ != loopGeneration_ || peer_ == NO_PEER || !subscribed_ || !encrypted_ ||
        now - pairStartedAt_ >= BUTTON_MS || !due(pressedAt, pairStartedAt_)) {
      return true;
    }
  }
  if (pendingEpoch_ > security_->bindEpoch()) {
    if (!security_->commitEpoch(pendingEpoch_)) return true;
  }
  pendingEpoch_ = 0;
  phase_ = Phase::Confirmed;
  confirmedAt_ = now;
  queueAuthOk();
  controlAt_ = now + 350;
  if (onReady_) onReady_();
  return true;
}

void TransportBle::queueText(const char* json, size_t len) {
  if (txCount_ == TX_QUEUE || len > TX_LIMIT) return;
  auto& frame = tx_[(txHead_ + txCount_) % TX_QUEUE];
  memcpy(frame.data, json, len);
  frame.len = len;
  ++txCount_;
}

void TransportBle::broadcastText(const char* json, size_t len) {
  if (phase_ == Phase::Confirmed || phase_ == Phase::Ready) queueText(json, len);
}

void TransportBle::sendFragment(uint16_t handle, uint16_t mtu, uint32_t now) {
  if (!txCount_ || !due(now, txAt_)) return;
  auto& frame = tx_[txHead_];
  uint8_t packet[244];
  const size_t capacity = std::min<size_t>(sizeof(packet), std::max<uint16_t>(mtu, 23) - 3) - HEADER;
  const size_t len = std::min(capacity, frame.len - txOffset_);
  const bool final = txOffset_ + len == frame.len;
  const uint16_t flags = txOffset_ | (final ? FINAL : 0);
  packet[0] = txFrame_;
  packet[1] = txFrame_ >> 8;
  packet[2] = flags;
  packet[3] = flags >> 8;
  memcpy(packet + HEADER, frame.data + txOffset_, len);
  if (txChar_->notify(packet, len + HEADER, handle)) {
    txAt_ = now + 5;
    txOffset_ += len;
    txFailures_ = 0;
    if (!final) return;
  } else {
    txAt_ = now + (15u << txFailures_);
    if (++txFailures_ <= 3) return;
    txFailures_ = 0;
  }
  txHead_ = (txHead_ + 1) % TX_QUEUE;
  --txCount_;
  txOffset_ = 0;
  if (++txFrame_ == 0) ++txFrame_;
}

void TransportBle::loop() {
  if (!server_) return;
  uint16_t handle, mtu;
  uint32_t generation, since;
  bool subscribed, encrypted, authFailed, disconnected;
  Frame<RX_LIMIT> message;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    handle = peer_;
    mtu = mtu_;
    generation = generation_;
    since = connectedAt_;
    subscribed = subscribed_;
    encrypted = encrypted_;
    authFailed = authFailed_;
    disconnected = disconnectPending_;
    disconnectPending_ = false;
    if (rxCount_) {
      auto& slot = rx_[rxHead_];
      message.len = slot.len;
      memcpy(message.data, slot.data, slot.len + 1);
      rxHead_ = (rxHead_ + 1) % RX_QUEUE;
      --rxCount_;
    }
  }
  if (generation != loopGeneration_) {
    loopGeneration_ = generation;
    resetSession();
    message.len = 0;
  }
  if (disconnected && handle == NO_PEER) NimBLEDevice::startAdvertising();
  if (handle == NO_PEER) return;

  if (authFailed) {
    server_->disconnect(handle);
    return;
  }

  const uint32_t now = millis();
  if (phase_ == Phase::AwaitingLink) {
    if (now - since >= LINK_MS) { server_->disconnect(handle); return; }
    if (!subscribed) return;
    if (!encrypted) {
      if (!subscribedAt_) subscribedAt_ = now;
      // 留出 150ms 让已绑定手机优先完成静默重加密；若未加密则由服务端主动触发唯一一次配对请求
      if (!securityRequested_ && now - subscribedAt_ >= 150) {
        securityRequested_ = true;
        NimBLEDevice::startSecurity(handle);
      }
      return;
    }
    generateNonce();
    phase_ = Phase::AwaitingAuth;
    authStartedAt_ = now;
    controlAt_ = now;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (generation_ == generation) rxEnabled_ = true;
    }
  }

  if (phase_ == Phase::Failing) {
    sendFragment(handle, mtu, now);
    if (!txCount_ || due(now, failAt_)) server_->disconnect(handle);
    return;
  }

  if (!subscribed || !encrypted ||
      (phase_ == Phase::AwaitingAuth && now - authStartedAt_ >= AUTH_MS) ||
      (phase_ == Phase::AwaitingButton && now - pairStartedAt_ >= BUTTON_MS) ||
      (phase_ == Phase::Confirmed && now - confirmedAt_ >= CONFIRMED_MS)) {
    server_->disconnect(handle);
    return;
  }

  if (message.len) {
    if (phase_ == Phase::AwaitingAuth) {
      handleAuthMessage(message.data, message.len, now);
    } else if (phase_ == Phase::Confirmed || phase_ == Phase::Ready) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation_ != generation || !rxEnabled_ || !subscribed_ || !encrypted_) return;
      }
      phase_ = Phase::Ready;
      if (onMessage_) onMessage_(message.data, message.len);
    }
  }

  if (!txCount_ && due(now, controlAt_)) {
    if (phase_ == Phase::AwaitingAuth) {
      queueAuthChallenge();
      controlAt_ = now + 2000;
    } else if (phase_ == Phase::AwaitingButton) {
      char wait[72];
      const unsigned seconds = (BUTTON_MS - (now - pairStartedAt_) + 999) / 1000;
      const int len = snprintf(wait, sizeof(wait), "{\"type\":\"pair_wait\",\"seconds\":%u,\"mode\":\"bind\"}", seconds);
      queueText(wait, len);
      controlAt_ = now + 350;
    } else if (phase_ == Phase::Confirmed) {
      queueAuthOk();
      controlAt_ = now + 350;
    }
  }
  sendFragment(handle, mtu, now);
}
