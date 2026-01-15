#include <WiFi.h>
#include <HardwareSerial.h>
#include <TimeLib.h>
#include <TinyGPSPlus.h>
#include <ESPping.h>

#include <Update.h>
#include <ArduinoJson.h>
#include <AsyncTCP.h>           //by ESP32Async
#include <ESPAsyncWebServer.h>  //by ESP32Async

#include "WiFiNTPServer.h"  // Introduce NTPServer library
#include "html.h"           // Include the HTML header (html_mini.h)

// Current version
String versionString = "********";

// Set Wi-Fi information
const char* ssid = "********";
const char* password = "********";
IPAddress local_IP(********);
IPAddress gateway(********);
IPAddress subnet(********);
IPAddress primaryDNS(********);

// Wi-Fi connection status check
unsigned long lastCheck = 0;
int failCount = 0;

// TinyGPSPlus instance
TinyGPSPlus gps;

// Serial connection to GPS device
HardwareSerial ss(2);

// NTPServer instance
WiFiNTPServer ntpServer("GPS", L_NTP_STRAT_PRIMARY);

// Web server instance
AsyncWebServer server(80);

// Variable to store time information
struct tm newTime;
struct timeval tv;
bool ppsFlag = false;
int64_t lastPPSTime = 0;

// Buffer to store GPS NMEA sentences
String nmeaSentences[25];
int nmeaIndex = 0;

void IRAM_ATTR ppsInterrupt() {
  // PPS signal detection, set PPS signal flag
  lastPPSTime = esp_timer_get_time();  // Set lastPPSTime to the current time during initialization
  ppsFlag = true;
}

void gpsTask(void *parameter) {
  // ---initialization---//
  vTaskDelay(pdMS_TO_TICKS(2000));  // Delay for 2 seconds to allow the GPS to stabilize
  // Clear any remaining data in the UART buffer
  while (ss.available()) {
    ss.read();
  }
  // Wait for the first '$' to appear, ensuring a complete sentence
  while (true) {
    if (ss.read() == '$') {
      gps.encode('$');
      break;
    }
  }
  // ---Initialization complete---//
  
  for (;;) {
    // Read GPS NMEA data and pass it to TinyGPSPlus library for decoding
    while (ss.available()) {
      char c = ss.read();
      gps.encode(c);
      
      // Uncomment and monitor the GPS output on the serial port
      //Serial.print(c);
      
      if (c == '\n') {
        nmeaSentences[nmeaIndex] = ss.readStringUntil('\n');
        nmeaIndex = (nmeaIndex + 1) % 25;
      }
    }

    // If a PPS signal is received and the time since the last PPS signal is less than 1500 milliseconds, update the time
    if (ppsFlag && (esp_timer_get_time() - lastPPSTime < 1500)) {
      // Make sure the GPS time data is up to date, otherwise do not set the time
      if (gps.date.isUpdated() && gps.time.isUpdated() && gps.date.age() < 500 && gps.time.age() < 500) {
        // Update NTPServer reference time
        newTime.tm_year = gps.date.year() - 1900;
        newTime.tm_mon = gps.date.month() - 1;
        newTime.tm_mday = gps.date.day();
        newTime.tm_hour = gps.time.hour();
        newTime.tm_min = gps.time.minute();
        newTime.tm_sec = gps.time.second();

        // Use `lastPPSTime`, the microsecond time captured during the interrupt, 
        // as the base for setting the microsecond portion of the reference time
        ntpServer.setReferenceTime(newTime, lastPPSTime);

        // Update internal RTC time, which will be lost if power is off
        tv.tv_sec = mktime(&newTime);
        
        // The microsecond setting of `settimeofday` is set to 0 when the PPS pulse occurs
        tv.tv_usec = 0;
        settimeofday(&tv, NULL);

        ppsFlag = false;                     // Reset PPS signal flag
      }
    }

    // Delay to prevent tasks from taking up too much CPU time
    vTaskDelay(10 / portTICK_PERIOD_MS);
  }
}

// Delayed restart variable
volatile bool restartRequested = false;
unsigned long restartTime = 0;

void addCORS(AsyncWebServerResponse *response) {
  response->addHeader("Access-Control-Allow-Origin", "*");
  response->addHeader("Access-Control-Allow-Methods", "POST, OPTIONS");
  response->addHeader("Access-Control-Allow-Headers", "*");
}

