// Wind sensor: RS485 (Modbus) anemometer on an Arduino Nano ESP32.
//
// Board: "Arduino Nano ESP32" (package "Arduino ESP32 Boards").
// Libraries: "ModbusMaster" and "WiFiManager" by tzapu (Library Manager).
//
// Onboard RGB LED:
//   steady green      -> everything working
//   fast red blinking -> the wind sensor couldn't be read (check the RS485 wiring and power)
//   slow red blinking -> readings couldn't be sent (Wi-Fi or server), or the
//                        board is in Wi-Fi setup mode (see wifi_setup.h)
//   one short blink   -> a reading is being sent (on top of any of the above)

#include <WiFi.h>
#include <HTTPClient.h>
#include <ModbusMaster.h>

// RS485 pins
#define MAX485_DE_RE  D2
#define RS485_RX      D0
#define RS485_TX      D1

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
const char* SETUP_NETWORK = "Station-Wind";
#endif

// The station's server comes from secrets.h, so one sketch serves every station.
#ifndef STATION_HOST
#error "Add STATION_HOST to secrets.h, e.g. #define STATION_HOST \"rcsdnj-station.duckdns.org\" (see secrets.example.h)"
#endif
const char* serverUrl = "http://" STATION_HOST "/api/wind";

// Modbus
ModbusMaster node;

unsigned long lastSend = 0;
const unsigned long SEND_INTERVAL_MS = 1000;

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

void preTransmission() {
  digitalWrite(MAX485_DE_RE, HIGH);
}

void postTransmission() {
  digitalWrite(MAX485_DE_RE, LOW);
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_BLUE, HIGH);  // blue is never used
  led(false, false);
  xTaskCreate(ledTask, "led", 2048, nullptr, 1, nullptr);

  // Set up RS485
  pinMode(MAX485_DE_RE, OUTPUT);
  digitalWrite(MAX485_DE_RE, LOW);
  Serial2.begin(4800, SERIAL_8N1, RS485_RX, RS485_TX);
  node.begin(1, Serial2);
  node.preTransmission(preTransmission);
  node.postTransmission(postTransmission);

  connectWiFi(SETUP_NETWORK, sendFault);
}

void loop() {
  connectWiFi(SETUP_NETWORK, sendFault);
  if (WiFi.status() != WL_CONNECTED) return;

  unsigned long now = millis();
  if (now - lastSend >= SEND_INTERVAL_MS) {
    lastSend = now;

    float speed = -1.0;
    uint8_t result = node.readHoldingRegisters(0x0000, 1);
    sensorFault = result != node.ku8MBSuccess;
    if (result == node.ku8MBSuccess) {
      speed = node.getResponseBuffer(0) / 10.0;
      Serial.println("Speed read: " + String(speed, 1) + " m/s");
    } else {
      Serial.println("Sensor read failed: code " + String(result));
      return;
    }

    // Send over HTTP
    HTTPClient http;
    http.begin(serverUrl);
    http.addHeader("Content-Type", "application/json");

    String payload = "{\"speed\":" + String(speed, 1) + "}";
    sendBlink = true;
    int httpCode = http.POST(payload);
    sendFault = httpCode != HTTP_CODE_OK;

    if (httpCode > 0) {
      Serial.println("POST sent:");
      Serial.println("Code: " + String(httpCode));
      Serial.println("Payload: " + payload);
    } else {
      Serial.println("POST failed: " + http.errorToString(httpCode));
    }

    http.end();
  }
}