#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <DHT.h>

// Wi-Fi information
const char* ssid = "403CLASS";
const char* password = "403CLASS";

// Supabase information
const char* SUPABASE_URL = "https://rzpdilrmcpjrybiejfyo.supabase.co";
const char* SUPABASE_KEY = "sb_publishable_fNATqMwCALDwqPKCPipP1A_APA3lBw7";

// LCD
LiquidCrystal_I2C lcd(0x27, 16, 2);

// DHT11
#define DHTPIN D5
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

// Web server
ESP8266WebServer server(80);

// Alarm
String alarmTime = "08:00";
bool alarmEnabled = true;
bool alarmRinging = false;

// Prevent repeated triggering within the same minute
long long lastTriggeredMinute = -1;

// Sensors
float temperature = 0;
float humidity = 0;

// Timers
unsigned long lastSensorRead = 0;
unsigned long lastCloudRead = 0;
unsigned long lastStatusUpload = 0;
unsigned long lastSettingsUpload = 0;

bool settingsNeedUpload = false;

// =====================================
// Supabase request
// =====================================
int supabaseRequest(
  String method,
  String endpoint,
  String payload,
  String &response
) {
  if (WiFi.status() != WL_CONNECTED) {
    return -1;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  // Limit time spent waiting for a Supabase response.
  http.setTimeout(2000);

  String url = String(SUPABASE_URL) + endpoint;

  if (!http.begin(client, url)) {
    return -1;
  }

  http.addHeader("apikey", SUPABASE_KEY);
  http.addHeader("Authorization", "Bearer " + String(SUPABASE_KEY));
  http.addHeader("Content-Type", "application/json");

  int code = -1;

  if (method == "GET") {
    code = http.GET();
  } else if (method == "PATCH") {
    http.addHeader("Prefer", "return=minimal");
    code = http.PATCH(payload);
  }

  response = "";

  if (code > 0) {
    response = http.getString();
  }

  Serial.printf("Supabase HTTP: %d\n", code);

  http.end();
  return code;
}

// =====================================
// Get alarm settings from Supabase
// =====================================
void syncSettingsFromSupabase() {
  String response;

  int code = supabaseRequest(
    "GET",
    "/rest/v1/clock_settings?id=eq.1&select=alarm_time,alarm_enabled",
    "",
    response
  );

  if (code < 200 || code >= 300) {
    return;
  }

  int p = response.indexOf("\"alarm_time\":\"");

  if (p >= 0) {
    p += 14;

    String newTime = response.substring(p, p + 5);

    if (newTime.length() == 5 && newTime.charAt(2) == ':') {
      if (newTime != alarmTime) {
        alarmTime = newTime;
        alarmRinging = false;
        lastTriggeredMinute = -1;
      }
    }
  }

  p = response.indexOf("\"alarm_enabled\":");

  if (p >= 0) {
    p += 16;

    bool newEnabled = response.substring(p, p + 4) == "true";

    if (newEnabled != alarmEnabled) {
      alarmEnabled = newEnabled;

      if (!alarmEnabled) {
        alarmRinging = false;
      } else {
        lastTriggeredMinute = -1;
      }
    }
  }

  Serial.println("Cloud settings synced");
  Serial.println(alarmTime);
}

// =====================================
// Save alarm settings to Supabase
// =====================================
void syncSettingsToSupabase() {
  String payload = "{";
  payload += "\"alarm_time\":\"" + alarmTime + "\",";
  payload += "\"alarm_enabled\":";
  payload += alarmEnabled ? "true" : "false";
  payload += "}";

  String response;

  int code = supabaseRequest(
    "PATCH",
    "/rest/v1/clock_settings?id=eq.1",
    payload,
    response
  );

  if (code >= 200 && code < 300) {
    settingsNeedUpload = false;
    Serial.println("Settings saved");
  }
}

// =====================================
// Upload temperature, humidity, and alarm status
// =====================================
void syncStatusToSupabase() {
  String payload = "{";

  payload += "\"temperature\":";
  payload += isnan(temperature) ? "null" : String(temperature, 1);

  payload += ",\"humidity\":";
  payload += isnan(humidity) ? "null" : String(humidity, 1);

  payload += ",\"alarm_ringing\":";
  payload += alarmRinging ? "true" : "false";

  payload += "}";

  String response;

  supabaseRequest(
    "PATCH",
    "/rest/v1/clock_status?id=eq.1",
    payload,
    response
  );
}

// =====================================
// Local web page
// =====================================
void handleRoot() {
  String html = R"rawliteral(
<!DOCTYPE html>
<html lang="ko">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Digital Clock</title>
</head>
<body>
<h1>Digital Clock</h1>
<p>현재 ESP8266의 로컬 페이지야.</p>
<p>외부 접속은 Vercel 웹사이트를 이용해 줘.</p>
</body>
</html>
)rawliteral";

  server.send(200, "text/html; charset=utf-8", html);
}

// =====================================
// Set alarm time
// =====================================
void handleSet() {
  if (server.hasArg("time")) {
    String t = server.arg("time");

    int h = t.substring(0, 2).toInt();
    int m = t.substring(3, 5).toInt();

    if (
      t.length() == 5 &&
      t.charAt(2) == ':' &&
      h >= 0 && h < 24 &&
      m >= 0 && m < 60
    ) {
      alarmTime = t;
      alarmRinging = false;
      lastTriggeredMinute = -1;
      settingsNeedUpload = true;
    }
  }

  server.send(200, "text/plain", "OK");
}

