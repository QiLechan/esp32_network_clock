#include <SPI.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_system.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <U8g2_for_Adafruit_GFX.h>
#include <XPT2046_Touchscreen.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>

#if !defined(ESP32)
#error "This sketch requires an ESP32 board."
#endif

// 显示屏和触摸屏引脚定义。
#define TFT_CS     10
#define TFT_RST    9
#define TFT_DC     8
#define TOUCH_CS   4

// 自定义 BLE 配网配置。
// 使用 nRF Connect / LightBlue 连接设备后，向特征写入："WiFi名称|WiFi密码"。
static const char *PROV_SERVICE_NAME = "ESP32_CLOCK";
static const char *BLE_PROV_SERVICE_UUID = "7b6a1000-4a6b-4f3b-9b8f-2f8f1f3a0001";
static const char *BLE_PROV_WIFI_CHAR_UUID = "7b6a1001-4a6b-4f3b-9b8f-2f8f1f3a0001";

// 可选的固定 Wi-Fi 配置。保持为空时，优先使用已保存的配网信息。
static const char *WIFI_SSID = "";
static const char *WIFI_PASSWORD = "";

// 中国标准时间 UTC+8。POSIX 时区格式符号是反的，所以 CST-8 表示 UTC+8。
static const char *TZ_INFO = "CST-8";
static const char *NTP_SERVER_1 = "ntp.aliyun.com";
static const char *NTP_SERVER_2 = "pool.ntp.org";
static const char *NTP_SERVER_3 = "time.nist.gov";

Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC, TFT_RST);
U8G2_FOR_ADAFRUIT_GFX u8g2Fonts;
XPT2046_Touchscreen touch(TOUCH_CS);
Preferences preferences;

enum ClockState {
  // 等待 Wi-Fi 连接。
  WAITING_FOR_WIFI,
  // 已联网，正在等待 NTP 时间同步完成。
  SYNCING_TIME,
  // 时间已同步，可以正常显示日期和时间。
  TIME_READY
};

ClockState clockState = WAITING_FOR_WIFI;
bool timeConfigured = false;
bool provisioningStarted = false;
bool pendingBleCredentials = false;
unsigned long wifiConnectStartedAt = 0;
unsigned long lastClockDraw = 0;
unsigned long lastSyncCheck = 0;
char lastTimeText[16] = "";
char lastDateText[24] = "";
char lastStatusText[48] = "";
char pendingStatusText[48] = "";
char pendingSsid[33] = "";
char pendingPassword[65] = "";
volatile bool pendingStatus = false;
portMUX_TYPE statusMux = portMUX_INITIALIZER_UNLOCKED;

void drawStaticLayout();
void drawClock(bool force);
void drawStatus(const char *status);
void drawTextUTF8(int16_t x, int16_t y, uint16_t color, const char *text);
void queueStatus(const char *status);
void flushStatus();
bool isTimeSynced();
void startTimeSync();
void startProvisioning();
void processPendingBleCredentials();
void handleWifiEvent(arduino_event_t *event);
void drawTouchPoint();
const char *resetReasonText(esp_reset_reason_t reason);

class ProvisionServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *server) {
    // 手机 App 已连接到 BLE 设备。
    queueStatus("手机已连接");
  }

  void onDisconnect(BLEServer *server) {
    // 手机断开后继续广播，方便再次连接配网。
    queueStatus("等待手机连接");
    server->getAdvertising()->start();
  }
};

class WifiCredentialCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *characteristic) {
    // 接收手机写入的配网字符串，格式必须是：SSID|password。
    String value = characteristic->getValue();
    value.trim();

    int separator = value.indexOf('|');
    if (separator <= 0 || separator >= value.length() - 1) {
      characteristic->setValue("ERR: write SSID|password");
      queueStatus("格式:SSID|密码");
      return;
    }

    String ssid = value.substring(0, separator);
    String password = value.substring(separator + 1);
    ssid.trim();
    password.trim();

    if (ssid.length() == 0 || ssid.length() > 32 || password.length() > 64) {
      characteristic->setValue("ERR: too long");
      queueStatus("WiFi信息过长");
      return;
    }

