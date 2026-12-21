// Wind sensor: RS485 (Modbus) anemometer on an Arduino Nano ESP32.
//
// Board: "Arduino Nano ESP32" (package "Arduino ESP32 Boards").
// Library: "ModbusMaster" (Library Manager).
//
// Onboard RGB LED:
//   steady green      -> everything working
//   fast red blinking -> the wind sensor couldn't be read (check the RS485 wiring and power)
//   slow red blinking -> readings couldn't be sent (Wi-Fi or server)
//   one short blink   -> a reading is being sent (on top of any of the above)

#include <WiFi.h>
#include <HTTPClient.h>
#include <ModbusMaster.h>

// Pinos RS485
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

const char* ssid = WIFI_SSID;
const char* password = WIFI_PASSWORD;

// URL do endpoint do servidor
const char* serverUrl = "http://rcsdnj-station.duckdns.org/api/vento";

// Modbus
ModbusMaster node;

unsigned long lastSend = 0;
const unsigned long intervalo = 1000;  // 10 segundos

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

void conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.print("Conectando-se ao WiFi");
  WiFi.begin(ssid, password);
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 15000) {
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi conectado: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nFalha ao conectar ao WiFi.");
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_BLUE, HIGH);  // blue is never used
  led(false, false);
  xTaskCreate(ledTask, "led", 2048, nullptr, 1, nullptr);

  // Configura RS485
  pinMode(MAX485_DE_RE, OUTPUT);
  digitalWrite(MAX485_DE_RE, LOW);
  Serial2.begin(4800, SERIAL_8N1, RS485_RX, RS485_TX);
  node.begin(1, Serial2);
  node.preTransmission(preTransmission);
  node.postTransmission(postTransmission);

  conectarWiFi();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    conectarWiFi();
    if (WiFi.status() != WL_CONNECTED) {
      sendFault = true;
      return;
    }
  }

  unsigned long now = millis();
  if (now - lastSend >= intervalo) {
    lastSend = now;

    float velocidade = -1.0;
    uint8_t result = node.readHoldingRegisters(0x0000, 1);
    sensorFault = result != node.ku8MBSuccess;
    if (result == node.ku8MBSuccess) {
      velocidade = node.getResponseBuffer(0) / 10.0;
      Serial.println("Velocidade lida: " + String(velocidade, 1) + " m/s");
    } else {
      Serial.println("Erro ao ler sensor: código " + String(result));
      return;
    }

    // Envia via HTTP
    HTTPClient http;
    http.begin(serverUrl);
    http.addHeader("Content-Type", "application/json");

    String payload = "{\"velocidade\":" + String(velocidade, 1) + "}";
    sendBlink = true;
    int httpCode = http.POST(payload);
    sendFault = httpCode != HTTP_CODE_OK;

    if (httpCode > 0) {
      Serial.println("POST enviado com sucesso:");
      Serial.println("Código: " + String(httpCode));
      Serial.println("Payload: " + payload);
    } else {
      Serial.println("Erro ao enviar POST: " + http.errorToString(httpCode));
    }

    http.end();
  }
}