void setup() {
  Serial.begin(9600);
  ss.begin(9600, SERIAL_8N1, 16, 17, false);  // GPS 9600 / RX 16 / TX 17
  pinMode(13, INPUT);                         // PPS13
  attachInterrupt(digitalPinToInterrupt(13), ppsInterrupt, RISING);

  WiFi.disconnect();    // Disconnect WiFi connection
  WiFi.mode(WIFI_STA);  // Client mode
  WiFi.config(local_IP, gateway, subnet, primaryDNS);
  WiFi.setHostname("ESP_32");
  WiFi.begin(ssid, password);
  delay(1000);
  
  xTaskCreatePinnedToCore(
    gpsTask,    // Task function
    "gpsTask",  // Task name
    4096,       // Task stack size
    NULL,       // Task parameters
    1,          // Task priority
    NULL,       // Task handle
    1           // Specify running on Core 1
  );

  ntpServer.begin();  // Initialize NTPServer
  ntpServer.setServerPrecision(0.000001);  // Set server precision to 1 microsecond

  // OTA Setup
  ArduinoOTA.onStart([]() {
    String type;
    if (ArduinoOTA.getCommand() == U_FLASH) {
      type = "sketch";
    } else {  // U_SPIFFS
      type = "filesystem";
    }
    deviceStatus = "Start updating " + type;
  });
  ArduinoOTA.onEnd([]() {
    deviceStatus = "Update finished";
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    deviceStatus = "Progress: " + String((progress / (total / 100))) + "%";
  });
  ArduinoOTA.onError([](ota_error_t error) {
    deviceStatus = "Error[" + String(error) + "]: ";
    if (error == OTA_AUTH_ERROR) {
      deviceStatus += "Auth Failed";
    } else if (error == OTA_BEGIN_ERROR) {
      deviceStatus += "Begin Failed";
    } else if (error == OTA_CONNECT_ERROR) {
      deviceStatus += "Connect Failed";
    } else if (error == OTA_RECEIVE_ERROR) {
      deviceStatus += "Receive Failed";
    } else if (error == OTA_END_ERROR) {
      deviceStatus += "End Failed";
    }
  });
  ArduinoOTA.setMdnsEnabled(false);
  ArduinoOTA.begin();

  // Define HTTP server
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(200, "text/html", index_html);
  });

  // Handle /api/data endpoint
  server.on("/api/data", HTTP_GET, [](AsyncWebServerRequest *request) {
    char timeBuf[20];
    snprintf(timeBuf, sizeof(timeBuf), "%04d/%02d/%02d %02d:%02d:%02d", gps.date.year(), gps.date.month(), gps.date.day(), gps.time.hour(), gps.time.minute(), gps.time.second());
    String nmeaData = "";
    for (int i = 0; i < 25; i++) {
      nmeaData += nmeaSentences[i] + "\n";
    }

    // Create a JSON object
    JsonDocument jsonDoc;
    jsonDoc["versionString"] = versionString;
    jsonDoc["GPStime"] = String(timeBuf);
    jsonDoc["nmeaData"] = nmeaData;

    String jsonResponse;
    serializeJson(jsonDoc, jsonResponse);
    AsyncWebServerResponse *response = request->beginResponse(200, "application/json", jsonResponse);
    addCORS(response);
    request->send(response);
  });

  // Handle /api/restart endpoint
  server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest *request) {
    AsyncWebServerResponse *response = request->beginResponse(200, "application/json", R"({"status":"restarting"})");
    addCORS(response);
    request->send(response);
    restartRequested = true;
    restartTime = millis() + 1000;
  });

  // Handle /api/update endpoint
  server.on(
    "/api/update", HTTP_POST,
    [](AsyncWebServerRequest *request) {
      // Do not respond here
    },
    [](AsyncWebServerRequest *request, const String &filename, size_t index, uint8_t *data, size_t len, bool final) {
      if (!index) {
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
          Update.printError(Serial);
        }
      }
      if (len) {
        if (Update.write(data, len) != len) {
          Update.printError(Serial);
        }
      }
      if (final) {
        if (Update.end(true)) {
          AsyncWebServerResponse *response = request->beginResponse(200, "application/json", "{\"status\":\"ok\",\"message\":\"update complete\"}");
          addCORS(response);
          request->send(response);
          restartRequested = true;
          restartTime = millis() + 1000;
        } else {
          AsyncWebServerResponse *response = request->beginResponse(500, "application/json", "{\"status\":\"fail\",\"message\":\"end error\"}");
          addCORS(response);
          request->send(response);
        }
      }
    });

  // Support OPTIONS preflight request
  server.on("/api/update", HTTP_OPTIONS, [](AsyncWebServerRequest *request) {
    AsyncWebServerResponse *response = request->beginResponse(200);
    addCORS(response);
    request->send(response);
  });

  server.begin();
}

void loop() {
  if (millis() - lastCheck >= 60000UL) {  // Check Wi-Fi connection status every 60 seconds
    lastCheck = millis();

    // Use ping to check 3 DNSs, once for each.
    bool pingFailed =
      !Ping.ping("********", 1) && !Ping.ping("********", 1) && !Ping.ping("********", 1);

    // Restart ESP32 after 3 consecutive failures
    if (pingFailed) {
      failCount++;
      // Serial.printf("[Ping] Failed #%d\n", failCount);
      if (failCount >= 3) {
        ESP.restart();
      }
    } else {
      failCount = 0;
    }
  }

  if (restartRequested && millis() >= restartTime) {
    ESP.restart();
  }
  
  ntpServer.update();  // Respond to NTP access
}
