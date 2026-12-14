#include "ClockAppInternal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// =========================================================================== //
// On-board sensors
//   - DHT11 / DHT22 indoor temperature + humidity (single wire, bit-banged here)
//   - Photoresistor module (analog) as an ambient light meter
//
// Both are optional and controlled by compile-time macros in
// ClockAppInternal.h. With the defaults (ENV_SENSOR_TYPE 0, LIGHT_SENSOR_PIN
// -1) this file compiles to no-ops and needs no extra libraries.
//
// The DHT protocol is implemented here instead of using the Adafruit DHT
// library on purpose: that library only answers "failed", while the single most
// useful thing to know when a DHT shows no data is *which* failure it is:
//   - the line was never pulled high   -> wiring / power / missing pull-up
//   - the sensor never answered        -> not a DHT, dead, or under-voltage
//   - it answered but the bits timed out or the checksum is off -> the ESP32 was
//     interrupted mid-frame (harmless, retried automatically)
// Dropping the library also removes a dependency that has no ESP32-specific
// timing guarantees.
// =========================================================================== //

// --- State that always exists (the accessors below have to return something) ---
static char envLine[20] = "--";
static char envDiag[40] = "未启用";   // "无应答 上拉不稳 65535/65535" is the worst case
static char lightLine[12] = "--";
static int lightRaw = 0;
static int lightPct = -1;

// --- DHT state (only when a sensor is configured) ---
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
static const unsigned long ENV_READ_INTERVAL_MS = 2500;  // DHT needs >= 1 s
static const uint8_t ENV_FAIL_LIMIT = 5;                 // stop showing a stale value

static float envTemp = 0.0f;
static float envHum = 0.0f;
static uint8_t envFailStreak = 0;
static bool envEverRead = false;
static uint16_t envAttempts = 0;   // polls tried since boot
static uint16_t envGood = 0;       // polls that produced a usable value
static uint8_t envWiringScore = 0; // result of the last wiring probe (0..32)
static bool envPinUsable = true;   // false when the chip reserves this pin entirely
static unsigned long lastEnvRead = 0;
#endif

// --- Ambient light state (only when a sensor is configured) ---
#if LIGHT_SENSOR_PIN >= 0
static const unsigned long LIGHT_READ_INTERVAL_MS = 1000;
static unsigned long lastLightRead = 0;
static int lightLastRaw = -1;      // for the "reading never changes" detector
static int lightLastLoggedRaw = -1;  // last raw value sent to the serial log
static uint8_t lightStuckCount = 0;
static bool lightStuckWarned = false;
#endif

// =========================================================================== //
// Minimal DHT reader
// =========================================================================== //

// Why the last frame failed — this is what the UI shows.
enum DhtStatus : uint8_t {
  DHT_ST_OK = 0,
  DHT_ST_IDLE_LOW,      // data line was low before we even started
  DHT_ST_NO_RESPONSE,   // start pulse sent, sensor never answered
  DHT_ST_BIT_TIMEOUT,   // sensor answered, but a pulse never ended
  DHT_ST_CHECKSUM       // full frame received, checksum mismatch
};

#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
static const char *dhtStatusText(uint8_t status) {
  switch (status) {
    case DHT_ST_OK: return "正常";
    case DHT_ST_IDLE_LOW: return "线未拉高";
    case DHT_ST_NO_RESPONSE: return "无应答";
    case DHT_ST_BIT_TIMEOUT: return "时序异常";
    case DHT_ST_CHECKSUM: return "校验错";
    default: return "未知";
  }
}

// Block until the pin reads `level`. False means it never got there in time.
// Note the deliberate split from measure-below: a "wait for level" must never
// report success just because the level was already correct when we arrived,
// and it must never report failure for the same reason.
static bool waitForLevel(uint8_t pin, uint8_t level, uint32_t limitUs) {
  uint32_t start = micros();
  while (digitalRead(pin) != level) {
    if (micros() - start > limitUs) return false;
  }
  return true;
}

// Is anything actually wired to the data pin?
//
// The internal pull-up makes a *bare* pin read high too, so the idle check alone
// cannot tell "a module is connected" from "nothing is connected". This probe
// removes the internal pull-up: first drain the line low, then leave the pin
// high-impedance with no pull-up at all and sample it.
//   - a connected module holds the line high through its own 4.7k~10k pull-up
//     (and keeps doing so for the whole sampling window) -> almost all samples high
//   - a bare pin has nothing to charge it, so it stays near zero
// Returns how many of 32 samples read high.
static uint8_t dhtProbeWiring(uint8_t pin) {
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delayMicroseconds(50);  // drain the wire capacitance
  pinMode(pin, INPUT);    // high-Z: no internal pull-up
  delayMicroseconds(50);

  uint8_t highCount = 0;
  for (uint8_t i = 0; i < 32; i++) {
    if (digitalRead(pin) == HIGH) highCount++;
    delayMicroseconds(5);
  }
  pinMode(pin, INPUT_PULLUP);
  return highCount;
}

