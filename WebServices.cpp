#include "ClockAppInternal.h"

// =========================================================================== //
// Web configuration + OTA + captive portal
// =========================================================================== //

static WebServer *webServer = nullptr;
static HTTPUpdateServer *httpUpdater = nullptr;
static DNSServer *dnsServer = nullptr;

static String configPageHtml() {
  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>";
  html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<title>ESP32 Clock</title>";
  html += "<style>body{font-family:system-ui,sans-serif;max-width:560px;margin:16px auto;padding:0 12px}";
  html += "h1{font-size:1.4rem}table{width:100%;border-collapse:collapse}";
  html += "td{padding:4px 8px;border-bottom:1px solid #ddd;font-size:0.9rem}";
  html += "td:first-child{color:#888;width:40%}";
  html += "a.btn{display:inline-block;padding:8px 16px;background:#4CAF50;color:#fff;";
  html += "text-decoration:none;border-radius:4px;margin:4px 0;font-size:0.9rem}</style></head><body>";
  html += "<h1>ESP32 网络时钟</h1><table>";

  html += "<tr><td>WiFi</td><td>" + WiFi.SSID() + "</td></tr>";
  html += "<tr><td>IP</td><td>" + WiFi.localIP().toString() + "</td></tr>";
  html += "<tr><td>固件版本</td><td>" + String(CLOCK_FIRMWARE_VERSION) + "</td></tr>";
  html += "<tr><td>协议版本</td><td>v" + String(CLOCK_PROTOCOL_VERSION) + "</td></tr>";
  html += "<tr><td>时区</td><td>" + String(deviceSettings.timezone) + "</td></tr>";
  html += "<tr><td>亮度</td><td>" + String(deviceSettings.brightness) + "%</td></tr>";
  html += "<tr><td>夜间亮度</td><td>" + String(deviceSettings.nightBrightness) + "%</td></tr>";
  html += "<tr><td>夜间时段</td><td>" + String(deviceSettings.nightStart) + ":00 - ";
  html += String(deviceSettings.nightEnd) + ":00</td></tr>";
  html += "<tr><td>经纬度</td><td>" + String(deviceSettings.latitude, 4) + ", ";
  html += String(deviceSettings.longitude, 4) + "</td></tr>";
  html += "<tr><td>时间制式</td><td>" + String(deviceSettings.hour24 ? "24小时" : "12小时") + "</td></tr>";
  html += "<tr><td>表盘</td><td>#" + String(deviceSettings.face) + "</td></tr>";
  html += "<tr><td>天气</td><td>" + String(weatherText) + "</td></tr>";
  html += "<tr><td>气温</td><td>" + String(weatherDetail) + "</td></tr>";
  html += "<tr><td>空气质量</td><td>" + String(airText) + "（" + String(aqiLongName(airAqi)) + "）</td></tr>";
  html += "<tr><td>PM2.5 / 紫外线</td><td>" + String(pmText) + " / " + String(uvText) + "</td></tr>";
  html += "<tr><td>日出 / 日落</td><td>" + String(sunText) + " / " + String(sunsetText) + "</td></tr>";
  html += "<tr><td>室内温湿度</td><td>" + String(envSensorLine()) + "（" + String(envSensorDiagLine()) + "）</td></tr>";
  html += "<tr><td>环境光</td><td>" + String(lightSensorLine()) + "（原始值 " + String(lightSensorRaw()) + "）</td></tr>";
  html += "<tr><td>深夜息屏</td><td>" + String(deviceSettings.screenOff ? "开 " : "关 ") +
          String(deviceSettings.screenOffStart) + ":00 - " + String(deviceSettings.screenOffEnd) + ":00</td></tr>";
  html += "<tr><td>光感自动亮度</td><td>" + String(deviceSettings.autoBright ? "开" : "关") + "</td></tr>";
  html += "<tr><td>光感自动深色</td><td>" + String(deviceSettings.lightDarkTheme ? "开" : "关") + "</td></tr>";
  html += "<tr><td>时间来源</td><td>" + String(timeSourceText()) + "</td></tr>";
  html += "<tr><td>运行时长</td><td>" + String(millis() / 1000UL / 3600UL) + " 小时</td></tr>";
  html += "<tr><td>空闲内存</td><td>" + String(ESP.getFreeHeap() / 1024) + " KB</td></tr>";
  html += "<tr><td>启动 / 异常</td><td>" + String(bootCount) + " / " + String(crashCount) +
          " 次，上次重启：" + String(lastResetText) + "</td></tr>";
  html += "</table>";
  html += "<p><a class='btn' href='/wifi'>WiFi 设置</a></p>";
  html += "<p><a class='btn' href='/settings'>环境与息屏</a></p>";
  html += "<p><a class='btn' href='/update'>固件升级 (OTA)</a></p>";
  html += "</body></html>";
  return html;
}

