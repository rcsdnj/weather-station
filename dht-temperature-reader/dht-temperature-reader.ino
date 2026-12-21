// Indoor sensor: DHT22 (temperature, humidity) on an Arduino Nano ESP32.
//
// Board: "Arduino Nano ESP32" (package "Arduino ESP32 Boards").
// Libraries: "DHT sensor library" and "Adafruit Unified Sensor" (Library Manager).
// Linux upload: needs a udev rule for USB vendor 2341; if the board isn't found,
// double-tap reset (the LED pulses green) and upload again.
//
// Onboard RGB LED:
//   steady green      -> everything working
//   fast red blinking -> the DHT22 couldn't be read (check the data/power contacts)
//   slow red blinking -> readings couldn't be sent (Wi-Fi or server)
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

// Stored apart from the outdoor station (aht20-bmp280-reader).
const char* serverUrl = "http://rcsdnj-station.duckdns.org/api/interno";

#define DHTPIN D5      // DHT22 data pin
#define DHTTYPE DHT22

// The DHT22 can't be read more often than every 2 s; 10 s matches the outdoor station.
const unsigned long SEND_INTERVAL_MS = 10000;
const unsigned long WIFI_TIMEOUT_MS = 15000;
const uint16_t HTTP_TIMEOUT_MS = 5000;

DHT dht(DHTPIN, DHTTYPE);

unsigned long lastSend = 0;
bool firstSend = true;

// Faults since boot, printed after a fault so you can see whether a wiring fix helped.
unsigned long falhasSensor = 0;
unsigned long falhasEnvio = 0;
unsigned long envios = 0;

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

void conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.print("Conectando-se ao WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < WIFI_TIMEOUT_MS) {
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi conectado: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nFalha ao conectar ao WiFi.");
  }
}

// Reads the DHT22. Returns false if the reading failed or is impossible.
bool lerDht(float& temp, float& umid) {
  temp = dht.readTemperature();
  umid = dht.readHumidity();

  // The library returns NaN when the sensor doesn't answer or the checksum fails.
  if (isnan(temp) || isnan(umid)) {
    Serial.println("DHT22 não respondeu: verifique os contatos de dados e alimentação.");
    return false;
  }
  if (temp < -40 || temp > 80 || umid < 0 || umid > 100) {
    Serial.printf("DHT22 leitura fora da faixa: %.1f °C, %.1f %%\n", temp, umid);
    return false;
  }
  return true;
}

// Returns whether the server accepted the reading.
bool enviar(const char* payload) {
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.begin(serverUrl);
  http.addHeader("Content-Type", "application/json");

  sendBlink = true;
  int httpCode = http.POST((uint8_t*)payload, strlen(payload));
  bool ok = httpCode == HTTP_CODE_OK;
  if (ok) {
    Serial.printf("Enviado: %s\n", payload);
  } else if (httpCode > 0) {
    Serial.printf("Servidor recusou (%d): %s -> %s\n", httpCode, payload, http.getString().c_str());
  } else {
    Serial.printf("Erro ao enviar POST: %s\n", http.errorToString(httpCode).c_str());
  }
  http.end();
  return ok;
}

void imprimirFalhas() {
  Serial.printf("Falhas desde o início: sensor=%lu envio=%lu (envios ok=%lu)\n",
                falhasSensor, falhasEnvio, envios);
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
  conectarWiFi();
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
  float temp, umid;
  bool lido = lerDht(temp, umid);
  sensorFault = !lido;
  if (!lido) {
    falhasSensor++;
    imprimirFalhas();
    return;
  }

  char payload[64];
  snprintf(payload, sizeof(payload), "{\"temperatura\":%.1f,\"humidade\":%.1f}", temp, umid);

  conectarWiFi();
  bool enviado = WiFi.status() == WL_CONNECTED && enviar(payload);
  if (enviado) {
    envios++;
  } else {
    falhasEnvio++;
  }
  sendFault = !enviado;

  if (falhasSensor > 0 || falhasEnvio > 0) {
    imprimirFalhas();
  }
}
