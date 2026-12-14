#include "ClockApp.h"
#include "ClockAppInternal.h"
#include <esp_sntp.h>

// --- Forward declarations for file-local helpers (defined at the bottom) ---
static void setupWatchdog();
static void setWatchdogEnabled(bool on);
static void maintainWifi();
static void redrawCurrentPage();
static bool ntpSyncCompleted();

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
bool wifiCredentialsKnown = false;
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

// --- Reliability state (2026-09) ---
static bool watchdogArmed = false;
static uint8_t wifiRetryCount = 0;
static unsigned long lastWifiRetry = 0;
static unsigned long screenWakeHoldUntil = 0;  // user just woke the screen
// A re-sync for a clock that already shows a valid time runs in the background:
// clockState stays TIME_READY so the face keeps ticking, and only a confirmed
// NTP answer flips the status text to 已同步.
static bool backgroundTimeSync = false;
static unsigned long backgroundTimeSyncStartedAt = 0;

void appSetup() {
  Serial.begin(115200);
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
  // With no serial monitor attached the USB CDC host never drains our TX ring,
  // and every Serial.print() would block for the full TX timeout (100 ms per
  // byte). The boot log alone was enough to freeze the panel on a white screen
  // for tens of seconds and then trip the task watchdog. A zero timeout drops
  // the bytes instead of stalling the boot path.
  Serial.setTxTimeoutMs(0);
#endif
  delay(200);  // give the USB host a moment to enumerate before the banner

  // Park both shared-SPI chip selects high *before* the bus is initialised,
  // otherwise a floating CS can answer for the panel during cold boot.
  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(TOUCH_CS, OUTPUT);
  digitalWrite(TOUCH_CS, HIGH);

  SPI.begin(13, 12, 11);

  tft.begin();
  tft.setRotation(1);
  // No fillScreen() here: drawStaticLayout() clears the panel exactly once, so
  // boot never shows an extra all-white frame before the layout appears.
  u8g2Fonts.begin(tft);
  u8g2Fonts.setFontMode(1);
  u8g2Fonts.setFontDirection(0);

  loadFeatureSettings();
  loadSchedules();

  // Apply the timezone before restoring the clock so local time is correct.
  setenv("TZ", deviceSettings.timezone, 1);
  tzset();

  bool restored = restoreTimeSnapshot();
  if (restored) clockState = TIME_READY;

  // First paint as early as possible: the layout and, when a snapshot exists,
  // the running clock are on screen before touch, sensors and Wi-Fi start up.
  drawStaticLayout();
  drawStatus(restored ? "离线时间" : "联网中");
  if (restored) {
    drawClock(true);  // don't wait for the first appLoop() tick
  } else {
    drawClockPlaceholder("正在联网同步时间...");
  }

  // Diagnostics after the first frame: the non-blocking TX timeout above means
  // these prints can no longer hold the boot path hostage.
  recordBootInfo();
  boardInfoPrint();

  touch.begin();
  touch.setRotation(1);
  loadTouchCalibration();

  sensorsSetup();
  backlightSetup();
  setupWatchdog();

  // Stagger the radio behind the first frame and the peripheral init. On
  // battery the panel/SPI current pulse and the Wi-Fi power-up burst used to
  // overlap; the supply sag then tripped the hardware brownout detector. This
  // only shifts the peak in time - the BOD itself stays enabled.
  if (CLOCK_WIFI_BOOT_DELAY_MS > 0) {
    delay(CLOCK_WIFI_BOOT_DELAY_MS);
  }

  WiFi.mode(WIFI_STA);
  applyWifiRadioProfile();
  WiFi.onEvent(handleWifiEvent);
  WiFi.setAutoReconnect(true);

  preferences.begin("clock-wifi", true);
  String savedSsid = preferences.getString("ssid", "");
  String savedPassword = preferences.getString("password", "");
  preferences.end();

  wifiCredentialsKnown = (savedSsid.length() > 0) || (strlen(WIFI_SSID) > 0);

  if (savedSsid.length() > 0) {
    // Always prefer the last network that successfully obtained an IP.
    WiFi.begin(savedSsid.c_str(), savedPassword.c_str());
  } else if (strlen(WIFI_SSID) > 0) {
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  } else {
    WiFi.begin();
  }

  // WiFi.begin() only starts the association and does not touch the radio
  // profile (checked against the Arduino-ESP32 3.3.10 WiFiSTA source), so this
  // read-after-begin proves what the link actually runs with. Re-assert only if
  // a future core ever restored the default 19.5 dBm.
  if (WiFi.getTxPower() != CLOCK_WIFI_TX_POWER) {
    applyWifiRadioProfile();
  }
  int txPower = (int)WiFi.getTxPower();
  wifi_ps_type_t sleepMode = WiFi.getSleep();
  Serial.printf("WiFi radio: TX power=%d (= %d.%02d dBm), sleep=%d (%s)\n",
                txPower, txPower / 4, (txPower & 3) * 25, (int)sleepMode,
                sleepMode == WIFI_PS_NONE ? "off" : "modem");

  wifiConnectStartedAt = millis();
  lastWifiRetry = millis();
}