// =====================================
// Turn alarm off
// =====================================
void handleOff() {
  alarmEnabled = false;
  alarmRinging = false;
  settingsNeedUpload = true;

  server.send(200, "text/plain", "OFF");
}

// =====================================
// Turn alarm on
// =====================================
void handleOn() {
  alarmEnabled = true;
  alarmRinging = false;
  lastTriggeredMinute = -1;
  settingsNeedUpload = true;

  server.send(200, "text/plain", "ON");
}

// =====================================
// Return current status
// =====================================
void handleStatus() {
  time_t now = time(nullptr);
  struct tm* ti = localtime(&now);

  char ts[9] = "--:--:--";
  char ds[11] = "----/--/--";

  if (ti->tm_year > 100) {
    strftime(ts, sizeof(ts), "%H:%M:%S", ti);
    strftime(ds, sizeof(ds), "%Y/%m/%d", ti);
  }

  String json = "{";

  json += "\"time\":\"" + String(ts) + "\",";
  json += "\"date\":\"" + String(ds) + "\",";

  json += "\"temperature\":";
  json += isnan(temperature) ? "null" : String(temperature, 1);

  json += ",\"humidity\":";
  json += isnan(humidity) ? "null" : String(humidity, 1);

  json += ",\"alarmTime\":\"" + alarmTime + "\",";
  json += "\"enabled\":";
  json += alarmEnabled ? "true" : "false";

  json += ",\"ringing\":";
  json += alarmRinging ? "true" : "false";

  json += "}";

  server.send(200, "application/json", json);
}

// =====================================
// Check alarm
// =====================================
void checkAlarm() {
  time_t now = time(nullptr);
  struct tm* ti = localtime(&now);

  if (ti->tm_year <= 100) return;

  long long currentMinute = (long long)(now / 60);

  // Clear the alarm after its minute has passed.
  if (alarmRinging && currentMinute > lastTriggeredMinute) {
    alarmRinging = false;
    Serial.println("ALARM CLEARED");
    return;
  }

  if (!alarmEnabled || alarmRinging) return;

  char currentTime[6];
  strftime(currentTime, sizeof(currentTime), "%H:%M", ti);

  // Trigger alarm when the set time is reached.
  if (
    alarmTime == String(currentTime) &&
    currentMinute != lastTriggeredMinute
  ) {
    alarmRinging = true;
    lastTriggeredMinute = currentMinute;

    Serial.println("ALARM RINGING");
  }
}

// =====================================
// SETUP
// =====================================
void setup() {
  Serial.begin(115200);

  Wire.begin(D2, D1);

  lcd.init();
  lcd.backlight();

  dht.begin();

  lcd.print("WiFi Connecting");

  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.println("WiFi Connected");
  Serial.println(WiFi.localIP());

  configTime(
    9 * 3600,
    0,
    "pool.ntp.org",
    "time.nist.gov"
  );

  lcd.clear();
  lcd.print("Time Sync...");

  syncSettingsFromSupabase();

  server.on("/", handleRoot);
  server.on("/set", handleSet);
  server.on("/on", handleOn);
  server.on("/off", handleOff);
  server.on("/status", handleStatus);

  server.begin();

  Serial.println("Web Server Started");
}

// =====================================
// LOOP
// =====================================
void loop() {
  server.handleClient();

  unsigned long nowMs = millis();

  // Read sensor every 2 seconds.
  if (nowMs - lastSensorRead >= 2000) {
    lastSensorRead = nowMs;

    float t = dht.readTemperature();
    float h = dht.readHumidity();

    if (!isnan(t) && !isnan(h)) {
      temperature = t;
      humidity = h;
    }
  }

  // Check alarm.
  checkAlarm();

  // Upload changed alarm settings.
  if (
    settingsNeedUpload &&
    nowMs - lastSettingsUpload >= 1000
  ) {
    lastSettingsUpload = nowMs;
    syncSettingsToSupabase();
  }

  // Check cloud settings every 30 seconds instead of every 5 seconds.
  if (
    !settingsNeedUpload &&
    nowMs - lastCloudRead >= 30000
  ) {
    lastCloudRead = nowMs;
    syncSettingsFromSupabase();
  }

  // Upload status every 10 seconds instead of every 2 seconds.
  if (nowMs - lastStatusUpload >= 10000) {
    lastStatusUpload = nowMs;
    syncStatusToSupabase();
  }

  // Update LCD.
  time_t current = time(nullptr);
  struct tm* ti = localtime(&current);

  if (ti->tm_year > 100) {
    if (alarmRinging) {
      lcd.setCursor(0, 0);
      lcd.print("*** ALARM! ***  ");

      lcd.setCursor(0, 1);
      lcd.print("                ");
    } else {
      char ts[9];

      strftime(ts, sizeof(ts), "%H:%M:%S", ti);

      lcd.setCursor(0, 0);
      lcd.print(ts);
      lcd.print("        ");

      char sensor[17];

      snprintf(
        sensor,
        sizeof(sensor),
        "T:%2dC H:%2d%%",
        (int)temperature,
        (int)humidity
      );

      lcd.setCursor(0, 1);
      lcd.print(sensor);
      lcd.print("    ");
    }
  }

  delay(100);
}