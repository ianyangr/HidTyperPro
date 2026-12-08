#pragma once
#include <atomic>
#include <functional>
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "app_config.h"

struct HidSnapshot {
  bool usbMounted, ledSynced, capsLock, numLock, active, paused, ready, restoring;
  const char* mode;
  const char* stopReason;
  uint8_t speedIdx;
  uint32_t job, nextSeq;
};

class HidEngine {
public:
  static constexpr size_t MAX_CHUNK = 512;
  using AckCallback = std::function<void(uint32_t job, uint32_t seq)>;
  using EventCallback = std::function<void(const char* event, const char* reason)>;

  bool begin(const char* mode, uint8_t speed, AckCallback onAck,
             EventCallback onEvent, std::function<void()> onAlert);
  void loop();

  // Command handlers and snapshots run on the Arduino loop, including BLE dispatch.
  void startSession(uint32_t job, const char* mode, uint8_t speed);
  void feedChunk(uint32_t job, uint32_t seq, const char* data, size_t len);
  void pause(uint32_t job);
  void resume(uint32_t job);
  void finish(uint32_t job);
  void stopSession(uint32_t job);
  void abort(const char* reason, bool alert);
  void setDefaults(const char* mode, uint8_t speed);

  bool isActive() const { return phase_ == Phase::Preparing || phase_ == Phase::Active; }
  bool isBusy() const { return phase_ != Phase::Idle || (usbMounted_ && releasePending_); }
  LedMode currentLedMode() const;
  HidSnapshot snapshot() const;

private:
  enum class Phase { Idle, Preparing, Active, Restoring };
  struct Step { uint8_t modifiers, key; uint16_t wait; };
  enum Mode { Word, Win, Ascii };

  static void onLed(void* arg, esp_event_base_t base, int32_t id, void* data);
  void report(const char* event, const char* reason = "");
  bool send(uint8_t modifiers, uint8_t key);
  void add(uint8_t modifiers, uint8_t key, uint16_t wait);
  void tap(uint8_t key, uint16_t hold, uint16_t gap, uint8_t modifiers = 0);
  void stepLocks(uint32_t now);
  void stopComplete();
  void planCharacter();
  void clearSteps();
  bool validated(const char* data, size_t len) const;

  USBHIDKeyboard keyboard_;
  AckCallback onAck_;
  EventCallback onEvent_;
  std::function<void()> onAlert_;
  // Low bits hold the latest LED report, high bits count reports.
  std::atomic<uint32_t> ledReport_{0};
  uint32_t publishedLed_ = 0;
  bool usbMounted_ = false, releasePending_ = false;

  Phase phase_ = Phase::Idle;
  Mode mode_ = Word;
  uint8_t speed_ = 1;
  uint32_t job_ = 0, nextSeq_ = 0;
  bool paused_ = false, pauseRequested_ = false, hasChunk_ = false;
  char chunk_[MAX_CHUNK];
  size_t chunkLen_ = 0, chunkPos_ = 0;
  uint16_t breath_ = 0;
  Step steps_[20];
  uint8_t stepCount_ = 0, stepPos_ = 0;
  uint32_t stepAt_ = 0;

  uint8_t restoreMask_ = 0, originalLocks_ = 0;
  uint8_t waitingLock_ = 0, targetLock_ = 0;
  uint32_t lockReport_ = 0, lockDeadline_ = 0;
  const char* stopReason_ = "";
  bool stopAlert_ = false;
};
