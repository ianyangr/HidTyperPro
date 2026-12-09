#pragma once
#include <Arduino.h>

// ===== 固件与硬件引脚（按实际 PCB 修改）=====
#define FW_VERSION       "1.4.1"
#define PIN_BTN          0     // 物理急停/重置键（默认 BOOT 键，低电平触发）
#define PIN_RGB          48    // 板载 WS2812 RGB 引脚（部分开发板为 38）
#define RGB_COUNT        1
#define WDT_TIMEOUT_SEC  10    // 硬件看门狗超时(秒)
#define ALLOW_DEV_FACTORY_FALLBACK 1  // 1: 开发联调自动用测试根密钥；量产必须改为 0 并由产线写入 factory NVS

// ===== 三档打字速度预设 {普通按键ms, 汉字转换等待ms} =====
struct SpeedProfile {
  uint16_t keyMs;
  uint16_t convMs;
};

static constexpr SpeedProfile SPEED_PRESETS[3] = {
  { 8,  18 },  // 0: 极速 (Win10/11)
  { 15, 28 },  // 1: 标准 (推荐)
  { 26, 45 }   // 2: 稳健 (老旧 Win7 / 卡顿主机)
};

// ===== 持久化设备配置 (NVS) =====
struct DeviceConfig {
  char    serialNumber[19]{}; // 18 printable characters, derived from eFuse
  String  ssid;
  String  pass;
  String  defaultMode;  // "word" | "win" | "ascii"
  uint8_t speedIdx;     // 0 | 1 | 2
  uint8_t txPowerIdx;   // BLE: 0/3/9 dBm
};

// ===== 指示灯工作状态 =====
enum class LedMode {
  DISCONNECTED,  // 蓝呼吸：USB 未挂载
  READY,         // 绿常亮：USB 就绪
  TYPING,        // 青慢闪：正在输入
  PAIRING,       // 紫闪：等待按 BOOT 键确认连接
  PAUSED         // 黄常亮：已暂停
};
