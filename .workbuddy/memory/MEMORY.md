# ESP32 Network Clock — 项目记忆

## 项目概况
- ESP32 + ILI9341 320×240 触摸屏（XPT2046）网络时钟，Arduino 框架，配 Android（Kotlin/Compose/M3）管理应用（`NetworkClock/`）。
- 外设：无蜂鸣器/扬声器 → **闹钟声音功能搁置**（用户 2026-08-25 明确）。
- 所有 .cpp 依赖 `ClockAppInternal.h`；固件协议版本宏：`CLOCK_PROTOCOL_VERSION=2`、`CLOCK_FIRMWARE_VERSION="2026.8.26"`。

## BLE 协议 v2（双向）
- CFG 命令后两个可选字段 `h24|face`（向后兼容）；GET|CFG / GET|SCHED / GET|VER 回读。
- 日程回读是多条 notify：`SCHED|slot|…` × N + `SCHED_END`（每条间隔 vTaskDelay 20ms）。
- Android 端解析在 `BleProtocol.kt`，通知路由在 `BleProvisioner.handleNotification()`。

## 关键约定
- 表盘索引：0=极简 1=大数字 2=指针，固件 `ClockFace` 枚举与 App `BleProtocol.FACE_COUNT` 必须同步。
- 空日程槽推送时要全零占位（hour=0/minute=0/weekMask=0），否则固件回读会当已配置槽返回（幻影槽 bug，已修）。
- UI_BG/UI_FG 是可变全局（夜间主题自动反色），不能定义成 const。
- 天气走独立 FreeRTOS 任务（8KB 栈），成功 30min / 失败 60s 重试。
- 农历 1900–2049 查表法在 `LunarCalendar.cpp`，测试脚本比对验证过。

## 环境
- 本机 `~/.gradle/gradle.properties` 配置代理 `127.0.0.1:10808`（v2ray 类），代理不开时 Android 构建必失败；临时 mv 走直连再恢复，文件里有 GitHub PAT 勿外泄。
- 用户 Shell 是 Git Bash（win32），IDE 深色主题。
