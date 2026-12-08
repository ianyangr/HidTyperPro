#pragma once
#include <functional>
#include <mutex>
#include <NimBLEDevice.h>
#include "security_mgr.h"

static constexpr const char* BLE_SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
static constexpr const char* BLE_CHAR_RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";
static constexpr const char* BLE_CHAR_TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";

class TransportBle : public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks {
public:
  using Action = std::function<void()>;
  using Message = std::function<void(const char*, size_t)>;

  void configure(const SecurityMgr& security, Action ready, Action lost, Message message);
  bool begin();
  bool end();
  void loop();
  void applyTxPower(uint8_t index);
  void broadcastText(const char* json, size_t len);
  bool waitingForConfirmation() const { return phase_ == Phase::AwaitingButton; }
  bool confirmPairing(uint32_t pressedAt);

private:
  static constexpr uint16_t NO_PEER = BLE_HS_CONN_HANDLE_NONE;
  static constexpr size_t RX_LIMIT = 1280;
  static constexpr size_t TX_LIMIT = 448;
  static constexpr size_t RX_QUEUE = 4;
  static constexpr size_t TX_QUEUE = 12;

  enum class Phase { AwaitingLink, AwaitingButton, Confirmed, Ready };

  template<size_t Limit> struct Frame {
    size_t len = 0;
    char data[Limit + 1];
  };

  void onConnect(NimBLEServer*, NimBLEConnInfo&) override;
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override;
  void onMTUChange(uint16_t mtu, NimBLEConnInfo&) override;
  void onAuthenticationComplete(NimBLEConnInfo&) override;
  void onWrite(NimBLECharacteristic*, NimBLEConnInfo&) override;
  void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t) override;
  void resetRx();
  void resetSession();
  void sendFragment(uint16_t handle, uint16_t mtu, uint32_t now);
  void queueText(const char* json, size_t len);

  const SecurityMgr* security_ = nullptr;
  NimBLEServer* server_ = nullptr;
  NimBLECharacteristic* txChar_ = nullptr;
  Action onReady_, onLost_;
  Message onMessage_;

  // NimBLE callbacks own connection state and assemble bounded RX frames here.
  std::mutex mutex_;
  uint16_t peer_ = NO_PEER, mtu_ = 23;
  uint32_t generation_ = 0, connectedAt_ = 0;
  bool subscribed_ = false, disconnectPending_ = false;
  bool encrypted_ = false, peerApproved_ = false;
  Frame<RX_LIMIT> rx_[RX_QUEUE];
  size_t rxHead_ = 0, rxCount_ = 0;
  uint16_t rxFrame_ = 0, lastRxFrame_ = 0;

  // Physical approval, TX and command dispatch run only on the Arduino loop.
  Phase phase_ = Phase::AwaitingLink;
  uint32_t loopGeneration_ = 0, pairStartedAt_ = 0, confirmedAt_ = 0, controlAt_ = 0, txAt_ = 0;
  Frame<TX_LIMIT> tx_[TX_QUEUE];
  size_t txHead_ = 0, txCount_ = 0, txOffset_ = 0;
  uint16_t txFrame_ = 1;
  uint8_t txFailures_ = 0;
};
