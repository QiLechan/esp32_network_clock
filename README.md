# ESP32 Network Clock

ESP32 触摸网络时钟及其 Android 管理应用。当前支持 BLE 配网、NTP 校时、天气、重复日程、时区设置和定时夜间亮度。

## Arduino 依赖

- ESP32 Arduino Core
- Adafruit GFX Library
- Adafruit ILI9341
- U8g2 for Adafruit GFX
- XPT2046_Touchscreen
- ArduinoJson 7

在 Arduino IDE 中打开 `esp32_network_clock.ino`。如需预置 Wi-Fi，可复制 `example.env` 为 `.env` 并填写信息；也可以直接使用 Android 应用通过 BLE 配网。

## 背光控制

默认 `TFT_BACKLIGHT_PIN` 为 `-1`，不会驱动任何未知 GPIO。若屏幕背光经过适合 PWM 控制的晶体管连接到 ESP32，请在 `ClockAppInternal.h` 中把它设为实际 GPIO。不要把超出 GPIO 额定电流的背光直接连接到引脚。

## 天气与日程

天气数据来自 Open-Meteo，无需 API 密钥。Android 应用的“显示与天气”页面可设置经纬度、日间亮度和夜间时段。日程页最多保存 5 条每周重复日程，支持直观选择星期、描述、闹钟标记，以及开始时或提前 5/15/30/60 分钟提醒。

配置和日程先保存在手机本地；连接时钟后点击“同步全部设置”，或在已连接状态下保存，即可通过 BLE 写入 ESP32 的 Preferences。