static const char *dhtWiringVerdict(uint8_t score) {
  if (score >= 24) return "有上拉";  // a powered module is on this pin
  if (score <= 8) return "线空载";   // nothing (or no pull-up) on this pin
  return "上拉不稳";                 // weak/absent pull-up, or a very long wire
}

// Read one 40-bit frame. `data` gets the 5 raw bytes (4 payload + checksum).
static uint8_t dhtReadRaw(uint8_t pin, uint8_t *data) {
  memset(data, 0, 5);

  // 1. With the pull-up the idle line must sit high. Staying low means the wire
  //    is swapped/shorted or the module has no supply at all.
  pinMode(pin, INPUT_PULLUP);
  delayMicroseconds(20);
  if (digitalRead(pin) == LOW) return DHT_ST_IDLE_LOW;

  // 2. Start signal: hold the line low, long enough for both sensor types.
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
#if ENV_SENSOR_TYPE == 22
  delay(2);   // DHT22 needs >= 1 ms
#else
  delay(20);  // DHT11 needs >= 18 ms; also accepted by the DHT22
#endif

  // 3. Release the line. The pull-up needs a few microseconds to charge the
  //    wire, so wait for the line to actually read high first: otherwise the
  //    tail of our own 20 ms start pulse would be mistaken for the sensor's
  //    answer and the whole frame would be read one phase out of step.
  pinMode(pin, INPUT_PULLUP);
  if (!waitForLevel(pin, HIGH, 50)) return DHT_ST_NO_RESPONSE;  // line held low

  // 4. Handshake. The sensor answers by pulling the line low for ~80 us, then
  //    releasing it high for ~80 us, then it starts the first bit with another
  //    low pulse. Each step waits for an *edge*, so a level that is already
  //    correct when we arrive cannot be mistaken for a timeout.
  if (!waitForLevel(pin, LOW, 250)) return DHT_ST_NO_RESPONSE;   // silence
  if (!waitForLevel(pin, HIGH, 250)) return DHT_ST_NO_RESPONSE;  // stuck low
  if (!waitForLevel(pin, LOW, 250)) return DHT_ST_NO_RESPONSE;   // stuck high

  // 5. Forty bits, each a ~50 us low pulse followed by a high pulse whose width
  //    encodes the value: ~26 us for a 0, ~70 us for a 1. Measuring wall-clock
  //    microseconds (instead of counting loop cycles) keeps the decision stable
  //    even when the WiFi ISR steals a few microseconds.
  const uint32_t ONE_THRESHOLD_US = 45;
  for (uint8_t i = 0; i < 40; i++) {
    if (!waitForLevel(pin, HIGH, 120)) return DHT_ST_BIT_TIMEOUT;  // low never ended
    uint32_t highStart = micros();
    if (!waitForLevel(pin, LOW, 120)) return DHT_ST_BIT_TIMEOUT;   // high never ended
    uint32_t highUs = micros() - highStart;

    data[i >> 3] <<= 1;
    if (highUs > ONE_THRESHOLD_US) data[i >> 3] |= 1;
  }

  // 6. Last byte is the checksum of the first four.
  if (data[4] != (uint8_t)((data[0] + data[1] + data[2] + data[3]) & 0xFF)) {
    return DHT_ST_CHECKSUM;
  }
  return DHT_ST_OK;
}

// Decode a valid frame according to the configured sensor type.
static void dhtDecode(const uint8_t *data, float *tempC, float *humidity) {
#if ENV_SENSOR_TYPE == 22
  *humidity = ((uint16_t)data[0] << 8 | data[1]) * 0.1f;
  uint16_t raw = ((uint16_t)(data[2] & 0x7F) << 8) | data[3];
  *tempC = raw * 0.1f;
  if (data[2] & 0x80) *tempC = -*tempC;
#else
  // DHT11 sends integer humidity/temperature plus a decimal byte each.
  *humidity = (float)data[0] + (float)data[1] * 0.1f;
  *tempC = (float)data[2];
  if (data[3] & 0x80) *tempC = -*tempC;
  *tempC += (float)(data[3] & 0x0F) * 0.1f;
#endif
}
#endif  // ENV_SENSOR_TYPE

// =========================================================================== //
// Setup
// =========================================================================== //