    // BLE 回调不直接操作 Wi-Fi，只把数据暂存起来，交给主 loop 处理。
    portENTER_CRITICAL(&statusMux);
    strncpy(pendingSsid, ssid.c_str(), sizeof(pendingSsid) - 1);
    pendingSsid[sizeof(pendingSsid) - 1] = '\0';
    strncpy(pendingPassword, password.c_str(), sizeof(pendingPassword) - 1);
    pendingPassword[sizeof(pendingPassword) - 1] = '\0';
    pendingBleCredentials = true;
    portEXIT_CRITICAL(&statusMux);

    characteristic->setValue("OK: connecting");
    queueStatus("收到WiFi信息");
  }
};

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.print("Reset reason: ");
  Serial.println(resetReasonText(esp_reset_reason()));

  // 初始化 SPI 总线。参数依次为 SCK、MISO、MOSI。
  SPI.begin(13, 12, 11);

  // 初始化显示屏。
  tft.begin();
  tft.setRotation(0);
  tft.fillScreen(ILI9341_BLACK);
  u8g2Fonts.begin(tft);
  u8g2Fonts.setFontMode(1);
  u8g2Fonts.setFontDirection(0);

  // 初始化触摸屏。
  touch.begin();
  touch.setRotation(1);

  drawStaticLayout();
  drawStatus("正在连接WiFi...");

  WiFi.mode(WIFI_STA);
  WiFi.onEvent(handleWifiEvent);
  WiFi.setAutoReconnect(true);

  if (strlen(WIFI_SSID) > 0) {
    // 如果代码里填写了固定 Wi-Fi，就直接使用固定 Wi-Fi。
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  } else {
    // 否则读取 BLE 配网时保存到 flash 的 Wi-Fi。
    preferences.begin("clock-wifi", true);
    String savedSsid = preferences.getString("ssid", "");
    String savedPassword = preferences.getString("password", "");
    preferences.end();

    if (savedSsid.length() > 0) {
      // 有保存过的 Wi-Fi，自动连接。
      WiFi.begin(savedSsid.c_str(), savedPassword.c_str());
    } else {
      // 没有固定 Wi-Fi，也没有保存记录时，尝试使用系统 Wi-Fi NVS 中的记录。
      WiFi.begin();
    }
  }

  wifiConnectStartedAt = millis();
}

void loop() {
  // 把其他任务/回调中产生的状态信息刷新到屏幕。
  flushStatus();
  // 处理 BLE 收到的新 Wi-Fi 账号密码。
  processPendingBleCredentials();

  if (WiFi.status() != WL_CONNECTED && !provisioningStarted && millis() - wifiConnectStartedAt >= 8000) {
    // 开机 8 秒后仍未联网，就启动 BLE 配网。
    startProvisioning();
  }

  if (WiFi.status() == WL_CONNECTED && !timeConfigured) {
    // Wi-Fi 连接成功后，请求 NTP 同步时间。
    startTimeSync();
  }

  if (clockState == SYNCING_TIME && millis() - lastSyncCheck >= 1000) {
    lastSyncCheck = millis();
    if (isTimeSynced()) {
      clockState = TIME_READY;
      drawStatus("时间已同步");
      drawClock(true);
    }
  }

  if (clockState == TIME_READY && millis() - lastClockDraw >= 1000) {
    // 时间同步完成后，每秒刷新一次显示。
    lastClockDraw = millis();
    drawClock(false);
  }

  if (touch.touched()) {
    drawTouchPoint();
  }

  delay(5);
}

