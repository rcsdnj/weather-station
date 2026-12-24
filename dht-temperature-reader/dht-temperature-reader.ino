// Indoor sensor: DHT22 (temperature, humidity) on an Arduino Nano ESP32.
//
// Board: "Arduino Nano ESP32" (package "Arduino ESP32 Boards").
// Libraries: "DHT sensor library", "Adafruit Unified Sensor" and
// "WiFiManager" by tzapu (Library Manager).
// Linux upload: needs a udev rule for USB vendor 2341; if the board isn't found,
// double-tap reset (the LED pulses green) and upload again.
//
// Onboard RGB LED:
//   steady green      -> everything working
//   fast red blinking -> the DHT22 couldn't be read (check the data/power contacts)
//   slow red blinking -> readings couldn't be sent (Wi-Fi or server), or the
//                        board is in Wi-Fi setup mode (see wifi_setup.h)
//   one short blink   -> a reading is being sent (on top of any of the above)

#include <WiFi.h>
#include <HTTPClient.h>
#include <DHT.h>

// Wi-Fi credentials live in secrets.h, which git ignores.
// Copy secrets.example.h to secrets.h and fill it in.
#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Missing secrets.h: copy secrets.example.h to secrets.h and fill in your Wi-Fi network"
#endif
#include "wifi_setup.h"

// Network the board opens when it finds no known Wi-Fi (see wifi_setup.h).
// secrets.h can name it with SETUP_NETWORK_NAME.
#ifdef SETUP_NETWORK_NAME
const char* SETUP_NETWORK = SETUP_NETWORK_NAME;
#else
const char* SETUP_NETWORK = "Station-Indoor";
#endif

// The station's server comes from secrets.h, so one sketch serves every station.
#ifndef STATION_HOST
#error "Add STATION_HOST to secrets.h, e.g. #define STATION_HOST \"rcsdnj-station.duckdns.org\" (see secrets.example.h)"
#endif
const char* serverUrl = "http://" STATION_HOST "/api/indoor";

#define DHTPIN D5      // DHT22 data pin
#define DHTTYPE DHT22

// The DHT22 can't be read more often than every 2 s; 10 s matches the outdoor station.
const unsigned long SEND_INTERVAL_MS = 10000;
const uint16_t HTTP_TIMEOUT_MS = 5000;

DHT dht(DHTPIN, DHTTYPE);

unsigned long lastSend = 0;
bool firstSend = true;

// Faults since boot, printed after a fault so you can see whether a wiring fix helped.
unsigned long sensorFaultCount = 0;
unsigned long sendFaultCount = 0;
unsigned long sentCount = 0;

// Read by the LED task. A sensor fault takes priority over a send fault.
volatile bool sensorFault = false;
volatile bool sendFault = false;
// Set when a POST starts; the LED task clears it and shows one short blink.
volatile bool sendBlink = false;

// ---------------------------------------------------------------------------
// LED. The Nano ESP32 has three separate LEDs wired inverted: LOW turns one on.
// Runs in its own task, so it keeps blinking while Wi-Fi or HTTP blocks.

void led(bool red, bool green) {
  digitalWrite(LED_RED, red ? LOW : HIGH);
  digitalWrite(LED_GREEN, green ? LOW : HIGH);
}

enum LedColor { LED_OFF, LED_IS_RED, LED_IS_GREEN };

void ledTask(void*) {
  int shown = -1;
  bool blinking = false;
  uint32_t blinkStart = 0;

  for (;;) {
    uint32_t now = millis();
    bool sensor = sensorFault;
    bool send = sendFault;

    bool on = true;                              // steady green
    if (sensor) on = (now / 100) % 2 == 0;       // fast red
    else if (send) on = (now / 1000) % 2 == 0;   // slow red

    if (sendBlink) {
      sendBlink = false;
      blinking = true;
      blinkStart = now;
    }
    if (blinking) {
      // Fast blinking needs a longer pause, or the blink would be lost in it.
      if (now - blinkStart >= (sensor ? 400 : 120)) {
        blinking = false;
      } else if (send && !sensor) {
        on = !on;  // in the dark half of slow red, a short flash is what can be seen
      } else {
        on = false;
      }
    }

    int color = !on ? LED_OFF : (sensor || send) ? LED_IS_RED : LED_IS_GREEN;
    if (color != shown) {  // written only when it changes
      led(color == LED_IS_RED, color == LED_IS_GREEN);
      shown = color;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ---------------------------------------------------------------------------

// Reads the DHT22. Returns false if the reading failed or is impossible.
bool readDht(float& temp, float& humidity) {
  temp = dht.readTemperature();
  humidity = dht.readHumidity();

  // The library returns NaN when the sensor doesn't answer or the checksum fails.
  if (isnan(temp) || isnan(humidity)) {
    Serial.println("DHT22 did not respond: check the data and power contacts.");
    return false;
  }
  if (temp < -40 || temp > 80 || humidity < 0 || humidity > 100) {
    Serial.printf("DHT22 reading out of range: %.1f °C, %.1f %%\n", temp, humidity);
    return false;
  }
  return true;
}

// Returns whether the server accepted the reading.
bool sendReading(const char* payload) {
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.begin(serverUrl);
  http.addHeader("Content-Type", "application/json");

  sendBlink = true;
  int httpCode = http.POST((uint8_t*)payload, strlen(payload));
  bool ok = httpCode == HTTP_CODE_OK;
  if (ok) {
    Serial.printf("Sent: %s\n", payload);
  } else if (httpCode > 0) {
    Serial.printf("Server refused (%d): %s -> %s\n", httpCode, payload, http.getString().c_str());
  } else {
    Serial.printf("POST failed: %s\n", http.errorToString(httpCode).c_str());
  }
  http.end();
  return ok;
}

void printFaults() {
  Serial.printf("Faults since boot: sensor=%lu send=%lu (sent ok=%lu)\n",
                sensorFaultCount, sendFaultCount, sentCount);
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_BLUE, HIGH);  // blue is never used
  led(false, false);
  xTaskCreate(ledTask, "led", 2048, nullptr, 1, nullptr);

  dht.begin();

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  connectWiFi(SETUP_NETWORK, sendFault);
}

void loop() {
  unsigned long now = millis();
  if (!firstSend && now - lastSend < SEND_INTERVAL_MS) {
    delay(50);
    return;
  }
  // Counted from the attempt, so a failure waits a full interval instead of retrying at once.
  lastSend = now;
  firstSend = false;

  // Read first, so a sensor fault shows on the LED even while Wi-Fi is down.
  float temp, humidity;
  bool readOk = readDht(temp, humidity);
  sensorFault = !readOk;
  if (!readOk) {
    sensorFaultCount++;
    printFaults();
    return;
  }

  char payload[64];
  snprintf(payload, sizeof(payload), "{\"temperature\":%.1f,\"humidity\":%.1f}", temp, humidity);

  connectWiFi(SETUP_NETWORK, sendFault);
  bool ok = WiFi.status() == WL_CONNECTED && sendReading(payload);
  if (ok) {
    sentCount++;
  } else {
    sendFaultCount++;
  }
  sendFault = !ok;

  if (sensorFaultCount > 0 || sendFaultCount > 0) {
    printFaults();
  }
}