void sensorsSetup() {
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
  Serial.print("DHT sensor on GPIO");
  Serial.print(ENV_SENSOR_PIN);
#if ENV_SENSOR_TYPE == 22
  Serial.println(" (DHT22)");
#else
  Serial.println(" (DHT11)");
#endif

  // A pin the chip does not route to the GPIO matrix can never answer, however
  // the sensor is wired — and probing it is not harmless either: the wiring
  // probe drives the pin low, which on a flash-bus pin means driving the flash
  // bus. So the pin number is validated before anything touches the wire.
  const char *pinProblem = digitalPinProblem(ENV_SENSOR_PIN);
  if (pinProblem != nullptr) {
    Serial.print("DHT data pin GPIO");
    Serial.print(ENV_SENSOR_PIN);
    Serial.print("  <== 不可用: ");
    Serial.println(pinProblem);
    Serial.println("  -> 换一根空闲 GPIO 并同步修改 ENV_SENSOR_PIN；在那之前不再尝试读取");
    envPinUsable = false;
    strncpy(envDiag, "引脚被芯片占用", sizeof(envDiag) - 1);
    envDiag[sizeof(envDiag) - 1] = '\0';
    strncpy(envLine, "--", sizeof(envLine) - 1);
    envLine[sizeof(envLine) - 1] = '\0';
  } else {
    // One-shot check the user can read on the serial monitor: with the pull-up
    // fitted the line must idle high. Reading LOW here means the wire is swapped
    // or shorted to GND, or the module is not powered.
    pinMode(ENV_SENSOR_PIN, INPUT_PULLUP);
    delay(5);
    bool idlesHigh = digitalRead(ENV_SENSOR_PIN);
    Serial.print("DHT data line idle: ");
    Serial.println(idlesHigh ? "HIGH (ok)" : "LOW -> wiring / power problem");

    // With the internal pull-up removed, does anything external hold the line high?
    envWiringScore = dhtProbeWiring(ENV_SENSOR_PIN);
    Serial.print("DHT wiring probe: ");
    Serial.print(envWiringScore);
    Serial.print("/32 samples high -> ");
    Serial.println(dhtWiringVerdict(envWiringScore));
    Serial.println("  (>=24 = a module with its own pull-up is on this pin; <=8 = nothing wired here)");

    strncpy(envDiag, "等待首次读取", sizeof(envDiag) - 1);
    envDiag[sizeof(envDiag) - 1] = '\0';
  }
#else
  Serial.println("Indoor temperature sensor: disabled (ENV_SENSOR_TYPE=0)");
#endif

#if LIGHT_SENSOR_PIN >= 0
  pinMode(LIGHT_SENSOR_PIN, INPUT);
  analogReadResolution(12);
  Serial.print("Light sensor on GPIO");
  Serial.println(LIGHT_SENSOR_PIN);
  {
    int channel = adcChannelOf(LIGHT_SENSOR_PIN);
    if (channel >= 0) {
      // One-shot proof that the pin really is measuring: the channel number
      // says the chip routes this GPIO to ADC1, the first raw sample says the
      // wire is actually alive (a floating/no-ADC pin reads a fixed 0).
      Serial.print("  ADC1_CH");
      Serial.print(channel);
      Serial.print("，上电初值 raw=");
      Serial.println(analogRead(LIGHT_SENSOR_PIN));
    } else if (channel == -1) {
      Serial.println("  <== 本芯片这个引脚没有 ADC，读数只会恒为 0；请换到本芯片的 ADC1 引脚");
    } else if (channel == -2) {
      Serial.println("  (芯片型号未收录，跳过 ADC 引脚检查)");
    }
  }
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

// "无应答 0/12" — reason plus success rate, so the UI can tell a dead sensor
// apart from one that is merely being interrupted.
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
  // The pin is reserved by the chip: retrying can only produce the same answer,
  // and the diag line already says so. sensorsSetup() explained it once.
  if (!envPinUsable) return;
  if (millis() - lastEnvRead < ENV_READ_INTERVAL_MS) return;
  lastEnvRead = millis();

  uint8_t frame[5];
  uint8_t status = dhtReadRaw(ENV_SENSOR_PIN, frame);
  envAttempts++;

  if (status == DHT_ST_OK) {
    bool recovered = (envFailStreak > 0);
    float t = 0.0f;
    float h = 0.0f;
    dhtDecode(frame, &t, &h);
    envFailStreak = 0;
    envGood++;
    envTemp = t;
    envHum = h;
    snprintf(envLine, sizeof(envLine), "%.0f° %.0f%%", envTemp, envHum);

    if (!envEverRead || recovered) {
      envEverRead = true;
      Serial.print("DHT ok: ");
      Serial.print(envTemp, 1);
      Serial.print(" C, ");
      Serial.print(envHum, 1);
      Serial.println(" %");
    }
  } else {
    if (envFailStreak < 255) envFailStreak++;

    // Re-probe the wiring on the first miss of every streak: it separates
    // "nothing is wired to this pin" from "a module is there but stays silent",
    // which are the two very different causes of DHT_ST_NO_RESPONSE.
    if (envFailStreak == 1) envWiringScore = dhtProbeWiring(ENV_SENSOR_PIN);

    // Only log the first miss and the moment we give up, so the monitor stays
    // readable while the loop keeps retrying.
    if (envFailStreak == 1 || envFailStreak == ENV_FAIL_LIMIT) {
      Serial.print("DHT read failed: ");
      Serial.print(dhtStatusText(status));
      Serial.print(" (streak ");
      Serial.print(envFailStreak);
      Serial.print(") frame=");
      Serial.print(frame[0], HEX);
      Serial.print(" ");
      Serial.print(frame[1], HEX);
      Serial.print(" ");
      Serial.print(frame[2], HEX);
      Serial.print(" ");
      Serial.print(frame[3], HEX);
      Serial.print(" ");
      Serial.println(frame[4], HEX);
      if (status == DHT_ST_IDLE_LOW) {
        Serial.println("  -> data line is held low: check VCC/GND are not swapped and that the module is powered");
      } else if (status == DHT_ST_NO_RESPONSE) {
        Serial.print("  -> wiring probe: ");
        Serial.print(envWiringScore);
        Serial.print("/32 high -> ");
        Serial.println(dhtWiringVerdict(envWiringScore));
        if (envWiringScore <= 8) {
          Serial.println("     nothing is wired to this pin (or the module has no pull-up and no power).");
          Serial.println("     Check the jumper sits on the real GPIO and that the module gets VCC + GND.");
        } else {
          Serial.println("     a module IS on this pin and holds the line high, so it is powered -");
          Serial.println("     but it never answers. Wrong sensor type (not a DHT?), or a dead part.");
        }
      } else {
        Serial.println("  -> the sensor answered: this is timing noise under WiFi, it retries automatically");
      }
    }
    if (envFailStreak >= ENV_FAIL_LIMIT) {
      strncpy(envLine, "--", sizeof(envLine) - 1);
      envLine[sizeof(envLine) - 1] = '\0';
    }
  }

  // The wiring verdict only makes sense for a silent sensor; for the other
  // statuses the sensor clearly answered, so showing it would contradict itself.
  if (status == DHT_ST_NO_RESPONSE) {
    snprintf(envDiag, sizeof(envDiag), "%s %s %u/%u", dhtStatusText(status),
             dhtWiringVerdict(envWiringScore), (unsigned)envGood, (unsigned)envAttempts);
  } else {
    snprintf(envDiag, sizeof(envDiag), "%s %u/%u",
             dhtStatusText(status), (unsigned)envGood, (unsigned)envAttempts);
  }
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

  // A pin with no ADC channel — or one whose AO wire is not connected — does not
  // read "dark", it reads bit-identical numbers forever, because no measurement
  // is happening. A working ADC dithers by a count or two even under a fixed
  // light level, so a long run of exactly equal samples is the signature of
  // "this is not a reading". Report it once instead of letting it pass for a
  // permanently dark room.
  if (raw == lightLastRaw) {
    if (lightStuckCount < 255) lightStuckCount++;
  } else {
    lightStuckCount = 0;
    lightStuckWarned = false;
  }
  lightLastRaw = raw;

  if (lightStuckCount >= 20 && !lightStuckWarned) {
    lightStuckWarned = true;
    Serial.print("Light sensor: 读数连续 20 次完全一致 (raw=");
    Serial.print(raw);
    Serial.println(")，不像真实测量");
    Serial.println("  -> 该引脚可能没有 ADC 通道，或者 AO 线没接上；对照板子的 ADC 引脚重新接线");
  }

  int pct = map(raw, LIGHT_SENSOR_DARK_RAW, LIGHT_SENSOR_BRIGHT_RAW, 0, 100);
  pct = constrain(pct, 0, 100);

  // Serial visibility without flooding the monitor: the first sample always
  // prints, after that only a clearly visible change (>= 80 raw counts) does.
  if (lightLastLoggedRaw < 0 || abs(raw - lightLastLoggedRaw) >= 80) {
    lightLastLoggedRaw = raw;
    Serial.print("Light raw=");
    Serial.print(raw);
    Serial.print(" pct=");
    Serial.println(pct);
  }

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
