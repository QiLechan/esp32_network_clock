#pragma once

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
#include <BLE2902.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <HTTPUpdateServer.h>
#include <task.h>
#include <esp_task_wdt.h>
#include <esp_arduino_version.h>
#include <sys/time.h>
#include "LunarCalendar.h"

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

#define TFT_CS     10
#define TFT_RST    9
#define TFT_DC     8
#define TOUCH_CS   4

// Set this to the GPIO connected to the TFT backlight to enable PWM dimming.
// Keeping it at -1 is safe for displays whose backlight is wired directly to 3.3 V.
// NOTE: 深夜息屏 and 光感自动亮度 both need this pin — with -1 they degrade to
// "blank the screen" / "unavailable" respectively.
#ifndef TFT_BACKLIGHT_PIN
#define TFT_BACKLIGHT_PIN -1
#endif

// ---- Indoor temperature / humidity sensor (DHT11 or DHT22) ----------------
// Wired: DHT11 data on GPIO18.
// Requires "DHT sensor library" + "Adafruit Unified Sensor" from the Library
// Manager — <DHT.h> is only included when the type below is not 0.
#ifndef ENV_SENSOR_TYPE
#define ENV_SENSOR_TYPE 11
#endif
#ifndef ENV_SENSOR_PIN
#define ENV_SENSOR_PIN 18
#endif

// ---- Ambient light sensor (photoresistor module, analog output) ----------
// The AO pin MUST land on an ADC1 GPIO. Only these pins can measure analog
// voltage at all:
//   ADC1 -> GPIO32, GPIO33, GPIO34, GPIO35, GPIO36, GPIO39   <- use these
//   ADC2 -> GPIO0, 2, 4, 5, 12..15, 25..27  (dead while WiFi is on)
// GPIO17, where the module was originally planned, has NO ADC function at all,
// and this board does not break out GPIO34 either — GPIO35 is the one that is
// available, so the AO wire goes there and the firmware expects it there.
// Feed the module from 3.3 V only: its AO output must never exceed 3.3 V.
// -1 = not wired (feature disabled).
#ifndef LIGHT_SENSOR_PIN
#define LIGHT_SENSOR_PIN 35
#endif
#ifndef LIGHT_SENSOR_DARK_RAW
#define LIGHT_SENSOR_DARK_RAW 3600  // raw ADC value in a dark room (calibration)
#endif
#ifndef LIGHT_SENSOR_BRIGHT_RAW
#define LIGHT_SENSOR_BRIGHT_RAW 300  // raw ADC value in bright light
#endif

// ---- Watchdog ------------------------------------------------------------
#ifndef CLOCK_ENABLE_WDT
#define CLOCK_ENABLE_WDT 1
#endif
#ifndef CLOCK_WDT_TIMEOUT_MS
#define CLOCK_WDT_TIMEOUT_MS 15000
#endif

// ---- Wi-Fi resilience ----------------------------------------------------
// Escalating recovery: reconnect -> full begin() -> restart the WiFi stack.
#ifndef CLOCK_WIFI_RETRY_MS
#define CLOCK_WIFI_RETRY_MS 30000UL
#endif
#ifndef CLOCK_WIFI_REBEGIN_AFTER
#define CLOCK_WIFI_REBEGIN_AFTER 5
#endif
#ifndef CLOCK_WIFI_RESTACK_AFTER
#define CLOCK_WIFI_RESTACK_AFTER 10
#endif

// Protocol version reported via GET|VER. Bump whenever the BLE command format
// changes so the Android app can warn about a mismatch. v2 stays valid because
// every field added since (h24, face, screen-off, light sensor) is optional and
// trailing — old clients simply ignore them.
#define CLOCK_PROTOCOL_VERSION 2
#define CLOCK_FIRMWARE_VERSION "2026.9.18"

extern const char *PROV_SERVICE_NAME;
extern const char *BLE_PROV_SERVICE_UUID;
extern const char *BLE_PROV_WIFI_CHAR_UUID;
extern const char *WIFI_SSID;
extern const char *WIFI_PASSWORD;
extern const char *TZ_INFO;
extern const char *NTP_SERVER_1;
extern const char *NTP_SERVER_2;
extern const char *NTP_SERVER_3;

