#include "ClockApp.h"
#include "ClockAppInternal.h"

const char *PROV_SERVICE_NAME = "ESP32_CLOCK";
const char *BLE_PROV_SERVICE_UUID = "7b6a1000-4a6b-4f3b-9b8f-2f8f1f3a0001";
const char *BLE_PROV_WIFI_CHAR_UUID = "7b6a1001-4a6b-4f3b-9b8f-2f8f1f3a0001";

const char *WIFI_SSID = WIFI_SSID_ENV;
const char *WIFI_PASSWORD = WIFI_PASSWORD_ENV;

const char *TZ_INFO = "CST-8";
const char *NTP_SERVER_1 = "ntp.aliyun.com";
const char *NTP_SERVER_2 = "pool.ntp.org";
const char *NTP_SERVER_3 = "time.nist.gov";

Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC, TFT_RST);
U8G2_FOR_ADAFRUIT_GFX u8g2Fonts;
XPT2046_Touchscreen touch(TOUCH_CS);
Preferences preferences;

// Theme colors are mutable so applyNightTheme() can invert them at runtime.
uint16_t UI_BG = ILI9341_WHITE;
uint16_t UI_FG = ILI9341_BLACK;
const uint8_t UI_LINE = 1;

ClockState clockState = WAITING_FOR_WIFI;
UiPage currentPage = PAGE_CLOCK;
bool timeConfigured = false;
bool provisioningStarted = false;
bool pendingBleCredentials = false;
bool provisioningWifiAttemptActive = false;
unsigned long provisioningWifiAttemptStartedAt = 0;
BLECharacteristic *provisioningWifiCharacteristic = nullptr;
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
char activeProvisionSsid[33] = "";
char activeProvisionPassword[65] = "";
volatile bool pendingStatus = false;
portMUX_TYPE statusMux = portMUX_INITIALIZER_UNLOCKED;

void appSetup() {
  Serial.begin(115200);
  delay(200);
  Serial.print("Reset reason: ");
  Serial.println(resetReasonText(esp_reset_reason()));

  SPI.begin(13, 12, 11);

  tft.begin();
  tft.setRotation(1);
  tft.fillScreen(UI_BG);
  u8g2Fonts.begin(tft);
  u8g2Fonts.setFontMode(1);
  u8g2Fonts.setFontDirection(0);

  touch.begin();
  touch.setRotation(1);
  loadTouchCalibration();

  loadFeatureSettings();
  loadSchedules();

  drawStaticLayout();
  drawStatus("联网中");

  WiFi.mode(WIFI_STA);
  WiFi.onEvent(handleWifiEvent);
  WiFi.setAutoReconnect(true);

  preferences.begin("clock-wifi", true);
  String savedSsid = preferences.getString("ssid", "");
  String savedPassword = preferences.getString("password", "");
  preferences.end();

  if (savedSsid.length() > 0) {
    // Always prefer the last network that successfully obtained an IP.
    WiFi.begin(savedSsid.c_str(), savedPassword.c_str());
  } else if (strlen(WIFI_SSID) > 0) {
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  } else {
    WiFi.begin();
  }

  wifiConnectStartedAt = millis();
}

void appLoop() {
  flushStatus();
  processPendingBleCredentials();

  if (provisioningWifiAttemptActive && millis() - provisioningWifiAttemptStartedAt >= 20000) {
    provisioningWifiAttemptActive = false;
    notifyProvisionStatus("WIFI_FAILED");
    queueStatus("WiFi连接失败");
  }

  if (WiFi.status() != WL_CONNECTED && !provisioningStarted && millis() - wifiConnectStartedAt >= 8000) {
    startProvisioning();
  }

  if (WiFi.status() == WL_CONNECTED && !timeConfigured) {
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
    lastClockDraw = millis();
    if (currentPage == PAGE_CLOCK) {
      drawClock(false);
      updateScheduleState();
      updateBrightness();
      updateWeather();
      drawFeaturePanels(false);
    }
    // Check night-mode theme roughly every minute.
    if (millis() - lastThemeCheck >= 60000) {
      lastThemeCheck = millis();
      applyNightTheme();
    }
  }

  if (currentPage == PAGE_SETTINGS && millis() - lastSettingsRefresh >= 1000) {
    lastSettingsRefresh = millis();
    drawSettingsInfoRows(false);
  }

  webModeLoop();
  handleTouch();

  delay(5);
}

void startTimeSync() {
  timeConfigured = true;
  clockState = SYNCING_TIME;
  lastSyncCheck = 0;
  drawStatus("同步中");

  configTzTime(deviceSettings.timezone, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
  Serial.println("NTP time sync requested");
}

bool isTimeSynced() {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    return false;
  }

  return timeInfo.tm_year + 1900 >= 2024;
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

void applyNightTheme() {
  struct tm now;
  if (!getLocalTime(&now, 5)) return;
  bool should = isNightHour(now.tm_hour);
  if (should == uiDark) return;  // no change needed
  uiDark = should;
  if (should) {
    UI_BG = ILI9341_BLACK;
    UI_FG = ILI9341_WHITE;
  } else {
    UI_BG = ILI9341_WHITE;
    UI_FG = ILI9341_BLACK;
  }
  // Force a full redraw so the new colors take effect immediately.
  if (currentPage == PAGE_CLOCK) {
    lastTimeText[0] = '\0';
    lastDateText[0] = '\0';
    drawStaticLayout();
    if (clockState == TIME_READY) drawClock(true);
  } else if (currentPage == PAGE_SETTINGS) {
    drawSettingsPage(true);
  }
}
