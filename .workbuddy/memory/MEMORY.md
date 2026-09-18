# ESP32 Network Clock — 项目记忆

## 项目概况
- ESP32 + ILI9341 320×240（XPT2046 触摸）网络时钟，Arduino 框架，配 Android（Kotlin/Compose/M3）应用 `NetworkClock/`。
- 外设：**无蜂鸣器/扬声器 → 闹钟声音功能搁置**（2026-08-25）。有 DHT11 与光敏电阻模块（2026-09-18）。
- 所有 .cpp 依赖 `ClockAppInternal.h`；`CLOCK_PROTOCOL_VERSION=2`、`CLOCK_FIRMWARE_VERSION="2026.9.18"`。

## GPIO 占用表（接线前必查）
| GPIO | 用途 |
| --- | --- |
| 4 | TOUCH_CS（XPT2046） |
| 8 / 9 / 10 | TFT_DC / TFT_RST / TFT_CS |
| 11 / 12 / 13 | SPI MOSI / MISO / SCK（`SPI.begin(13,12,11)`） |
| 18 | DHT11 数据脚 |
| 34 | 板子**没有引出**这个脚（不可用） |
| 35 | 光敏电阻 AO（`LIGHT_SENSOR_PIN`） |

**剩余可用 ADC1：GPIO32 / 33 / 36 / 39。** ADC2（0/2/4/5/12-15/25-27）WiFi 开启时全废，不可用；**GPIO17 根本没有 ADC**（用户原本想接这里）；**GPIO34 这块板没引出来**（2026-09-18 用户实测）。

## 硬件配置宏（ClockAppInternal.h 顶部，默认全部"未接线"）
- `TFT_BACKLIGHT_PIN`（默认 -1）：**深夜息屏与光感自动亮度都依赖它**；-1 时息屏退化为黑屏、自动亮度无效。
- `ENV_SENSOR_TYPE`(0/11/22) + `ENV_SENSOR_PIN`(18)：启用需装 `DHT sensor library` + `Adafruit Unified Sensor`，`#include <DHT.h>` 受宏守卫。
- `LIGHT_SENSOR_PIN`(34) + `LIGHT_SENSOR_DARK_RAW`(3600) / `LIGHT_SENSOR_BRIGHT_RAW`(300)：标定值看状态页的实时原始读数，方向反了就互换。
- `CLOCK_ENABLE_WDT` / `CLOCK_WDT_TIMEOUT_MS`：看门狗，Web/OTA 期间在 appLoop 自动挂起。

## BLE 协议 v2（双向，字段全为可选尾随）
- CFG 新增字段：8 `h24`、9 `face`、10 `screenOff`、11 `soStart`、12 `soEnd`、13 `autoBright`、14 `lightDark`（旧 App 忽略）。
- CFG_RSP 现 14 字段；Android `parseConfig` 只读索引 1..9 且容忍尾随 → 固件加字段无需改 App。
- GET|CFG / GET|SCHED / GET|VER 回读；日程回读为 `SCHED|slot|…` × N + `SCHED_END`（间隔 vTaskDelay 20ms）。App 侧解析在 `BleProtocol.kt`。

## 关键约定
- 表盘索引 0=极简 1=大数字 2=指针，固件 `ClockFace` 与 App `BleProtocol.FACE_COUNT` 必须同步。
- 空日程槽推送要全零占位（hour/minute/weekMask 全 0），否则回读出现幻影槽。
- UI_BG/UI_FG 是可变全局（夜间主题反色），不能 const。
- 天气走独立 FreeRTOS 任务（8KB 栈），重试窗口**只看 fetchWeather() 结果**（30min/60s），air-quality 是附加项不影响它。
- 农历 1900–2049 查表法在 `LunarCalendar.cpp`。
- 页面枚举：PAGE_CLOCK / SETTINGS / WEB / CALENDAR / STATUS / TIME_SET。
- 点击区：时钟页脚 84..190 是月历入口；设置页 8 按钮（4 行 ×28px，起始 y=106）；调时页 12 按钮（4 列 ×3 行，y=130/168/206）。
- 时间来源单一数据源：FeatureServices 内 static `timeSource`（NTP/快照/手动），外部只看 `timeSourceText()`。
- Web 路由：`/`、`/wifi`、`/settings`、`/settings/save`、`/save`、`/update`。**新设置项只要 App 没更新，就必须同时给 Web 入口**，否则等于没有开关。

## 编译与交付纪律
- 每个源文件显式 include `<stdio.h>/<string.h>/<math.h>`，不吃 Arduino.h 传递包含。
- 文件内 static 助手若在定义前被调用，必须在文件顶部前向声明。
- 新增跨文件函数先在 `ClockAppInternal.h` 声明再定义；未启用的可选功能把状态变量一并收进 `#if`，避免 unused 告警。
- `esp_arduino_version.h` 必须显式 include，版本分支判断不能靠传递包含。

## Arduino-ESP32 core 3.x 兼容要点
- `esp_task_wdt` 用 `esp_task_wdt_config_t` + `init()`/`reconfigure()`，2.x 老签名已移除。
- 背光 PWM：3.x 必须先 `ledcAttach(pin, freq, res)` 才能 `analogWrite()`；2.x 用 `ledcSetup`+`ledcAttachPin`。统一封装在 `backlightSetup()`。

## 环境与协作方式
- 本机**无 arduino-cli**，固件编译只能在 Arduino IDE 里由用户验证；本会话 Bash 工具 PATH 是坏的，命令前加 `export PATH="/usr/bin:/bin:$PATH"`。
- 用户 Shell 是 Git Bash（win32），IDE 深色主题。
- **用户明确"不需要你调试，你只需要写代码"**：别找编译器/折腾工具链，用 grep 核对"声明↔定义"即可，交付后让用户自己编译。
- `~/.gradle/gradle.properties` 有代理 `127.0.0.1:10808`，代理不开时 Android 构建必失败；文件里有 GitHub PAT 勿外泄。
