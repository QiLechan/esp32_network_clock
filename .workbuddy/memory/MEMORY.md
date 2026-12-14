# ESP32 Network Clock — 项目记忆

## 项目概况
- ESP32 + ILI9341 320×240（XPT2046 触摸）网络时钟，Arduino 框架，配 Android（Kotlin/Compose/M3）应用 `NetworkClock/`。
- 外设：**无蜂鸣器/扬声器 → 闹钟声音功能搁置**（2026-08-25）。有 DHT11 与光敏电阻模块（2026-09-18）。
- 所有 .cpp 依赖 `ClockAppInternal.h`；`CLOCK_PROTOCOL_VERSION=2`、`CLOCK_FIRMWARE_VERSION="2026.9.18e"`。

## ⚠️ 引脚号是芯片相关的（2026-09-18 教训）
下表是**按当前假设（经典 ESP32）**记的，**不能当作通用事实**：同一根 `18` 在有的芯片上是普通 GPIO，在有的芯片上属于 SPI Flash 总线，**永远不可能应答**。固件上电即打印 `--- chip ---`（model/rev/flash + ENV/LIGHT 引脚判定），**排查引脚问题一律先看这段**。
`digitalPinProblem(pin)` 给出各芯片的不可用脚（C5：16-22 且上限 28；C6：24-30 且上限 30；C3：11-17 且上限 21；S2/S3：26-32；经典：6-11 + 34-39 仅输入）。`adcChannelOf(pin)` 返回 ADC1 通道号 / -1（本芯片此脚无 ADC）/ -2（芯片未收录）。**未收录的芯片一律缄默不表态**——误报"这个脚不能用"会把人骗去拆一台好机器。

## GPIO 占用表（接线前必查，经典 ESP32 假设）
| GPIO | 用途 |
| --- | --- |
| 4 | TOUCH_CS（XPT2046） |
| 8 / 9 / 10 | TFT_DC / TFT_RST / TFT_CS |
| 11 / 12 / 13 | SPI MOSI / MISO / SCK（`SPI.begin(13,12,11)`） |
| 18 | DHT11 数据脚（**若芯片是 C5 则此脚不可用，需移到 GPIO5**） |
| 34 | 板子**没有引出**这个脚（不可用） |
| 35 | 光敏电阻 AO（**若芯片是 C5 则此脚不存在，需移到 GPIO6**） |

**剩余可用 ADC1：GPIO32 / 33 / 36 / 39。** ADC2（0/2/4/5/12-15/25-27）WiFi 开启时全废；**GPIO17 根本没有 ADC**；**GPIO34 这块板没引出来**（2026-09-18 用户实测）。
**未解决的矛盾**：用户说"有 35"，但 C5 的 GPIO 只到 28——所以芯片型号必须靠串口横幅实测裁定，不要猜。

## 硬件配置宏（ClockAppInternal.h 顶部，默认全部"未接线"）
- `TFT_BACKLIGHT_PIN`（默认 -1）：**深夜息屏与光感自动亮度都依赖它**；-1 时息屏退化为黑屏、自动亮度无效。
- `ENV_SENSOR_TYPE`(0/11/22) + `ENV_SENSOR_PIN`(18)：**不需要任何第三方库**，位读取在 `Sensors.cpp` 自己实现。
- `LIGHT_SENSOR_PIN`(35) + `LIGHT_SENSOR_DARK_RAW`(3600) / `LIGHT_SENSOR_BRIGHT_RAW`(300)：标定值看状态页实时原始读数，方向反了就互换。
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

