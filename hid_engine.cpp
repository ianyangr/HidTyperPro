#include "hid_engine.h"
#include "keyboardLayout/KeyboardLayout.h"
#include "tusb.h"

#if ARDUINO_USB_MODE
#error "Select USB-OTG (TinyUSB) for USB Mode"
#endif

namespace {
constexpr uint8_t LOCKS = KEYBOARD_LED_CAPSLOCK | KEYBOARD_LED_NUMLOCK;
constexpr uint8_t SYNCED = 0x80;
constexpr uint32_t LOCK_TIMEOUT_MS = 750;

bool due(uint32_t now, uint32_t deadline) {
  return static_cast<int32_t>(now - deadline) >= 0;
}

bool getToken(const char* data, size_t len, size_t pos, size_t& end) {
  if (pos + 3 >= len || data[pos + 2] != '{') return false;
  const char kind = data[pos + 1];
  if (kind != 'g' && kind != 'u' && kind != 'U') return false;
  end = pos + 3;
  while (end < len && data[end] != '}') {
    const char c = data[end++];
    const bool digit = c >= '0' && c <= '9';
    const bool hex = (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
    if ((!digit && (kind == 'g' || !hex)) || end - pos > (kind == 'g' ? 8 : 9)) return false;
  }
  return end < len && end > pos + 3;
}
}

void HidEngine::onLed(void* arg, esp_event_base_t, int32_t id, void* data) {
  if (id != ARDUINO_USB_HID_KEYBOARD_LED_EVENT || !data) return;
  auto& self = *static_cast<HidEngine*>(arg);
  auto& report = *static_cast<arduino_usb_hid_keyboard_event_data_t*>(data);
  const uint32_t generation = (self.ledReport_.load() & ~0xffu) + 0x100;
  self.ledReport_.store(generation | SYNCED | (report.leds & LOCKS));
}

bool HidEngine::begin(const char* mode, uint8_t speed, AckCallback ack,
                      EventCallback event, std::function<void()> alert) {
  setDefaults(mode, speed);
  onAck_ = std::move(ack);
  onEvent_ = std::move(event);
  onAlert_ = std::move(alert);
  USB.productName("Wireless Text Input HID");
  USB.manufacturerName("TyperPro");
  // Register with the instance as the event argument.
  extern esp_err_t arduino_usb_event_handler_register_with(
    esp_event_base_t, int32_t, esp_event_handler_t, void*);
  const bool eventsReady = arduino_usb_event_handler_register_with(
    ARDUINO_USB_HID_KEYBOARD_EVENTS, ARDUINO_USB_HID_KEYBOARD_LED_EVENT, onLed, this) == ESP_OK;
  keyboard_.begin();
  const bool usbReady = USB.begin();
  return eventsReady && usbReady;
}

void HidEngine::setDefaults(const char* mode, uint8_t speed) {
  if (phase_ != Phase::Idle) return;
  mode_ = strcmp(mode, "win") == 0 ? Win : strcmp(mode, "ascii") == 0 ? Ascii : Word;
  speed_ = speed <= 2 ? speed : 1;
}

HidSnapshot HidEngine::snapshot() const {
  const uint32_t led = ledReport_.load();
  const char* mode = mode_ == Win ? "win" : mode_ == Ascii ? "ascii" : "word";
  return {usbMounted_, bool(led & SYNCED), bool(led & KEYBOARD_LED_CAPSLOCK),
          bool(led & KEYBOARD_LED_NUMLOCK), isActive(), paused_, phase_ == Phase::Active,
          phase_ == Phase::Restoring, mode, stopReason_, speed_, job_, nextSeq_};
}

LedMode HidEngine::currentLedMode() const {
  if (!usbMounted_) return LedMode::DISCONNECTED;
  if (paused_) return LedMode::PAUSED;
  return isActive() ? LedMode::TYPING : LedMode::READY;
}

void HidEngine::report(const char* event, const char* reason) {
  if (onEvent_) onEvent_(event, reason);
}

void HidEngine::startSession(uint32_t job, const char* mode, uint8_t speed) {
  if (!job) return;
  if (job == job_) {
    if (phase_ == Phase::Active) report("ready");
    else if (phase_ == Phase::Idle) report("stopped", stopReason_);
    return;
  }
  if (isBusy()) { report("err", "busy"); return; }
  job_ = job;
  nextSeq_ = 0;
  stopReason_ = "";
  if (!usbMounted_) { stopReason_ = "usb_not_ready"; report("err", stopReason_); return; }
  setDefaults(mode, speed);
  const uint32_t led = ledReport_.load();
  if (mode_ == Win && !(led & SYNCED)) { stopReason_ = "led_not_synced"; report("err", stopReason_); return; }
  originalLocks_ = led & LOCKS;
  restoreMask_ = 0;
  waitingLock_ = 0;
  breath_ = 0;
  phase_ = Phase::Preparing;
}

bool HidEngine::validated(const char* data, size_t len) const {
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = data[i];
    if (c == '\\') {
      if (i + 1 < len && data[i + 1] == '\\') { ++i; continue; }
      size_t end;
      if (!getToken(data, len, i, end)) return false;
      if ((data[i + 1] == 'g' && mode_ != Win) ||
          (data[i + 1] != 'g' && mode_ != Word)) return false;
      i = end;
    } else if (c != '\r' && c != '\n' && c != '\t' && (c < 32 || c > 126)) {
      return false;
    }
  }
  return true;
}