void appLoop() {
  // The watchdog is suspended while the web server runs: an OTA upload blocks
  // the loop task for far longer than the timeout on purpose.
  setWatchdogEnabled(webMode == WEB_OFF);
  if (watchdogArmed) esp_task_wdt_reset();

  flushStatus();
  processPendingBleCredentials();
  maintainWifi();
  sensorsLoop();

  if (provisioningWifiAttemptActive && millis() - provisioningWifiAttemptStartedAt >= 20000) {
    provisioningWifiAttemptActive = false;
    notifyProvisionStatus("WIFI_FAILED");
    queueStatus("WiFi连接失败");
  }

  // With known credentials the automatic BLE fallback waits longer, so a slow
  // association is never overlapped by the BLE radio's start-up current peak.
  // The manual "重新配网" entry point calls startProvisioning() directly, so a
  // user tap still starts BLE immediately.
  unsigned long provisioningDelay = wifiCredentialsKnown ? CLOCK_BLE_PROV_DELAY_WITH_CRED_MS
                                                         : CLOCK_BLE_PROV_DELAY_NO_CRED_MS;
  if (WiFi.status() != WL_CONNECTED && !provisioningStarted && millis() - wifiConnectStartedAt >= provisioningDelay) {
    startProvisioning();
  }

  if (WiFi.status() == WL_CONNECTED && !timeConfigured) {
    startTimeSync();
  }

  // The initial sync holds the boot placeholder until a real time arrives; a
  // background re-sync must not stop a clock that is already running.
  if ((clockState == SYNCING_TIME || backgroundTimeSync) && millis() - lastSyncCheck >= 1000) {
    lastSyncCheck = millis();

    bool synced = (clockState == SYNCING_TIME) ? isTimeSynced() : ntpSyncCompleted();
    if (synced) {
      backgroundTimeSync = false;
      clockState = TIME_READY;
      markTimeSynced();
      drawStatus("已同步");
      if (currentPage == PAGE_CLOCK) {
        drawClock(true);
      }
    } else if (backgroundTimeSync && millis() - backgroundTimeSyncStartedAt >= 20000) {
      // NTP never answered: the restored/manual time keeps running, so stop
      // claiming a sync instead of leaving 同步中 on the footer forever.
      backgroundTimeSync = false;
      drawStatus("离线时间");
    }
  }

  if (clockState == TIME_READY && millis() - lastClockDraw >= 1000) {
    lastClockDraw = millis();
    updateScreenOff();
    updateTimePersistence();

    if (currentPage == PAGE_CLOCK) {
      updateScheduleState();
      updateBrightness();
      updateWeather();
      if (!screenOffActive) {
        drawClock(false);
        drawFeaturePanels(false);
      }
    }
    // Check night-mode theme roughly every minute.
    if (millis() - lastThemeCheck >= 60000) {
      lastThemeCheck = millis();
      applyNightTheme();
    }
  }

  if (millis() - lastSettingsRefresh >= 1000) {
    if (currentPage == PAGE_SETTINGS) {
      lastSettingsRefresh = millis();
      drawSettingsInfoRows(false);
    } else if (currentPage == PAGE_STATUS || currentPage == PAGE_CALENDAR) {
      lastSettingsRefresh = millis();
      if (currentPage == PAGE_STATUS) drawStatusPage(false);
      else drawCalendarPage(false);
    }
  }

  webModeLoop();
  handleTouch();

  delay(5);
}