extern Adafruit_ILI9341 tft;
extern U8G2_FOR_ADAFRUIT_GFX u8g2Fonts;
extern XPT2046_Touchscreen touch;
extern Preferences preferences;

// Theme colors are mutable so the night theme can invert them at runtime.
extern uint16_t UI_BG;
extern uint16_t UI_FG;
extern const uint8_t UI_LINE;

enum ClockState {
  WAITING_FOR_WIFI,
  SYNCING_TIME,
  TIME_READY
};

enum UiPage {
  PAGE_CLOCK,
  PAGE_SETTINGS,
  PAGE_WEB,
  PAGE_CALENDAR,  // month grid
  PAGE_STATUS,    // diagnostics
  PAGE_TIME_SET   // manual time adjustment
};

enum ClockFace {
  FACE_MINIMAL = 0,
  FACE_LARGE = 1,
  FACE_ANALOG = 2,
  FACE_COUNT = 3
};

enum WebModeState {
  WEB_OFF,
  WEB_STA,
  WEB_AP
};

enum ButtonAction {
  ACTION_REPROVISION,
  ACTION_CLEAR_WIFI,
  ACTION_SYNC_TIME,
  ACTION_WEB_START,
  ACTION_RECALIBRATE,
  ACTION_BACK,
  // Clock page / navigation
  ACTION_TIME_SET,   // open the manual time page
  ACTION_STATUS,     // open the diagnostics page
  ACTION_CAL_OPEN,   // open the month calendar
  ACTION_CAL_PREV,   // calendar: previous month
  ACTION_CAL_NEXT,   // calendar: next month
  // Manual time page (year / month / day / hour / minute +/- then save)
  TS_YEAR_DOWN,
  TS_YEAR_UP,
  TS_MONTH_DOWN,
  TS_MONTH_UP,
  TS_DAY_DOWN,
  TS_DAY_UP,
  TS_HOUR_DOWN,
  TS_HOUR_UP,
  TS_MIN_DOWN,
  TS_MIN_UP,
  TS_SAVE
};

struct TouchButton {
  int16_t x;
  int16_t y;
  int16_t w;
  int16_t h;
  const char *label;
  ButtonAction action;
};

extern ClockState clockState;
extern UiPage currentPage;
extern WebModeState webMode;
extern bool timeConfigured;
extern bool provisioningStarted;
extern bool pendingBleCredentials;
extern bool provisioningWifiAttemptActive;
extern unsigned long provisioningWifiAttemptStartedAt;
extern BLECharacteristic *provisioningWifiCharacteristic;
extern unsigned long wifiConnectStartedAt;
extern unsigned long lastClockDraw;
extern unsigned long lastSyncCheck;
extern unsigned long lastTouchAt;
extern unsigned long lastSettingsRefresh;
extern unsigned long lastThemeCheck;
extern int8_t activeTouchTransform;
extern bool uiDark;
extern char lastTimeText[16];
extern char lastDateText[24];
extern char lastStatusText[48];
extern char pendingStatusText[48];
extern char pendingSsid[33];
extern char pendingPassword[65];
extern char activeProvisionSsid[33];
extern char activeProvisionPassword[65];
extern volatile bool pendingStatus;
extern portMUX_TYPE statusMux;
extern TaskHandle_t weatherTaskHandle;

// --- Added 2026-09: extended weather, screen-off, time snapshot, diagnostics ---
extern char airText[24];       // panel line: "空气 良62" or "--"
extern char pmText[20];        // "PM 35"
extern char uvText[16];        // "UV 5"
extern char sunText[20];       // "日出 05:32"
extern char sunsetText[20];    // "日落 18:12"
extern int airAqi;             // raw US AQI, -1 when unknown
extern bool screenOffActive;   // screen is currently blanked
extern uint32_t bootCount;     // how many times the device has booted
extern uint32_t crashCount;    // abnormal resets (panic / watchdog / brownout)
extern char lastResetText[32]; // human readable reason for the previous boot
const char *aqiLongName(int aqi);