void HidEngine::feedChunk(uint32_t job, uint32_t seq, const char* data, size_t len) {
  if (job != job_ || phase_ != Phase::Active) return;
  if (seq < nextSeq_) { if (onAck_) onAck_(job_, seq); return; }
  if (seq != nextSeq_ || hasChunk_) return;
  if (len > sizeof(chunk_) || !validated(data, len)) { abort("invalid_chunk", true); return; }
  memcpy(chunk_, data, len);
  chunkLen_ = len;
  chunkPos_ = 0;
  hasChunk_ = true;
}

void HidEngine::pause(uint32_t job) {
  if (job != job_ || phase_ != Phase::Active) return;
  if (paused_) report("state");
  else pauseRequested_ = true;
}

void HidEngine::resume(uint32_t job) {
  if (job != job_ || phase_ != Phase::Active) return;
  pauseRequested_ = false;
  paused_ = false;
  report("state");
}

void HidEngine::finish(uint32_t job) {
  if (job != job_) return;
  if (phase_ == Phase::Active && !hasChunk_) abort("done", false);
  else if (phase_ == Phase::Idle && strcmp(stopReason_, "done") == 0) report("stopped", "done");
}

void HidEngine::stopSession(uint32_t job) {
  if (job != job_) return;
  if (isActive()) abort("user", true);
  else if (phase_ == Phase::Idle) report("stopped", stopReason_);
}

void HidEngine::abort(const char* reason, bool alert) {
  if (!isActive()) return;
  phase_ = Phase::Restoring;
  hasChunk_ = paused_ = pauseRequested_ = false;
  clearSteps();
  releasePending_ = true;
  stopReason_ = reason;
  stopAlert_ = alert;
  if (waitingLock_) lockDeadline_ = millis() + LOCK_TIMEOUT_MS;
}

bool HidEngine::send(uint8_t modifiers, uint8_t key) {
  if (!tud_hid_n_ready(0)) return false;
  const uint8_t id = tud_hid_n_get_protocol(0) == HID_PROTOCOL_BOOT ? 0 : HID_REPORT_ID_KEYBOARD;
  const uint8_t keys[6] = {key};
  return tud_hid_n_keyboard_report(0, id, modifiers, keys);
}

void HidEngine::clearSteps() {
  stepCount_ = stepPos_ = 0;
  stepAt_ = millis();
}

void HidEngine::add(uint8_t modifiers, uint8_t key, uint16_t wait) {
  steps_[stepCount_++] = {modifiers, key, wait};
}

void HidEngine::tap(uint8_t key, uint16_t hold, uint16_t gap, uint8_t modifiers) {
  add(modifiers, key, hold);
  add(modifiers, 0, gap);
}

void HidEngine::stopComplete() {
  phase_ = Phase::Idle;
  restoreMask_ = waitingLock_ = 0;
  if (stopAlert_ && onAlert_) onAlert_();
  report("stopped", stopReason_);
}

void HidEngine::stepLocks(uint32_t now) {
  const uint32_t led = ledReport_.load();
  const uint8_t live = led & LOCKS;
  if (waitingLock_) {
    if ((led & SYNCED) && led != lockReport_ && (live & waitingLock_) == targetLock_) {
      if (phase_ == Phase::Restoring) restoreMask_ &= ~waitingLock_;
      waitingLock_ = 0;
    } else if (due(now, lockDeadline_)) {
      if (phase_ == Phase::Preparing) {
        abort("lock_timeout", true);
      } else {
        if ((live ^ originalLocks_) & waitingLock_) {
          stopAlert_ = true;
          if (strcmp(stopReason_, "done") == 0) stopReason_ = "lock_restore_timeout";
        }
        restoreMask_ &= ~waitingLock_;
        waitingLock_ = 0;
      }
    }
    return;
  }

  uint8_t changes = 0;
  if (phase_ == Phase::Preparing) {
    if (led & SYNCED) {
      changes = live & KEYBOARD_LED_CAPSLOCK;
      if (mode_ == Win && !(live & KEYBOARD_LED_NUMLOCK)) changes |= KEYBOARD_LED_NUMLOCK;
    }
    if (!changes) { phase_ = Phase::Active; report("ready"); return; }
  } else {
    changes = (led & SYNCED) ? (live ^ originalLocks_) & restoreMask_ : 0;
    if (!changes) { stopComplete(); return; }
  }

  waitingLock_ = (changes & KEYBOARD_LED_CAPSLOCK) ? KEYBOARD_LED_CAPSLOCK : KEYBOARD_LED_NUMLOCK;
  if (phase_ == Phase::Preparing) {
    originalLocks_ = (originalLocks_ & ~waitingLock_) | (live & waitingLock_);
    restoreMask_ |= waitingLock_;
  }
  targetLock_ = (live ^ waitingLock_) & waitingLock_;
  lockReport_ = led;
  lockDeadline_ = now + LOCK_TIMEOUT_MS;
  tap(waitingLock_ == KEYBOARD_LED_CAPSLOCK ? HID_KEY_CAPS_LOCK : HID_KEY_NUM_LOCK, 20, 0);
}