void startTimeSync() {
  timeConfigured = true;
  lastSyncCheck = 0;
  drawStatus("同步中");

  configTzTime(deviceSettings.timezone, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
  Serial.println("NTP time sync requested");

  if (clockState == TIME_READY) {
    // A valid time is already on screen (snapshot, manual set or an earlier
    // sync): keep the face running and let this request finish in background.
    backgroundTimeSync = true;
    backgroundTimeSyncStartedAt = millis();
  } else {
    clockState = SYNCING_TIME;
  }
}

// True only once lwIP's SNTP client has actually accepted a server answer.
// isTimeSynced() alone is not enough here: a restored snapshot already has a
// valid year, so it would report success before the network answered.
static bool ntpSyncCompleted() {
  return sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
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

  // Optional: treat a dark room as night even during the day.
  int ambient = lightSensorPercent();
  if (deviceSettings.lightDarkTheme && ambient >= 0 && ambient < 15) {
    should = true;
  }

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
  redrawCurrentPage();
}

// =========================================================================== //
// Watchdog
// =========================================================================== //

static void setupWatchdog() {
#if CLOCK_ENABLE_WDT
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t cfg;
  cfg.timeout_ms = CLOCK_WDT_TIMEOUT_MS;
  cfg.idle_core_mask = 0;
  cfg.trigger_panic = true;
  // The Arduino core already initialises the TWDT during startup, so calling
  // esp_task_wdt_init() first would emit a red "TWDT already initialized"
  // error before falling through to the reconfigure. esp_task_wdt_status() is
  // a silent query, so use it to pick the correct call.
  if (esp_task_wdt_status(NULL) == ESP_ERR_INVALID_STATE) {
    esp_task_wdt_init(&cfg);
  } else {
    esp_task_wdt_reconfigure(&cfg);
  }
#else
  esp_task_wdt_init(CLOCK_WDT_TIMEOUT_MS / 1000, true);
#endif
  setWatchdogEnabled(true);
  Serial.print("Watchdog armed: ");
  Serial.print(CLOCK_WDT_TIMEOUT_MS);
  Serial.println(" ms");
#else
  Serial.println("Watchdog disabled by CLOCK_ENABLE_WDT");
#endif
}

static void setWatchdogEnabled(bool on) {
#if CLOCK_ENABLE_WDT
  if (on == watchdogArmed) return;
  if (on) {
    esp_task_wdt_add(NULL);
  } else {
    esp_task_wdt_delete(NULL);
  }
  watchdogArmed = on;
#else
  (void)on;
#endif
}

// =========================================================================== //
// Wi-Fi radio profile - cut the transmit peak and enable modem sleep
// =========================================================================== //

void applyWifiRadioProfile() {
  // Call this *after* WiFi.mode(WIFI_STA) has started the driver (the core
  // refuses setTxPower() while neither STA nor AP is up) and *before*
  // WiFi.begin(), so even the association burst runs at the reduced power.
  //
  // On Arduino-ESP32 3.3.10 the "STA started" bit is set asynchronously by the
  // network event task, so the first call right after WiFi.mode(WIFI_STA) can
  // still return false even though the driver is already up. Retry and check
  // the read-back value, instead of silently leaving the radio at the default
  // 19.5 dBm; the read-back check in appSetup() is the outer safety net.
  bool powerOk = false;
  for (uint8_t attempt = 0; attempt < 15 && !powerOk; ++attempt) {
    powerOk = WiFi.setTxPower(CLOCK_WIFI_TX_POWER) && WiFi.getTxPower() == CLOCK_WIFI_TX_POWER;
    if (!powerOk) {
      delay(20);
    }
  }
  bool sleepOk = WiFi.setSleep(true);
  if (!powerOk || !sleepOk) {
    Serial.printf("WiFi radio profile failed: setTxPower=%d setSleep=%d\n", powerOk, sleepOk);
  }
}

// =========================================================================== //
// Wi-Fi recovery — reconnect, then re-begin, then restart the whole stack
// =========================================================================== //

static void maintainWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    wifiRetryCount = 0;
    return;
  }
  if (webMode != WEB_OFF) return;             // never fight the config portal
  if (provisioningWifiAttemptActive) return;  // a fresh attempt is in flight
  if (millis() - lastWifiRetry < CLOCK_WIFI_RETRY_MS) return;

  lastWifiRetry = millis();
  wifiRetryCount++;

  if (wifiRetryCount < CLOCK_WIFI_REBEGIN_AFTER) {
    WiFi.reconnect();
    queueStatus("重连WiFi");
  } else if (wifiRetryCount < CLOCK_WIFI_RESTACK_AFTER) {
    WiFi.disconnect();
    delay(50);
    WiFi.mode(WIFI_STA);
    applyWifiRadioProfile();
    WiFi.begin();
    queueStatus("重启WiFi");
  } else {
    WiFi.mode(WIFI_OFF);
    delay(100);
    WiFi.mode(WIFI_STA);
    applyWifiRadioProfile();
    WiFi.begin();
    wifiRetryCount = 0;
    queueStatus("重置网络");
  }
}

