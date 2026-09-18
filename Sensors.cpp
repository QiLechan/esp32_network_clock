#include "ClockAppInternal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// =========================================================================== //
// On-board sensors
//   - DHT11 / DHT22 indoor temperature + humidity (single wire)
//   - Photoresistor module (analog) as an ambient light meter
//
// Both are optional and controlled by compile-time macros in
// ClockAppInternal.h. With the defaults (ENV_SENSOR_TYPE 0, LIGHT_SENSOR_PIN
// -1) this file compiles to no-ops and needs no extra libraries.
// =========================================================================== //

#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
#include <DHT.h>
#endif

// --- State that always exists (the accessors below have to return something) ---
static char envLine[20] = "--";
static char envDiag[28] = "未启用";
static char lightLine[12] = "--";
static int lightRaw = 0;
static int lightPct = -1;

// --- DHT state (only when a sensor is configured) ---
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
static const unsigned long ENV_READ_INTERVAL_MS = 2000;  // DHT11 needs >= 1 s
static const uint8_t ENV_FAIL_LIMIT = 5;                 // stop showing a stale value
static DHT dhtSensor(ENV_SENSOR_PIN, ENV_SENSOR_TYPE);
static float envTemp = 0.0f;
static float envHum = 0.0f;
static uint8_t envFailStreak = 0;
static bool envEverRead = false;
static uint16_t envAttempts = 0;  // polls tried since boot
static uint16_t envGood = 0;      // polls that returned a usable value
static unsigned long lastEnvRead = 0;
#endif

// --- Ambient light state (only when a sensor is configured) ---
#if LIGHT_SENSOR_PIN >= 0
static const unsigned long LIGHT_READ_INTERVAL_MS = 1000;
static unsigned long lastLightRead = 0;
#endif

// =========================================================================== //
// Setup
// =========================================================================== //

void sensorsSetup() {
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
  dhtSensor.begin();
  Serial.print("DHT sensor on GPIO");
  Serial.println(ENV_SENSOR_PIN);

  // The data line must idle HIGH through the pull-up. A permanently LOW line
  // means the wire is swapped/shorting to GND, or the module has no power.
  pinMode(ENV_SENSOR_PIN, INPUT_PULLUP);
  delay(2);
  bool idlesHigh = digitalRead(ENV_SENSOR_PIN);
  Serial.print("DHT data line idle: ");
  Serial.println(idlesHigh ? "HIGH (ok)" : "LOW -> wiring / power problem");
  strncpy(envDiag, "等待首次读取", sizeof(envDiag) - 1);
  envDiag[sizeof(envDiag) - 1] = '\0';
#else
  Serial.println("Indoor temperature sensor: disabled (ENV_SENSOR_TYPE=0)");
#endif

#if LIGHT_SENSOR_PIN >= 0
  pinMode(LIGHT_SENSOR_PIN, INPUT);
  analogReadResolution(12);
  Serial.print("Light sensor on GPIO");
  Serial.println(LIGHT_SENSOR_PIN);
#else
  Serial.println("Light sensor: disabled (LIGHT_SENSOR_PIN=-1)");
#endif
}

// =========================================================================== //
// Availability
// =========================================================================== //

bool envSensorConfigured() {
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
  return true;
#else
  return false;
#endif
}

bool lightSensorConfigured() {
#if LIGHT_SENSOR_PIN >= 0
  return true;
#else
  return false;
#endif
}

const char *envSensorLine() {
  return envLine;
}

// "读取 3/12 成功" — lets the UI tell a dead sensor apart from a slow one.
const char *envSensorDiagLine() {
  return envDiag;
}

const char *lightSensorLine() {
  return lightLine;
}

int lightSensorPercent() {
  return lightPct;
}

int lightSensorRaw() {
  return lightRaw;
}

// =========================================================================== //
// Polling (called from the main loop, throttled internally)
// =========================================================================== //

static void pollEnvSensor() {
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
  if (millis() - lastEnvRead < ENV_READ_INTERVAL_MS) return;
  lastEnvRead = millis();

  float t = dhtSensor.readTemperature();
  float h = dhtSensor.readHumidity();

  // NaN means the checksum failed or the sensor did not answer.
  if (isnan(t) || isnan(h)) {
    if (envFailStreak < ENV_FAIL_LIMIT) envFailStreak++;
    if (envFailStreak >= ENV_FAIL_LIMIT) {
      strncpy(envLine, "--", sizeof(envLine) - 1);
      envLine[sizeof(envLine) - 1] = '\0';
    }
    return;
  }

  envFailStreak = 0;
  envTemp = t;
  envHum = h;
  snprintf(envLine, sizeof(envLine), "%.0f° %.0f%%", envTemp, envHum);
#endif
}

static void pollLightSensor() {
#if LIGHT_SENSOR_PIN >= 0
  if (millis() - lastLightRead < LIGHT_READ_INTERVAL_MS) return;
  lastLightRead = millis();

  // Average four samples to damp ADC noise.
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 4; i++) {
    sum += analogRead(LIGHT_SENSOR_PIN);
    delayMicroseconds(200);
  }
  int raw = (int)(sum / 4);

  int pct = map(raw, LIGHT_SENSOR_DARK_RAW, LIGHT_SENSOR_BRIGHT_RAW, 0, 100);
  pct = constrain(pct, 0, 100);

  lightRaw = raw;
  if (lightPct < 0) {
    lightPct = pct;  // first sample initialises the filter
  } else {
    lightPct = (lightPct * 3 + pct) / 4;  // exponential smoothing
  }
  snprintf(lightLine, sizeof(lightLine), "%d%%", lightPct);
#endif
}

void sensorsLoop() {
  pollEnvSensor();
  pollLightSensor();
}