void HidEngine::planCharacter() {
  const auto& speed = SPEED_PRESETS[speed_];
  const uint16_t gap = speed.keyMs;
  char c = chunk_[chunkPos_++];
  if (c == '\r') return;
  if (c == '\n') {
    tap(HID_KEY_ENTER, 15, gap + 12);
  } else if (c == '\t') {
    tap(HID_KEY_TAB, 12, gap);
  } else if (c == '\\' && chunk_[chunkPos_] != '\\') {
    const char kind = chunk_[chunkPos_++];
    ++chunkPos_;  // Opening brace, validated when the chunk arrived.
    if (kind == 'g') {
      add(KEYBOARD_MODIFIER_LEFTALT, 0, 20);
      while ((c = chunk_[chunkPos_++]) != '}') {
        const uint8_t key = c == '0' ? HID_KEY_KEYPAD_0 : HID_KEY_KEYPAD_1 + (c - '1');
        tap(key, 15, gap, KEYBOARD_MODIFIER_LEFTALT);
      }
      add(KEYBOARD_MODIFIER_LEFTALT, 0, 15);
      add(0, 0, speed.convMs);
    } else {
      if (kind == 'U') {
        add(KEYBOARD_MODIFIER_LEFTSHIFT, HID_KEY_U, 12);
        add(0, 0, gap);
        add(KEYBOARD_MODIFIER_LEFTSHIFT, HID_KEY_EQUAL, 12);
        add(0, 0, gap);
      }
      while ((c = chunk_[chunkPos_++]) != '}') {
        const uint8_t key = KeyboardLayout_en_US[static_cast<uint8_t>(c)];
        add(key & SHIFT ? KEYBOARD_MODIFIER_LEFTSHIFT : 0, key & ~SHIFT, 12);
        add(0, 0, gap);
      }
      add(KEYBOARD_MODIFIER_LEFTALT, 0, 15);
      add(KEYBOARD_MODIFIER_LEFTALT, HID_KEY_X, 20);
      add(0, 0, speed.convMs);
    }
  } else {
    if (c == '\\') ++chunkPos_;
    const uint8_t key = KeyboardLayout_en_US[static_cast<uint8_t>(c)];
    add(key & SHIFT ? KEYBOARD_MODIFIER_LEFTSHIFT : 0, key & ~SHIFT, 12);
    add(0, 0, gap);
  }
  if (++breath_ == 200) { steps_[stepCount_ - 1].wait += 100; breath_ = 0; }
}

void HidEngine::loop() {
  const bool mounted = tud_mounted() && !tud_suspended();
  if (usbMounted_ != mounted) {
    usbMounted_ = mounted;
    if (!mounted) {
      ledReport_.fetch_and(~uint32_t(SYNCED | LOCKS));
      if (isActive()) abort("usb_lost", true);
      if (phase_ == Phase::Restoring) stopComplete();
    }
    report("state");
  }
  const uint32_t led = ledReport_.load();
  if (publishedLed_ != led) { publishedLed_ = led; report("state"); }
  if (!mounted) return;
  if (releasePending_) {
    if (send(0, 0)) releasePending_ = false;
    return;
  }
  const uint32_t now = millis();
  if (!due(now, stepAt_)) return;
  if (stepPos_ < stepCount_) {
    const auto& step = steps_[stepPos_];
    if (send(step.modifiers, step.key)) {
      stepAt_ = now + step.wait;
      ++stepPos_;
    }
    return;
  }
  clearSteps();
  if (phase_ == Phase::Preparing || phase_ == Phase::Restoring) { stepLocks(now); return; }
  if (phase_ != Phase::Active) return;
  if (pauseRequested_ && !paused_) { paused_ = true; report("state"); }
  if (paused_ || !hasChunk_) return;
  if (chunkPos_ == chunkLen_) {
    hasChunk_ = false;
    const uint32_t done = nextSeq_++;
    if (onAck_) onAck_(job_, done);
    return;
  }
  planCharacter();
}

