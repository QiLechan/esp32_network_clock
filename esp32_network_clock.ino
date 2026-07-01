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

#if __has_include(".env")
#include ".env"
#endif

#ifndef WIFI_SSID_ENV
#define WIFI_SSID_ENV ""
#endif

#ifndef WIFI_PASSWORD_ENV
#define WIFI_PASSWORD_ENV ""
#endif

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
static const char *WIFI_SSID = WIFI_SSID_ENV;
static const char *WIFI_PASSWORD = WIFI_PASSWORD_ENV;

// 中国标准时间 UTC+8。POSIX 时区格式符号是反的，所以 CST-8 表示 UTC+8。
static const char *TZ_INFO = "CST-8";
static const char *NTP_SERVER_1 = "ntp.aliyun.com";
static const char *NTP_SERVER_2 = "pool.ntp.org";
static const char *NTP_SERVER_3 = "time.nist.gov";

Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC, TFT_RST);
U8G2_FOR_ADAFRUIT_GFX u8g2Fonts;
XPT2046_Touchscreen touch(TOUCH_CS);
Preferences preferences;

const uint16_t UI_BG = ILI9341_WHITE;
const uint16_t UI_FG = ILI9341_BLACK;
const uint8_t UI_LINE = 1;

enum ClockState {
  // 等待 Wi-Fi 连接。
  WAITING_FOR_WIFI,
  // 已联网，正在等待 NTP 时间同步完成。
  SYNCING_TIME,
  // 时间已同步，可以正常显示日期和时间。
  TIME_READY
};

enum UiPage {
  PAGE_CLOCK,
  PAGE_SETTINGS
};

enum ButtonAction {
  ACTION_REPROVISION,
  ACTION_CLEAR_WIFI,
  ACTION_SYNC_TIME,
  ACTION_BACK
};

struct TouchButton {
  int16_t x;
  int16_t y;
  int16_t w;
  int16_t h;
  const char *label;
  ButtonAction action;
};

ClockState clockState = WAITING_FOR_WIFI;
UiPage currentPage = PAGE_CLOCK;
bool timeConfigured = false;
bool provisioningStarted = false;
bool pendingBleCredentials = false;
unsigned long wifiConnectStartedAt = 0;
unsigned long lastClockDraw = 0;
unsigned long lastSyncCheck = 0;
unsigned long lastTouchAt = 0;
unsigned long lastSettingsRefresh = 0;
int8_t activeTouchTransform = -1;
char lastTimeText[16] = "";
char lastDateText[24] = "";
char lastStatusText[48] = "";
char pendingStatusText[48] = "";
char pendingSsid[33] = "";
char pendingPassword[65] = "";
volatile bool pendingStatus = false;
portMUX_TYPE statusMux = portMUX_INITIALIZER_UNLOCKED;

const int16_t TOUCH_RAW_MIN_X = 200;
const int16_t TOUCH_RAW_MAX_X = 3900;
const int16_t TOUCH_RAW_MIN_Y = 200;
const int16_t TOUCH_RAW_MAX_Y = 3900;
const unsigned long TOUCH_DEBOUNCE_MS = 250;

const TouchButton SETTINGS_BUTTONS[] = {
  {10, 138, 146, 40, "重新配网", ACTION_REPROVISION},
  {164, 138, 146, 40, "清除WiFi", ACTION_CLEAR_WIFI},
  {10, 188, 146, 40, "立即校时", ACTION_SYNC_TIME},
  {164, 188, 146, 40, "返回", ACTION_BACK}
};
const uint8_t SETTINGS_BUTTON_COUNT = sizeof(SETTINGS_BUTTONS) / sizeof(SETTINGS_BUTTONS[0]);