static String settingsPageHtml() {
  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>";
  html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<title>环境与息屏</title>";
  html += "<style>body{font-family:system-ui,sans-serif;max-width:420px;margin:16px auto;padding:0 12px}";
  html += "label{display:block;margin:10px 0;font-size:0.95rem}";
  html += "input[type=number]{width:80px;padding:6px;margin-left:6px}";
  html += "button{padding:10px 20px;background:#4CAF50;color:#fff;border:none;border-radius:4px;cursor:pointer;margin-top:8px}";
  html += "a{color:#4CAF50}</style></head><body>";
  html += "<h1>环境与息屏</h1>";
  html += "<form action='/settings/save' method='post'>";

  html += "<label><input type='checkbox' name='so' value='1'";
  if (deviceSettings.screenOff) html += " checked";
  html += "> 深夜息屏（息屏期间触摸即唤醒）</label>";

  html += "<label>息屏开始小时<input type='number' name='sos' min='0' max='23' value='";
  html += String(deviceSettings.screenOffStart) + "'></label>";
  html += "<label>息屏结束小时<input type='number' name='soe' min='0' max='23' value='";
  html += String(deviceSettings.screenOffEnd) + "'></label>";

  html += "<label><input type='checkbox' name='ab' value='1'";
  if (deviceSettings.autoBright) html += " checked";
  html += "> 光感自动亮度</label>";

  html += "<label><input type='checkbox' name='ld' value='1'";
  if (deviceSettings.lightDarkTheme) html += " checked";
  html += "> 光感自动深色主题</label>";

  html += "<button type='submit'>保存</button>";
  html += "</form>";
  html += "<p style='color:#888;font-size:0.85rem'>自动亮度需要背光接在可 PWM 的 GPIO（当前 TFT_BACKLIGHT_PIN=";
  html += String(TFT_BACKLIGHT_PIN) + "）；光感原始值见首页。</p>";
  html += "<p><a href='/'>返回</a></p>";
  html += "</body></html>";
  return html;
}

static String wifiPageHtml() {
  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>";
  html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<title>WiFi 设置</title>";
  html += "<style>body{font-family:system-ui,sans-serif;max-width:400px;margin:16px auto;padding:0 12px}";
  html += "input{display:block;width:100%;padding:8px;margin:6px 0;box-sizing:border-box}";
  html += "button{padding:10px 20px;background:#4CAF50;color:#fff;border:none;border-radius:4px;cursor:pointer}";
  html += "a{color:#4CAF50}</style></head><body>";
  html += "<h1>WiFi 设置</h1>";
  html += "<form action='/save' method='post'>";
  html += "<label>WiFi 名称 (SSID)</label>";
  html += "<input name='ssid' value='" + WiFi.SSID() + "' maxlength='32'>";
  html += "<label>密码 (留空则不修改)</label>";
  html += "<input name='pass' type='password' maxlength='64'>";
  html += "<button type='submit'>保存并重启</button>";
  html += "</form>";
  html += "<p><a href='/'>返回</a></p>";
  html += "</body></html>";
  return html;
}

static String apPageHtml() {
  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>";
  html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<title>ESP32 配网</title>";
  html += "<style>body{font-family:system-ui,sans-serif;max-width:400px;margin:16px auto;padding:0 12px}";
  html += "input{display:block;width:100%;padding:8px;margin:6px 0;box-sizing:border-box}";
  html += "button{padding:10px 20px;background:#4CAF50;color:#fff;border:none;border-radius:4px;cursor:pointer}</style></head><body>";
  html += "<h1>ESP32 时钟配网</h1>";
  html += "<form action='/save' method='post'>";
  html += "<label>WiFi 名称 (SSID)</label>";
  html += "<input name='ssid' maxlength='32'>";
  html += "<label>WiFi 密码</label>";
  html += "<input name='pass' type='password' maxlength='64'>";
  html += "<button type='submit'>连接并重启</button>";
  html += "</form>";
  html += "<p><a href='/update'>固件升级</a></p>";
  html += "</body></html>";
  return html;
}

