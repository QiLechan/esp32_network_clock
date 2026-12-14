#include "ClockAppInternal.h"

class ProvisionServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *server) {
    queueStatus("手机连接");
  }

  void onDisconnect(BLEServer *server) {
    queueStatus("等手机");
    server->getAdvertising()->start();
  }
};

class WifiCredentialCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *characteristic) {
    String value = characteristic->getValue();

    // --- Read-only GET queries (do not modify settings) ---
    if (value.startsWith("GET|CFG")) {
      String rsp;
      buildCfgResponse(rsp);
      characteristic->setValue(rsp.c_str());
      characteristic->notify();
      return;
    }
    if (value.startsWith("GET|SCHED")) {
      // Sends one notify per occupied slot, then "SCHED_END".
      buildScheduleResponse();
      return;
    }
    if (value.startsWith("GET|VER")) {
      String rsp;
      buildVerResponse(rsp);
      characteristic->setValue(rsp.c_str());
      characteristic->notify();
      return;
    }

    // --- Write commands (CFG, SCHED) ---
    String featureResponse;
    if (processFeatureCommand(value, featureResponse)) {
      characteristic->setValue(featureResponse.c_str());
      characteristic->notify();
      queueStatus("设置已保存");
      return;
    }

    // --- WiFi provisioning (SSID|password) ---
    if (value.startsWith("WIFI|")) value = value.substring(5);

    int separator = value.indexOf('|');
    if (separator <= 0) {
      characteristic->setValue("ERR: write SSID|password");
      queueStatus("格式错误");
      return;
    }

    String ssid = value.substring(0, separator);
    String password = value.substring(separator + 1);
    if (ssid.length() == 0 || ssid.length() > 32 || password.length() > 64) {
      characteristic->setValue("ERR: too long");
      queueStatus("信息过长");
      return;
    }

    portENTER_CRITICAL(&statusMux);
    strncpy(pendingSsid, ssid.c_str(), sizeof(pendingSsid) - 1);
    pendingSsid[sizeof(pendingSsid) - 1] = '\0';
    strncpy(pendingPassword, password.c_str(), sizeof(pendingPassword) - 1);
    pendingPassword[sizeof(pendingPassword) - 1] = '\0';
    pendingBleCredentials = true;
    portEXIT_CRITICAL(&statusMux);

    notifyProvisionStatus("WIFI_CONNECTING");
    queueStatus("收到WiFi");
  }
};

void startProvisioning() {
  if (provisioningStarted) {
    return;
  }

  provisioningStarted = true;
  drawStatus("配网中");

  BLEDevice::init(PROV_SERVICE_NAME);

  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ProvisionServerCallbacks());

  BLEService *service = server->createService(BLE_PROV_SERVICE_UUID);
  BLECharacteristic *wifiCharacteristic = service->createCharacteristic(
    BLE_PROV_WIFI_CHAR_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY
  );
  wifiCharacteristic->addDescriptor(new BLE2902());
  wifiCharacteristic->setCallbacks(new WifiCredentialCallbacks());
  wifiCharacteristic->setValue("Write SSID|password");
  provisioningWifiCharacteristic = wifiCharacteristic;
  service->start();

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

  timeConfigured = false;
  // Keep a clock that already has a valid time on screen while the new
  // credentials connect; only fall back when there is nothing to show yet.
  if (clockState != TIME_READY) clockState = WAITING_FOR_WIFI;
  drawStatus("新WiFi");
  Serial.print("Connecting to WiFi SSID: ");
  Serial.println(ssid);

  WiFi.disconnect(true, true);
  delay(200);
  WiFi.mode(WIFI_STA);
  applyWifiRadioProfile();
  strncpy(activeProvisionSsid, ssid, sizeof(activeProvisionSsid) - 1);
  activeProvisionSsid[sizeof(activeProvisionSsid) - 1] = '\0';
  strncpy(activeProvisionPassword, password, sizeof(activeProvisionPassword) - 1);
  activeProvisionPassword[sizeof(activeProvisionPassword) - 1] = '\0';
  provisioningWifiAttemptActive = true;
  provisioningWifiAttemptStartedAt = millis();
  WiFi.begin(ssid, password);
}

void notifyProvisionStatus(const char *status) {
  if (provisioningWifiCharacteristic == nullptr) {
    return;
  }
  provisioningWifiCharacteristic->setValue(status);
  provisioningWifiCharacteristic->notify();
}

void handleWifiEvent(arduino_event_t *event) {
  switch (event->event_id) {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      queueStatus("WiFi已连");
      Serial.println("WiFi connected");
      break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      if (provisioningWifiAttemptActive) {
        provisioningWifiAttemptActive = false;
        // Commit credentials only after the new network has proved usable.
        preferences.begin("clock-wifi", false);
        preferences.putString("ssid", activeProvisionSsid);
        preferences.putString("password", activeProvisionPassword);
        preferences.end();
        // A network that just proved usable now counts as "known", so the next
        // boot waits the longer BLE fallback instead of the 8 s fresh-board one.
        wifiCredentialsKnown = true;
        notifyProvisionStatus("WIFI_CONNECTED");
      }
      // Do not freeze a clock that already has a valid time: appLoop() issues
      // the NTP request in the background and keeps TIME_READY meanwhile.
      if (clockState != TIME_READY) clockState = SYNCING_TIME;
      queueStatus("同步中");
      Serial.print("IP address: ");
      Serial.println(WiFi.localIP());
      break;

    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      timeConfigured = false;
      // A restored/manual/NTP time stays valid offline, so the face must keep
      // ticking instead of dropping into WAITING_FOR_WIFI and freezing.
      if (clockState != TIME_READY) clockState = WAITING_FOR_WIFI;
      queueStatus(provisioningStarted ? "配网中" : "WiFi断开");
      Serial.println("WiFi disconnected");
      break;

    default:
      break;
  }
}

void clearSavedWifiAndProvision() {
  preferences.begin("clock-wifi", false);
  preferences.remove("ssid");
  preferences.remove("password");
  preferences.end();

  wifiCredentialsKnown = false;
  timeConfigured = false;
  if (clockState != TIME_READY) clockState = WAITING_FOR_WIFI;
  WiFi.disconnect(true, true);
  delay(200);
  WiFi.mode(WIFI_STA);
  applyWifiRadioProfile();
  drawStatus("WiFi已清除");
  startProvisioning();
  drawSettingsInfoRows(true);
}