extern const int16_t TOUCH_RAW_MIN_X;
extern const int16_t TOUCH_RAW_MAX_X;
extern const int16_t TOUCH_RAW_MIN_Y;
extern const int16_t TOUCH_RAW_MAX_Y;
extern const unsigned long TOUCH_DEBOUNCE_MS;
extern const TouchButton SETTINGS_BUTTONS[];
extern const uint8_t SETTINGS_BUTTON_COUNT;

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
void notifyProvisionStatus(const char *status);
void handleWifiEvent(arduino_event_t *event);
void handleTouch();
bool readTouchPoint(int16_t *screenX, int16_t *screenY);
bool pointInButton(int16_t x, int16_t y, const TouchButton &button);
bool pointInRect(int16_t x, int16_t y, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH);
bool mapTouchCandidate(const TS_Point &point, uint8_t transform, int16_t *screenX, int16_t *screenY);
bool touchHitsRect(const TS_Point &point, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH);
void showSettingsPage();
void showClockPage();
void showWebModePage();
void handleSettingsAction(ButtonAction action);
void clearSavedWifiAndProvision();
const char *resetReasonText(esp_reset_reason_t reason);
void applyNightTheme();

// Touch calibration persistence + gesture support.
void loadTouchCalibration();
void saveTouchCalibration(int8_t transform);

// Web configuration + OTA entry points (defined in WebServices.cpp).
void startWebMode();
void stopWebMode();
void webModeLoop();
void drawWebModePage();

struct ClockSettings {
  char timezone[48];
  uint8_t brightness;
  uint8_t nightBrightness;
  uint8_t nightStart;
  uint8_t nightEnd;
  float latitude;
  float longitude;
  uint8_t hour24;   // 1 = 24-hour, 0 = 12-hour
  uint8_t face;     // ClockFace
  // --- Added 2026-09 (optional trailing fields 10..14 of the CFG command) ---
  uint8_t screenOff;        // 1 = blank/dim the screen during the window below
  uint8_t screenOffStart;   // 0..23
  uint8_t screenOffEnd;     // 0..23
  uint8_t autoBright;       // 1 = follow the ambient light sensor
  uint8_t lightDarkTheme;   // 1 = dark theme when the room is dark
};

struct ClockSchedule {
  bool enabled;
  bool alarm;
  uint8_t hour;
  uint8_t minute;
  uint8_t weekMask;
  uint8_t noticeMask;
  char title[25];
  char description[49];
};

extern ClockSettings deviceSettings;
extern ClockSchedule schedules[5];
extern char weatherText[32];
extern char weatherDetail[24];
extern char nextScheduleText[40];

void loadFeatureSettings();
void saveFeatureSettings();
void loadSchedules();
bool isNightHour(uint8_t hour);
void backlightSetup();
void updateBrightness();
void updateWeather();
void startWeatherTask();
void requestWeatherRefresh();
void updateScheduleState();
bool processFeatureCommand(const String &value, String &response);
void buildCfgResponse(String &out);
void buildScheduleResponse();
void buildVerResponse(String &out);
void drawFeaturePanels(bool force);

// --- Extra pages (defined in ClockUi.cpp) ---
extern const TouchButton TIME_SET_BUTTONS[];
extern const uint8_t TIME_SET_BUTTON_COUNT;
extern const TouchButton CALENDAR_BUTTONS[];
extern const uint8_t CALENDAR_BUTTON_COUNT;
extern const TouchButton CLOCK_FOOTER_BUTTONS[];
extern const uint8_t CLOCK_FOOTER_BUTTON_COUNT;

void showCalendarPage();
void showStatusPage();
void showTimeSetPage();
void drawCalendarPage(bool force);
void drawStatusPage(bool force);
void drawTimeSetPage(bool force);
void handleTimeSetAction(ButtonAction action);
void handleCalendarAction(ButtonAction action);
bool calendarTapAt(int16_t x, int16_t y);

// --- Sensors (defined in Sensors.cpp) ---
void sensorsSetup();
void sensorsLoop();
bool envSensorConfigured();
const char *envSensorLine();    // "24° 56%" or "--"
bool lightSensorConfigured();
int lightSensorPercent();       // 0..100, -1 when unavailable
int lightSensorRaw();           // raw ADC value (for calibrating the macros)
const char *lightSensorLine();  // "62%" or "--"

// --- Reliability + persistence (defined in FeatureServices.cpp) ---
void saveTimeSnapshot();
bool restoreTimeSnapshot();
void applyManualTime(struct tm &draft);
void markTimeSynced();
void recordBootInfo();
void updateTimePersistence();
void updateScreenOff();
void wakeScreen();
const char *timeSourceText();
