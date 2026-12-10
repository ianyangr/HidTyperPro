# HidTyperPro 1.3.1

ESP32-S3 通过 BLE 接收微信小程序的文本，再由原生 USB 键盘输入到电脑。小程序位于 `wxweb`。

## 构建和首次升级

在本目录使用 Arduino CLI 执行：

    arduino-cli compile --profile typer-s3 --output-dir build .

`sketch.yaml` 锁定 Arduino-ESP32 4.0.0 及各依赖版本。Arduino IDE 使用 `ESP32S3 Dev Module`、`USB-OTG (TinyUSB)`、`USB CDC On Boot: Enabled` 和 `Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)`，并安装相同版本的依赖。板载 BOOT 键和 RGB 引脚见 `app_config.h`。[Arduino CLI 构建配置说明](https://arduino.github.io/arduino-cli/1.3/sketch-project-file/)

从旧版升级时，请先通过 USB 完整刷入 Bootloader、分区表和应用固件，并同步更新小程序。新版 BLE 协议需要配对和分包校验。自动回滚依赖已刷入支持 OTA 回滚的 Bootloader。固件通过存储、USB 事件注册、板载 RGB、看门狗及 BLE 广播初始化后确认新版本。[Espressif OTA 回滚说明](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/ota.html)

## 配对和按键

- 在小程序选中对应的 AirKey 设备。手机建立加密蓝牙连接后，板子闪紫灯，小程序提示按键。请在 30 秒内短按并松开 BOOT 键。若手机弹出系统配对提示，先确认系统提示。
- 每次建立新连接都需短按确认。小程序可尝试连接上次使用的设备，只缓存设备地址和名称。
- 输入过程中短按触发急停。持续按住 8 秒恢复出厂设置并重启。按住 2–5 秒再松开可在 115200 波特率的 USB CDC 串口查看设备 S/N 和维护热点密码。
- BLE 使用 Just Works 建立加密链路，固件在随后收到 BOOT 键确认后才接受输入和设置指令。Just Works 的首次握手依赖现场确认，蓝牙协议本身无法通过数字比对检验对端身份。[Espressif BLE SMP 说明](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/ble/smp.html)
- 在电脑的空白文档里切换至英文输入状态后，可用小程序设置页的「1 秒输入环境自检」发送 abc123 并核对结果。GBK 模式如提示锁定键状态未同步，可在电脑键盘上切换一次 NumLock。

## 设备 S/N

设备出厂使用固定的 18 位编号，由产品前缀 TP2612 和芯片 eFuse 中的 12 位大写十六进制 MAC 组成，例如 TP2612A3F1C6091B08。固件升级、完整刷写和恢复出厂设置均保留同一编号。可在小程序「设置 → 设备与固件信息」、USB 串口或 OTA 维护页查看。蓝牙和维护热点同名，格式为 AirKey- 加 S/N 后 5 位，例如上述设备的名称为 AirKey-91B08。

## 签名 OTA

发布端使用 ECDSA P-256 私钥签名。首次编译维护固件前，在项目根目录创建 `ota_public_key.h`，将与签名私钥对应的 PEM 公钥填入 `OTA_PUBLIC_KEY`。

    #pragma once
    static constexpr char OTA_PUBLIC_KEY[] = R"PEM(-----BEGIN PUBLIC KEY-----
    这里替换为实际的 PEM 公钥内容
    -----END PUBLIC KEY-----
    )PEM";

私钥存放于发布环境，设备仅内置公钥。未配置公钥时设备会拒绝 OTA 上传。编译后使用 Node.js 打包应用固件。

    node tools/sign_ota.js build/HidTyperPro.ino.bin path/to/private.pem build/HidTyperPro.signed.bin

设备每次开机时都关闭 Wi-Fi。通过蓝牙连接设备，在小程序「设置 → 固件与升级」开启或关闭维护热点。热点开启期间设备继续提供蓝牙连接，10 分钟后会自动关闭。

用已设置的热点密码连上设备后访问 `http://192.168.4.1/`，选择已签名的 `.signed.bin`。固件检查分区容量、镜像格式、签名和写入内容的 SHA-256，成功后重启。手动关闭热点或到期时，设备中止未完成的上传。