void drawStaticLayout();
void drawSettingsPage(bool force);
void drawSettingsInfoRows(bool force);
void drawButton(const TouchButton &button);
void drawClock(bool force);
void drawStatus(const char *status);
void drawTextUTF8(int16_t x, int16_t y, uint16_t color, const char *text);
void drawTitleUTF8(int16_t x, int16_t y, uint16_t color, const char *text);
void drawThickRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color);
void drawThickHLine(int16_t x, int16_t y, int16_t w, uint16_t color);
void drawThickVLine(int16_t x, int16_t y, int16_t h, uint16_t color);
void queueStatus(const char *status);
void flushStatus();
bool isTimeSynced();
void startTimeSync();
void startProvisioning();
void processPendingBleCredentials();
void handleWifiEvent(arduino_event_t *event);
void handleTouch();
bool readTouchPoint(int16_t *screenX, int16_t *screenY);
bool pointInButton(int16_t x, int16_t y, const TouchButton &button);
bool pointInRect(int16_t x, int16_t y, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH);
bool mapTouchCandidate(const TS_Point &point, uint8_t transform, int16_t *screenX, int16_t *screenY);
bool touchHitsRect(const TS_Point &point, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH);
void showSettingsPage();
void showClockPage();
void handleSettingsAction(ButtonAction action);
void clearSavedWifiAndProvision();
const char *resetReasonText(esp_reset_reason_t reason);

class ProvisionServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *server) {
    // 手机 App 已连接到 BLE 设备。
    queueStatus("手机连接");
  }

  void onDisconnect(BLEServer *server) {
    // 手机断开后继续广播，方便再次连接配网。
    queueStatus("等手机");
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
      queueStatus("格式错误");
      return;
    }

    String ssid = value.substring(0, separator);
    String password = value.substring(separator + 1);
    ssid.trim();
    password.trim();

    if (ssid.length() == 0 || ssid.length() > 32 || password.length() > 64) {
      characteristic->setValue("ERR: too long");
      queueStatus("信息过长");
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
    queueStatus("收到WiFi");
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
  tft.setRotation(1);
  tft.fillScreen(UI_BG);
  u8g2Fonts.begin(tft);
  u8g2Fonts.setFontMode(1);
  u8g2Fonts.setFontDirection(0);

  // 初始化触摸屏。
  touch.begin();
  touch.setRotation(1);

  drawStaticLayout();
  drawStatus("联网中");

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
      drawStatus("已同步");
      if (currentPage == PAGE_CLOCK) {
        drawClock(true);
      }
    }
  }

  if (clockState == TIME_READY && millis() - lastClockDraw >= 1000) {
    // 时间同步完成后，每秒刷新一次显示。
    lastClockDraw = millis();
    if (currentPage == PAGE_CLOCK) {
      drawClock(false);
    }
  }

  if (currentPage == PAGE_SETTINGS && millis() - lastSettingsRefresh >= 1000) {
    lastSettingsRefresh = millis();
    drawSettingsInfoRows(false);
  }

  handleTouch();

  delay(5);
}

void startProvisioning() {
  if (provisioningStarted) {
    return;
  }

  provisioningStarted = true;
  drawStatus("配网中");

  // 初始化 BLE，并创建一个可写特征用于接收 Wi-Fi 账号密码。
  BLEDevice::init(PROV_SERVICE_NAME);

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
  drawStatus("新WiFi");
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
      queueStatus("WiFi已连");
      Serial.println("WiFi connected");
      break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      // 拿到 IP 后开始同步网络时间。
      clockState = SYNCING_TIME;
      queueStatus("同步中");
      Serial.print("IP address: ");
      Serial.println(WiFi.localIP());
      break;

    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      // 断网后重置同步状态，等待下一次联网。
      timeConfigured = false;
      clockState = WAITING_FOR_WIFI;
      queueStatus(provisioningStarted ? "配网中" : "WiFi断开");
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
  drawStatus("同步中");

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
  currentPage = PAGE_CLOCK;
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);

  int16_t w = tft.width();
  int16_t h = tft.height();
  int16_t footerH = 36;
  int16_t scheduleW = 70;
  int16_t footerY = h - footerH;
  int16_t scheduleX = w - scheduleW;
  int16_t footerSplit1 = 84;
  int16_t footerSplit2 = 190;

  drawThickHLine(0, footerY, w, UI_FG);
  drawThickVLine(scheduleX, 0, h, UI_FG);
  drawThickVLine(footerSplit1, footerY, footerH, UI_FG);
  drawThickVLine(footerSplit2, footerY, footerH, UI_FG);

  drawTextUTF8(8, 24, UI_FG, "当前时间");
  drawTextUTF8(8, footerY - 50, UI_FG, "日期");
  drawTextUTF8(scheduleX + 22, 24, UI_FG, "日程");
  drawTextUTF8(scheduleX + 26, footerY + 23, UI_FG, "设置");

  drawTextUTF8(scheduleX + 14, 62, ILI9341_DARKGREY, "暂无");
  drawTextUTF8(scheduleX + 14, 82, ILI9341_DARKGREY, "日程");
}