void startProvisioning() {
  if (provisioningStarted) {
    return;
  }

  provisioningStarted = true;
  drawStatus("蓝牙配网中");

  // 初始化 BLE，并创建一个可写特征用于接收 Wi-Fi 账号密码。
  if (!BLEDevice::init(PROV_SERVICE_NAME)) {
    drawStatus("蓝牙初始化失败");
    Serial.println("BLE init failed");
    return;
  }

  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ProvisionServerCallbacks());

  BLEService *service = server->createService(BLE_PROV_SERVICE_UUID);
  BLECharacteristic *wifiCharacteristic = service->createCharacteristic(
    BLE_PROV_WIFI_CHAR_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE
  );
  wifiCharacteristic->setCallbacks(new WifiCredentialCallbacks());
  wifiCharacteristic->setValue("Write SSID|password");
  service->start();

  // 开始广播，手机 App 才能扫描到 ESP32_CLOCK。
  BLEAdvertising *advertising = server->getAdvertising();
  advertising->addServiceUUID(BLE_PROV_SERVICE_UUID);
  advertising->setScanResponse(true);
  advertising->start();

  Serial.println();
  Serial.println("Custom BLE provisioning started");
  Serial.print("Service name: ");
  Serial.println(PROV_SERVICE_NAME);
  Serial.println("Use nRF Connect or LightBlue to write: SSID|password");
}

void processPendingBleCredentials() {
  char ssid[33];
  char password[65];
  bool shouldConnect = false;

  // 从 BLE 回调暂存区取出 Wi-Fi 信息。
  portENTER_CRITICAL(&statusMux);
  if (pendingBleCredentials) {
    strncpy(ssid, pendingSsid, sizeof(ssid) - 1);
    ssid[sizeof(ssid) - 1] = '\0';
    strncpy(password, pendingPassword, sizeof(password) - 1);
    password[sizeof(password) - 1] = '\0';
    pendingBleCredentials = false;
    shouldConnect = true;
  }
  portEXIT_CRITICAL(&statusMux);

  if (!shouldConnect) {
    return;
  }

  // 保存到 flash，下次开机可以自动联网。
  preferences.begin("clock-wifi", false);
  preferences.putString("ssid", ssid);
  preferences.putString("password", password);
  preferences.end();

  timeConfigured = false;
  clockState = WAITING_FOR_WIFI;
  drawStatus("连接新WiFi...");
  Serial.print("Connecting to WiFi SSID: ");
  Serial.println(ssid);

  // 使用新收到的账号密码重新连接 Wi-Fi。
  WiFi.disconnect(true, true);
  delay(200);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
}

void handleWifiEvent(arduino_event_t *event) {
  switch (event->event_id) {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      // Wi-Fi 已关联到路由器，但还不一定拿到 IP。
      queueStatus("WiFi已连接");
      Serial.println("WiFi connected");
      break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      // 拿到 IP 后开始同步网络时间。
      clockState = SYNCING_TIME;
      queueStatus("同步时间中...");
      Serial.print("IP address: ");
      Serial.println(WiFi.localIP());
      break;

    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      // 断网后重置同步状态，等待下一次联网。
      timeConfigured = false;
      clockState = WAITING_FOR_WIFI;
      queueStatus("WiFi已断开");
      Serial.println("WiFi disconnected");
      break;

    default:
      break;
  }
}

void startTimeSync() {
  timeConfigured = true;
  clockState = SYNCING_TIME;
  lastSyncCheck = 0;
  drawStatus("同步时间中...");

  // 设置时区并向多个 NTP 服务器请求时间。
  configTzTime(TZ_INFO, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
  Serial.println("NTP time sync requested");
}

bool isTimeSynced() {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    return false;
  }

  // NTP 未同步前可能是 1970 年，过滤掉明显无效的时间。
  return timeInfo.tm_year + 1900 >= 2024;
}

void drawStaticLayout() {
  // 绘制不频繁变化的界面元素。
  tft.setTextWrap(false);
  tft.fillScreen(ILI9341_BLACK);

  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.setTextSize(2);
  drawTextUTF8(28, 40, ILI9341_CYAN, "网络时钟");

  tft.drawFastHLine(16, 58, 208, ILI9341_DARKGREY);

  tft.setTextColor(ILI9341_DARKGREY, ILI9341_BLACK);
  tft.setTextSize(1);
  drawTextUTF8(18, 86, ILI9341_DARKGREY, "日期");
  drawTextUTF8(18, 164, ILI9341_DARKGREY, "时间");

  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.setTextSize(2);
  drawTextUTF8(18, 254, ILI9341_WHITE, "蓝牙:");
  tft.setCursor(18, 264);
  tft.print(PROV_SERVICE_NAME);
  tft.setCursor(18, 286);
  tft.print("SSID|password");
}

