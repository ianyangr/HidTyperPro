#include "hw_io.h"
#include "cmd_router.h"
#include "transport_wifi.h"

HwIo hwIo;
SecurityMgr secMgr;
HidEngine hidEngine;
CmdRouter cmdRouter;
TransportWifi wifiTransport;
TransportBle bleTransport;

static bool maintenanceRequested = false;
static bool initialized = false;
static uint32_t restartAt = 0, retryBleAt = 0;

void pollSerialProvision() {
  static char line[128];
  static size_t pos = 0;

  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c != '\n') {
      if (pos < sizeof(line) - 1) line[pos++] = c;
      continue;
    }
    line[pos] = '\0';
    pos = 0;

    if (strcmp(line, "PROV_INFO") == 0) {
      Serial.printf("PROV_RES|SN=%s|SSID=%s|EPOCH=%lu\n",
                    secMgr.config().serialNumber,
                    secMgr.config().ssid.c_str(),
                    static_cast<unsigned long>(secMgr.bindEpoch()));
    } else if (strncmp(line, "PROV_SET ", 9) == 0) {
      if (secMgr.bindEpoch() > 0) {
        Serial.println("PROV_ERR|ALREADY_BOUND");
        continue;
      }
      char* sp = strchr(line + 9, ' ');
      if (!sp) {
        Serial.println("PROV_ERR|BAD_FORMAT");
        continue;
      }
      *sp = '\0';
      if (secMgr.provisionFactory(line + 9, sp + 1)) {
        Serial.printf("PROV_OK|SN=%s\n", secMgr.config().serialNumber);
      } else {
        Serial.println("PROV_ERR|WRITE_FAILED");
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  const bool configReady = secMgr.begin();
  cmdRouter.begin(hidEngine, secMgr, bleTransport);
  const bool hardwareReady = hwIo.begin(
    [](uint32_t pressedAt) {
      if (hidEngine.isActive()) {
        hidEngine.abort("btn", true);
        return true;
      }
      return bleTransport.confirmPairing(pressedAt);
    },
    []() { maintenanceRequested = true; },
    []() { if (initialized) secMgr.printCredentials(); },
    []() {
      hidEngine.abort("btn", true);
      if (initialized && secMgr.clearAll()) {
        bleTransport.clearBonds();
        hwIo.showResetColor();
        restartAt = millis() + 2000;
      }
    }
  );
  const bool usbReady = hidEngine.begin(secMgr.config().defaultMode.c_str(), secMgr.config().speedIdx,
    [](uint32_t job, uint32_t seq) { cmdRouter.publishAck(job, seq); },
    [](const char* event, const char* reason) { cmdRouter.publishState(event, reason); },
    []() { hwIo.triggerErrorFlash(); }
  );
  wifiTransport.configure();
  bleTransport.configure(secMgr,
    []() { cmdRouter.publishState(); },
    []() { hidEngine.abort("ble_lost", true); },
    [](const char* data, size_t len) { cmdRouter.dispatch(data, len); }
  );
  initialized = configReady && hardwareReady && usbReady;
  const bool bleReady = initialized && bleTransport.begin();
  TransportWifi::confirmBoot(bleReady);
  if (!bleReady) {
    ESP_LOGE("typer", "Device initialization failed");
    hwIo.triggerErrorFlash();
    if (initialized) retryBleAt = millis() + 1000;
  }
}

void loop() {
  const uint32_t now = millis();
  hwIo.feedWatchdog();
  hwIo.loop(bleTransport.waitingForConfirmation() ? LedMode::PAIRING : hidEngine.currentLedMode());
  if (restartAt && (!hidEngine.isBusy() || int32_t(now - restartAt) >= 0)) ESP.restart();

  if (maintenanceRequested) {
    maintenanceRequested = false;
    if (initialized && !wifiTransport.active() && !hidEngine.isBusy()) {
      if (!bleTransport.end() || !wifiTransport.start(secMgr.config())) {
        retryBleAt = now + 1000;
        hwIo.triggerErrorFlash();
      } else {
        retryBleAt = 0;
      }
    }
  }
  if (wifiTransport.loop()) retryBleAt = now;
  if (retryBleAt && !wifiTransport.active() && int32_t(now - retryBleAt) >= 0) {
    retryBleAt = bleTransport.begin() ? 0 : now + 1000;
  }
  bleTransport.loop();
  pollSerialProvision();
  hidEngine.loop();
  vTaskDelay(1); // Let FreeRTOS reclaim stopped tasks between work iterations.
}