void drawSettingsPage(bool force) {
  currentPage = PAGE_SETTINGS;
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);

  int16_t w = tft.width();
  drawThickHLine(0, 32, w, UI_FG);
  drawTitleUTF8(10, 23, UI_FG, "设置");

  drawSettingsInfoRows(force);
  for (uint8_t i = 0; i < SETTINGS_BUTTON_COUNT; i++) {
    drawButton(SETTINGS_BUTTONS[i]);
  }
}

void drawSettingsInfoRows(bool force) {
  static char lastWifiLine[48] = "";
  static char lastSsidLine[48] = "";
  static char lastIpLine[48] = "";
  static char lastTimeLine[48] = "";

  String wifiLine = "WiFi: ";
  wifiLine += (WiFi.status() == WL_CONNECTED) ? "已连接" : "未连接";
  if (lastStatusText[0] != '\0') {
    wifiLine += " / ";
    wifiLine += lastStatusText;
  }

  String ssidLine = "SSID: ";
  if (WiFi.status() == WL_CONNECTED) {
    ssidLine += WiFi.SSID();
  } else {
    ssidLine += "无";
  }

  String ipLine = "IP: ";
  if (WiFi.status() == WL_CONNECTED) {
    ipLine += WiFi.localIP().toString();
  } else {
    ipLine += "-";
  }

  String timeLine = "时间: ";
  if (clockState == TIME_READY) {
    timeLine += "已同步";
  } else if (clockState == SYNCING_TIME) {
    timeLine += "同步中";
  } else {
    timeLine += "等待网络";
  }

  if (force ||
      strcmp(wifiLine.c_str(), lastWifiLine) != 0 ||
      strcmp(ssidLine.c_str(), lastSsidLine) != 0 ||
      strcmp(ipLine.c_str(), lastIpLine) != 0 ||
      strcmp(timeLine.c_str(), lastTimeLine) != 0) {
    strncpy(lastWifiLine, wifiLine.c_str(), sizeof(lastWifiLine) - 1);
    lastWifiLine[sizeof(lastWifiLine) - 1] = '\0';
    strncpy(lastSsidLine, ssidLine.c_str(), sizeof(lastSsidLine) - 1);
    lastSsidLine[sizeof(lastSsidLine) - 1] = '\0';
    strncpy(lastIpLine, ipLine.c_str(), sizeof(lastIpLine) - 1);
    lastIpLine[sizeof(lastIpLine) - 1] = '\0';
    strncpy(lastTimeLine, timeLine.c_str(), sizeof(lastTimeLine) - 1);
    lastTimeLine[sizeof(lastTimeLine) - 1] = '\0';

    tft.fillRect(8, 42, tft.width() - 16, 82, UI_BG);
    drawTextUTF8(12, 58, UI_FG, lastWifiLine);
    drawTextUTF8(12, 78, UI_FG, lastSsidLine);
    drawTextUTF8(12, 98, UI_FG, lastIpLine);
    drawTextUTF8(12, 118, UI_FG, lastTimeLine);
  }
}

void drawButton(const TouchButton &button) {
  drawThickRect(button.x, button.y, button.w, button.h, UI_FG);
  drawTextUTF8(button.x + 34, button.y + 25, UI_FG, button.label);
}