void drawClock(bool force) {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    drawStatus("等待时间...");
    return;
  }

  char dateText[24];
  char timeText[16];
  strftime(dateText, sizeof(dateText), "%Y-%m-%d", &timeInfo);
  strftime(timeText, sizeof(timeText), "%H:%M:%S", &timeInfo);

  // 日期变化时才局部清除并重画，减少屏幕闪烁。
  if (force || strcmp(dateText, lastDateText) != 0) {
    strcpy(lastDateText, dateText);
    tft.fillRect(16, 94, 210, 38, ILI9341_BLACK);
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
    tft.setTextSize(3);
    tft.setCursor(18, 98);
    tft.print(dateText);
  }

  // 时间每秒变化，只刷新时间区域。
  if (force || strcmp(timeText, lastTimeText) != 0) {
    strcpy(lastTimeText, timeText);
    tft.fillRect(16, 172, 210, 44, ILI9341_BLACK);
    tft.setTextColor(ILI9341_YELLOW, ILI9341_BLACK);
    tft.setTextSize(4);
    tft.setCursor(18, 178);
    tft.print(timeText);
  }
}

void drawStatus(const char *status) {
  if (strcmp(status, lastStatusText) == 0) {
    return;
  }

  strncpy(lastStatusText, status, sizeof(lastStatusText) - 1);
  lastStatusText[sizeof(lastStatusText) - 1] = '\0';

  // 底部状态栏。
  tft.fillRect(0, 218, 240, 20, ILI9341_BLACK);
  drawTextUTF8(18, 233, ILI9341_GREEN, status);

  Serial.println(status);
}

void drawTextUTF8(int16_t x, int16_t y, uint16_t color, const char *text) {
  u8g2Fonts.setFont(u8g2_font_wqy12_t_chinese1);
  u8g2Fonts.setForegroundColor(color);
  u8g2Fonts.setBackgroundColor(ILI9341_BLACK);
  u8g2Fonts.drawUTF8(x, y, text);
}

void queueStatus(const char *status) {
  // BLE/Wi-Fi 回调可能不在主 loop 中运行，先缓存状态，避免直接操作屏幕。
  portENTER_CRITICAL(&statusMux);
  strncpy(pendingStatusText, status, sizeof(pendingStatusText) - 1);
  pendingStatusText[sizeof(pendingStatusText) - 1] = '\0';
  pendingStatus = true;
  portEXIT_CRITICAL(&statusMux);
}

void flushStatus() {
  char status[48];
  bool shouldDraw = false;

  // 主 loop 中统一把缓存状态画到屏幕。
  portENTER_CRITICAL(&statusMux);
  if (pendingStatus) {
    strncpy(status, pendingStatusText, sizeof(status) - 1);
    status[sizeof(status) - 1] = '\0';
    pendingStatus = false;
    shouldDraw = true;
  }
  portEXIT_CRITICAL(&statusMux);

  if (shouldDraw) {
    drawStatus(status);
  }
}

void drawTouchPoint() {
  // 保留原来的触摸调试显示，方便确认触摸屏是否正常。
  TS_Point p = touch.getPoint();
  tft.fillRect(0, 0, 240, 16, ILI9341_BLACK);
  tft.setTextColor(ILI9341_LIGHTGREY, ILI9341_BLACK);
  tft.setTextSize(1);
  tft.setCursor(5, 5);
  tft.print("Touch X=");
  tft.print(p.x);
  tft.print(" Y=");
  tft.print(p.y);
  tft.print("   ");
}

const char *resetReasonText(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:
      return "power on";
    case ESP_RST_EXT:
      return "external reset";
    case ESP_RST_SW:
      return "software reset";
    case ESP_RST_PANIC:
      return "exception/panic";
    case ESP_RST_INT_WDT:
      return "interrupt watchdog";
    case ESP_RST_TASK_WDT:
      return "task watchdog";
    case ESP_RST_WDT:
      return "other watchdog";
    case ESP_RST_DEEPSLEEP:
      return "deep sleep wake";
    case ESP_RST_BROWNOUT:
      return "brownout";
    case ESP_RST_SDIO:
      return "SDIO reset";
    default:
      return "unknown";
  }
}