// =========================================================================== //
// Deep-night screen blanking
// =========================================================================== //

static void redrawCurrentPage() {
  switch (currentPage) {
    case PAGE_SETTINGS:
      drawSettingsPage(true);
      break;
    case PAGE_CALENDAR:
      drawCalendarPage(true);
      break;
    case PAGE_STATUS:
      drawStatusPage(true);
      break;
    case PAGE_TIME_SET:
      drawTimeSetPage(true);
      break;
    case PAGE_WEB:
      drawWebModePage();
      break;
    default:
      lastTimeText[0] = '\0';
      lastDateText[0] = '\0';
      drawStaticLayout();
      if (clockState == TIME_READY) {
        drawClock(true);
      } else {
        drawClockPlaceholder("正在联网同步时间...");
      }
      break;
  }
}

void updateScreenOff() {
  if (webMode != WEB_OFF) return;  // the config page must stay readable

  bool want = false;
  struct tm now;
  if (deviceSettings.screenOff && getLocalTime(&now, 5)) {
    uint8_t s = deviceSettings.screenOffStart;
    uint8_t e = deviceSettings.screenOffEnd;
    uint8_t h = now.tm_hour;
    if (s != e) want = (s < e) ? (h >= s && h < e) : (h >= s || h < e);
  }
  // A recent touch keeps the screen alive for a minute.
  if (want && (int32_t)(millis() - screenWakeHoldUntil) < 0) want = false;

  if (want == screenOffActive) return;
  screenOffActive = want;
  if (want) {
    tft.fillScreen(ILI9341_BLACK);
  } else {
    redrawCurrentPage();
  }
  updateBrightness();
}

void wakeScreen() {
  screenWakeHoldUntil = millis() + 60000UL;
  if (!screenOffActive) return;
  screenOffActive = false;
  redrawCurrentPage();
  updateBrightness();
}