void drawClock(bool force) {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    drawStatus("等时间");
    return;
  }

  char dateText[24];
  char timeText[16];
  strftime(dateText, sizeof(dateText), "%Y-%m-%d", &timeInfo);
  strftime(timeText, sizeof(timeText), "%H:%M:%S", &timeInfo);

  // 日期变化时才局部清除并重画，减少屏幕闪烁。
  if (force || strcmp(dateText, lastDateText) != 0) {
    strcpy(lastDateText, dateText);
    tft.fillRect(6, 150, 220, 32, UI_BG);
    tft.setTextColor(UI_FG, UI_BG);
    tft.setTextSize(3);
    tft.setCursor(8, 154);
    tft.print(dateText);
  }

  // 时间每秒变化，只刷新时间区域。
  if (force || strcmp(timeText, lastTimeText) != 0) {
    strcpy(lastTimeText, timeText);
    tft.fillRect(6, 36, 242, 62, UI_BG);
    tft.setTextColor(UI_FG, UI_BG);
    tft.setTextSize(5);
    tft.setCursor(8, 46);
    tft.print(timeText);
  }
}

void drawStatus(const char *status) {
  if (strcmp(status, lastStatusText) == 0) {
    return;
  }

  strncpy(lastStatusText, status, sizeof(lastStatusText) - 1);
  lastStatusText[sizeof(lastStatusText) - 1] = '\0';

  if (currentPage == PAGE_SETTINGS) {
    drawSettingsInfoRows(true);
    Serial.println(status);
    return;
  }

  int16_t footerY = tft.height() - 36;
  tft.fillRect(2, footerY + UI_LINE, 80, 36 - UI_LINE * 2, UI_BG);
  drawTextUTF8(6, footerY + 23, UI_FG, status);

  Serial.println(status);
}

void drawTextUTF8(int16_t x, int16_t y, uint16_t color, const char *text) {
  u8g2Fonts.setFont(u8g2_font_wqy12_t_gb2312a);
  u8g2Fonts.setForegroundColor(color);
  u8g2Fonts.setBackgroundColor(UI_BG);
  u8g2Fonts.drawUTF8(x, y, text);
}

void drawTitleUTF8(int16_t x, int16_t y, uint16_t color, const char *text) {
  u8g2Fonts.setFont(u8g2_font_wqy16_t_gb2312a);
  u8g2Fonts.setForegroundColor(color);
  u8g2Fonts.setBackgroundColor(UI_BG);
  u8g2Fonts.drawUTF8(x, y, text);
}

void drawThickRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  for (uint8_t i = 0; i < UI_LINE; i++) {
    tft.drawRect(x + i, y + i, w - i * 2, h - i * 2, color);
  }
}

void drawThickHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  tft.fillRect(x, y - UI_LINE / 2, w, UI_LINE, color);
}

void drawThickVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  tft.fillRect(x - UI_LINE / 2, y, UI_LINE, h, color);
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

void handleTouch() {
  if (!touch.touched() || millis() - lastTouchAt < TOUCH_DEBOUNCE_MS) {
    return;
  }

  TS_Point point = touch.getPoint();
  lastTouchAt = millis();

  if (currentPage == PAGE_CLOCK) {
    int16_t settingsX = tft.width() - 70;
    int16_t settingsY = tft.height() - 36;
    if (touchHitsRect(point, settingsX, settingsY, 70, 36)) {
      showSettingsPage();
    }
    return;
  }

  for (uint8_t i = 0; i < SETTINGS_BUTTON_COUNT; i++) {
    const TouchButton &button = SETTINGS_BUTTONS[i];
    if (touchHitsRect(point, button.x, button.y, button.w, button.h)) {
      handleSettingsAction(SETTINGS_BUTTONS[i].action);
      return;
    }
  }
}

bool readTouchPoint(int16_t *screenX, int16_t *screenY) {
  TS_Point p = touch.getPoint();
  int16_t x = map(p.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.width() - 1);
  int16_t y = map(p.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.height() - 1);

  *screenX = constrain(x, 0, tft.width() - 1);
  *screenY = constrain(y, 0, tft.height() - 1);
  return true;
}