static void handleSettingsSave() {
  // Checkboxes only appear in the POST body when ticked.
  deviceSettings.screenOff = webServer->arg("so").length() > 0 ? 1 : 0;
  deviceSettings.screenOffStart = (uint8_t)constrain(webServer->arg("sos").toInt(), 0, 23);
  deviceSettings.screenOffEnd = (uint8_t)constrain(webServer->arg("soe").toInt(), 0, 23);
  deviceSettings.autoBright = webServer->arg("ab").length() > 0 ? 1 : 0;
  deviceSettings.lightDarkTheme = webServer->arg("ld").length() > 0 ? 1 : 0;
  saveFeatureSettings();

  // Apply immediately: brightness, then a possible theme switch.
  updateBrightness();
  applyNightTheme();

  webServer->send(200, "text/html",
                  "<meta charset='utf-8'><p>保存成功</p><p><a href='/'>返回</a></p>");
}

static void handleSave() {
  String ssid = webServer->arg("ssid");
  String pass = webServer->arg("pass");
  if (ssid.length() == 0 || ssid.length() > 32) {
    webServer->send(400, "text/html", "SSID 无效 <a href='/'>返回</a>");
    return;
  }
  preferences.begin("clock-wifi", false);
  preferences.putString("ssid", ssid);
  if (pass.length() > 0 && pass.length() <= 64) {
    preferences.putString("password", pass);
  }
  preferences.end();
  webServer->send(200, "text/html", "保存成功，正在重启...");
  delay(500);
  ESP.restart();
}

void startWebMode() {
  if (webMode != WEB_OFF) return;

  if (WiFi.status() == WL_CONNECTED) {
    // ---- STA mode: serve on the existing WiFi connection ----
    webMode = WEB_STA;
    webServer = new WebServer(80);

    webServer->on("/", []() { webServer->send(200, "text/html", configPageHtml()); });
    webServer->on("/wifi", []() { webServer->send(200, "text/html", wifiPageHtml()); });
    webServer->on("/settings", []() { webServer->send(200, "text/html", settingsPageHtml()); });
    webServer->on("/save", HTTP_POST, handleSave);
    webServer->on("/settings/save", HTTP_POST, handleSettingsSave);

    httpUpdater = new HTTPUpdateServer();
    httpUpdater->setup(webServer);

    webServer->begin();

    if (MDNS.begin("clock")) {
      MDNS.addService("http", "tcp", 80);
    }
    Serial.print("Web config (STA): http://");
    Serial.println(WiFi.localIP());
    queueStatus("Web已启动");
  } else {
    // ---- AP mode: SoftAP + captive portal ----
    webMode = WEB_AP;
    WiFi.softAP("ESP32_Clock");
    delay(100);

    dnsServer = new DNSServer();
    dnsServer->start(53, "*", WiFi.softAPIP());

    webServer = new WebServer(80);

    webServer->on("/", []() { webServer->send(200, "text/html", apPageHtml()); });
    webServer->on("/settings", []() { webServer->send(200, "text/html", settingsPageHtml()); });
    webServer->on("/save", HTTP_POST, handleSave);
    webServer->on("/settings/save", HTTP_POST, handleSettingsSave);

    // Catch-all redirect for captive portal detection
    webServer->onNotFound([]() {
      webServer->sendHeader("Location", "http://192.168.4.1/");
      webServer->send(302, "text/plain", "");
    });

    httpUpdater = new HTTPUpdateServer();
    httpUpdater->setup(webServer);

    webServer->begin();

    Serial.println("Web config (AP): http://192.168.4.1");
    queueStatus("配网已启动");
  }
}

void stopWebMode() {
  if (webMode == WEB_OFF) return;

  if (webServer) {
    webServer->stop();
    webServer->close();
    delete webServer;
    webServer = nullptr;
  }
  if (httpUpdater) {
    delete httpUpdater;
    httpUpdater = nullptr;
  }
  if (dnsServer) {
    dnsServer->stop();
    delete dnsServer;
    dnsServer = nullptr;
  }
  if (webMode == WEB_AP) {
    WiFi.softAPdisconnect(true);
  }
  MDNS.end();

  webMode = WEB_OFF;
  Serial.println("Web mode stopped");
  queueStatus("Web已关闭");
}

void webModeLoop() {
  if (webMode == WEB_OFF) return;
  if (webServer) webServer->handleClient();
  if (dnsServer) dnsServer->processNextRequest();
}