## 排障约定
- 传感器类"没数据"的报障：**先让固件暴露失败原因，再让用户动硬件**，不要只在软硬件之间猜。
- **DHT 不再依赖 Adafruit 库**（`ENV_SENSOR_TYPE` 11/22 的位读取在 `Sensors.cpp` 自己实现）。原因：该库对失败一律只返回 `false`，分不清"没应答"和"校验错"。自实现后有五态：`DHT_ST_OK / IDLE_LOW / NO_RESPONSE / BIT_TIMEOUT / CHECKSUM`，经 `envSensorDiagLine()` 显示为"无应答 0/12"这种"原因 + N/M"格式。
- 判位用 `micros()` 绝对时间阈值 **45µs**（0 位约 26µs、1 位约 70µs），比循环计数比值法更抗 ISR 抖动。
- 独立自检程序在 **`C:\Users\ASUS\Documents\Arduino\dht_selftest\`**（主 sketch 文件夹之外，避免被一起编译），零依赖，把同一原始帧按 DHT11/DHT22 各解析一次来判断型号。
- DHT 轮询间隔 2500ms（DHT11 需 ≥1s）。
- **接线探测（判断"脚上到底有没有东西"）**：ESP32 内部上拉会让空引脚也读高，所以"空闲为高"证明不了模块接上了。做法是引脚切 `INPUT`（去掉内部上拉）→ 驱动低电平 50µs 放电 → 连续取样 32 次：≥24 次为高 = 有外接上拉（模块在且有电），≤8 = 线空载。结果进 `envDiag`（`无应答 线空载 0/12`），仅在 `NO_RESPONSE` 状态显示。
- **"探测到上拉" ≠ "目标器件在位"**：它只说明这个脚上有东西拉高，同板其他器件也可能拉高。必须再做一次**拔线对照**（拔掉信号线重测探测值：掉到 0 说明线确实在这脚上；不变说明线没接对）。
- 判断"器件根本不讲某协议"要给比超时更强的证据：放宽时间窗统计线上跳变次数（DHT 应答约 80 次；0 次＝不讲这个协议）。四针带 `SDA/SCL` 的是 I2C 器件（SHT30/AHT10/SHT20），协议与 DHT 完全不同。
- DHT 单总线时序要点：释放数据线后**必须先等线上真正变高**再等传感器应答，否则自己的启动脉冲尾巴会被当成握手应答导致整帧错位；等待序列固定 `HIGH(50) → LOW(250) → HIGH(250) → LOW(250) → 每位 HIGH(120)/LOW(120)`。

## 编译与交付纪律
- **改完先跑 `.workbuddy/tools/check_sketch.py`**（`python check_sketch.py`，退出码 0 = 干净）。它覆盖 8 类问题：顶层花括号配平、`#if/#endif` 配对、**每个 `#if` 分组内部的花括号配平**（跨 `#if/#else` 的花括号在顶层计数里会互相抵消，普通括号计数看不见这个盲区）、头文件声明齐全、函数恰好一处定义、**悬空赋值**、字面量之外的非 ASCII、芯片引脚表仿真断言（含"未收录芯片必须缄默"）。**该脚本已用注入故障实测验证过能抓到悬空赋值与 `#if` 内失衡**——写完检查工具要注入故障验证，不然只是个装饰。
- **在 Flash 总线引脚上做"接线探测"是危险的**：`dhtProbeWiring()` 会 `pinMode(OUTPUT)` + `digitalWrite(LOW)`。所以一律**先 `digitalPinProblem()` 判引脚、再探测**，命中就置 `envPinUsable=false` 并彻底不再碰该脚。
- 每个源文件显式 include `<stdio.h>/<string.h>/<math.h>`，不吃 Arduino.h 传递包含。
- 文件内 static 助手若在定义前被调用，必须在文件顶部前向声明。
- 新增跨文件函数先在 `ClockAppInternal.h` 声明再定义；未启用的可选功能把状态变量一并收进 `#if`，避免 unused 告警。
- `esp_arduino_version.h` 必须显式 include，版本分支判断不能靠传递包含。
- **删掉变量/函数后必须全项目搜残留用途**：头文件"声明↔定义"的 grep 校验查不出"已删但仍在赋值"（`envLastStatus` 就这么漏的）。
- **"等待某状态"与"测量状态时长"必须是两个函数**：`waitForLevel()` 返回 bool，持续时长另算。返回"时长"并在 0 上兼作超时哨兵，会在"目标状态本来就成立"时恒定误判（DHT 上表现为恒定"无应答"）。
- **判"传感器没在测量"要看"读数是否逐位相同"**：真实 ADC 即使光照恒定也抖 1~2 个数，连续 20 次完全一致说明压根没测量发生（无 ADC 通道 / AO 没接）。这比看数值本身可靠。

## Arduino-ESP32 core 3.x 兼容要点
- `esp_task_wdt` 用 `esp_task_wdt_config_t` + `init()`/`reconfigure()`，2.x 老签名已移除。
- 背光 PWM：3.x 必须先 `ledcAttach(pin, freq, res)` 才能 `analogWrite()`；2.x 用 `ledcSetup`+`ledcAttachPin`。统一封装在 `backlightSetup()`。

## 环境与协作方式
- 本机**无 arduino-cli**，固件编译只能在 Arduino IDE 里由用户验证。
- **Bash 工具的 PATH 是坏的**（`ls`/`dirname`/`cd` 全部 command not found，`export PATH="/usr/bin:/bin:$PATH"` 也救不回来）。可用替代：**用 PowerShell 工具调托管 Python** `C:\Users\ASUS\.workbuddy\binaries\python\versions\3.13.12\python.exe` 跑脚本，或直接用 Read/Glob/Grep/Edit 专用工具。注意 PowerShell 工具**不回显 stdout**，所以脚本要把结果**写进文件再用 Read 读**；`Out-File`/`>` 重定向会写成 UTF-16 导致 Read 判为二进制，必须让脚本自己以 UTF-8 落盘。
- 用户 Shell 是 Git Bash（win32），IDE 深色主题。
- **用户明确"不需要你调试，你只需要写代码"**：别找编译器/折腾工具链，用 grep 核对"声明↔定义"即可，交付后让用户自己编译。
- `~/.gradle/gradle.properties` 有代理 `127.0.0.1:10808`，代理不开时 Android 构建必失败；文件里有 GitHub PAT 勿外泄。