bool pointInButton(int16_t x, int16_t y, const TouchButton &button) {
  return pointInRect(x, y, button.x, button.y, button.w, button.h);
}

bool pointInRect(int16_t x, int16_t y, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH) {
  return x >= rectX && x < rectX + rectW &&
         y >= rectY && y < rectY + rectH;
}

bool mapTouchCandidate(const TS_Point &point, uint8_t transform, int16_t *screenX, int16_t *screenY) {
  switch (transform) {
    case 0:
      if (point.x < 0 || point.x >= tft.width() || point.y < 0 || point.y >= tft.height()) {
        return false;
      }
      *screenX = point.x;
      *screenY = point.y;
      break;
    case 1:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.width() - 1);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.height() - 1);
      break;
    case 2:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.width() - 1, 0);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.height() - 1);
      break;
    case 3:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.width() - 1);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.height() - 1, 0);
      break;
    case 4:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.width() - 1, 0);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.height() - 1, 0);
      break;
    case 5:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.width() - 1);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.height() - 1);
      break;
    case 6:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.width() - 1, 0);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.height() - 1);
      break;
    case 7:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.width() - 1);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.height() - 1, 0);
      break;
    case 8:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.width() - 1, 0);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.height() - 1, 0);
      break;
    default:
      return false;
  }

  *screenX = constrain(*screenX, 0, tft.width() - 1);
  *screenY = constrain(*screenY, 0, tft.height() - 1);
  return true;
}

bool touchHitsRect(const TS_Point &point, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH) {
  const uint8_t transformCount = 9;
  int16_t x = 0;
  int16_t y = 0;

  if (activeTouchTransform >= 0) {
    if (!mapTouchCandidate(point, activeTouchTransform, &x, &y)) {
      return false;
    }
    if (pointInRect(x, y, rectX, rectY, rectW, rectH)) {
      return true;
    }
    return false;
  }

  for (uint8_t i = 0; i < transformCount; i++) {
    if (!mapTouchCandidate(point, i, &x, &y)) {
      continue;
    }
    if (pointInRect(x, y, rectX, rectY, rectW, rectH)) {
      activeTouchTransform = i;
      Serial.print("Touch transform: ");
      Serial.println(activeTouchTransform);
      return true;
    }
  }
  return false;
}

void showSettingsPage() {
  lastSettingsRefresh = 0;
  drawSettingsPage(true);
}

void showClockPage() {
  char statusCopy[sizeof(lastStatusText)];
  strncpy(statusCopy, lastStatusText, sizeof(statusCopy) - 1);
  statusCopy[sizeof(statusCopy) - 1] = '\0';

  lastTimeText[0] = '\0';
  lastDateText[0] = '\0';
  lastStatusText[0] = '\0';
  drawStaticLayout();
  drawStatus(statusCopy);
  if (clockState == TIME_READY) {
    drawClock(true);
  }
}

void handleSettingsAction(ButtonAction action) {
  switch (action) {
    case ACTION_REPROVISION:
      startProvisioning();
      drawSettingsInfoRows(true);
      break;

    case ACTION_CLEAR_WIFI:
      clearSavedWifiAndProvision();
      break;

    case ACTION_SYNC_TIME:
      if (WiFi.status() == WL_CONNECTED) {
        startTimeSync();
      } else {
        drawStatus("未联网");
      }
      drawSettingsInfoRows(true);
      break;

    case ACTION_BACK:
      showClockPage();
      break;
  }
}

void clearSavedWifiAndProvision() {
  preferences.begin("clock-wifi", false);
  preferences.remove("ssid");
  preferences.remove("password");
  preferences.end();

  timeConfigured = false;
  clockState = WAITING_FOR_WIFI;
  WiFi.disconnect(true, true);
  delay(200);
  WiFi.mode(WIFI_STA);
  drawStatus("WiFi已清除");
  startProvisioning();
  drawSettingsInfoRows(true);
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
