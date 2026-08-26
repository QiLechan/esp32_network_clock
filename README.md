# ESP32 Network Clock

ESP32 触摸网络时钟及其 Android 管理应用。支持 BLE 配网、NTP 校时、天气、农历显示、三套表盘、手势切换、重复日程、时区设置、定时夜间亮度/夜间主题、Web 配置与 OTA 固件升级。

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

## 时钟功能

- **表盘**：极简 / 大数字 / 指针表盘三种样式，在主界面左右滑动即可切换，也可在 Android 应用或 Web 配置页中选择，选择结果持久化保存。
- **日期栏**：显示星期与农历（干支年 + 农历月日，1900–2049 年），当天有传统节日时以红色标注。
- **时间制式**：24 小时制与 12 小时制（上午/下午）可切换。
- **天气**：来自 Open-Meteo，无需 API 密钥，显示当前天气、当日最高/最低温。天气在独立 FreeRTOS 任务中抓取，不再阻塞界面刷新；失败时 60 秒后自动重试，成功后每 30 分钟更新。
- **夜间模式**：按设定的夜间时段自动降低亮度并切换为深色界面（白天白底黑字，夜晚黑底白字）。
- **日程**：最多 5 条每周重复日程，支持选择星期、描述、闹钟标记，以及开始时或提前 5/15/30/60 分钟提醒。

## Web 配置与 OTA

在时钟设置页点击“Web配置”进入 Web 模式：

- **已联网时**：启动 HTTP 服务并注册 mDNS，浏览器访问 `http://clock.local`（Windows 若解析失败，可用屏幕上显示的 IP 地址）。可查看全部设置、修改 Wi-Fi，并支持固件 OTA 升级（上传 Arduino IDE 导出的 `.bin`）。
- **无网络时**：自动切换为热点模式（`ESP32-Clock`），手机连接后自动弹出配置页，可填写家里 Wi-Fi，保存后设备自动重启。
- 任意时刻触摸屏幕即可退出 Web 模式回到时钟界面。

## 触摸校准

XPT2046 的映射方向首次使用时自动识别并持久化。如果点击位置偏移，在设置页点击“触摸校准”，再点击屏幕四角即可重新触发自动识别。

## Android 应用

`NetworkClock/` 目录为配套 Android 应用（Kotlin + Jetpack Compose + Material 3）。

- **配网**：扫描附近的时钟，通过 BLE 写入 Wi-Fi 凭据，成功后自动记住设备。
- **设置同步**：显示与天气（亮度、夜间时段、表盘样式、经纬度）、时间设置（POSIX 时区、12/24 小时制）保存后自动同步到时钟，同时保存于手机本地。
- **读取设备**：连接后在设备管理页点击“从时钟读取设置”，可把时钟上的当前配置与日程（含手势切换后的表盘）读回手机；“设备信息”页显示协议版本与固件版本，连接时自动读取。
- **双向兼容**：BLE 协议 v2 对旧固件向后兼容——旧固件收不到新增的表盘/制式字段时忽略它们；新固件也接受旧版应用发送的不含新字段的指令。

## BLE 协议参考（v2）

| 方向 | 命令 | 格式 |
| --- | --- | --- |
| App → 时钟 | 配网 | `WIFI|ssid|password` |
| App → 时钟 | 设置 | `CFG|tz|bright|night|n-s|n-e|lat|lon|h24|face`（后两段可选） |
| App → 时钟 | 日程 | `SCHED|slot|enabled|alarm|h|m|weekMask|noticeMask|title|description` |
| App → 时钟 | 读取 | `GET|CFG`、`GET|SCHED`、`GET|VER` |
| 时钟 → App | 配网状态 | `WIFI_CONNECTING` / `WIFI_CONNECTED` / `WIFI_FAILED` |
| 时钟 → App | 设置回读 | `CFG_RSP|tz|bright|night|n-s|n-e|lat|lon|h24|face` |
| 时钟 → App | 日程回读 | 每个已配置槽位一条 `SCHED|…`，最后以 `SCHED_END` 结束 |
| 时钟 → App | 版本 | `VER_RSP|protocol|firmware` |

配置和日程先保存在手机本地；连接时钟后点击“同步全部设置”，或在已连接状态下保存，即可通过 BLE 写入 ESP32 的 Preferences。

## 代码结构

| 文件 | 职责 |
| --- | --- |
| `esp32_network_clock.ino` | Arduino 入口 |
| `ClockAppInternal.h` | 公共头：设置结构、枚举、函数声明 |
| `ClockApp.cpp` | 应用主循环、日夜间主题切换 |
| `ClockUi.cpp` | 界面绘制：三套表盘、设置页、Web 模式页 |
| `TouchInput.cpp` | 触摸输入、点击/手势识别、校准持久化 |
| `FeatureServices.cpp` | 设置持久化、天气任务、BLE 指令解析与回读 |
| `Provisioning.cpp` | BLE 服务与 Wi-Fi 配网 |
| `WebServices.cpp` | Web 配置模式（STA/AP）与 OTA |
| `LunarCalendar.cpp/.h` | 农历换算（1900–2049） |
| `NetworkClock/` | Android 应用源码 |
