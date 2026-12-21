// Outdoor station: AHT20 (temperature, humidity) + BMP280 (pressure) on an ESP32-S3.
// Set USE_DHT22 below to take temperature and humidity from a DHT22 instead,
// keeping the BMP280 for pressure.
//
// Board: "ESP32S3 Dev Module". For the N16R8 module set Flash Size 16MB,
// PSRAM "OPI PSRAM" and, to see Serial over the USB port, USB CDC On Boot "Enabled".
// Libraries: "Adafruit AHTX0", "Adafruit BMP280" and "DHT sensor library" (Library Manager).
//
// Onboard RGB LED:
//   steady green      -> everything working
//   fast red blinking -> a sensor couldn't be read (check SDA/SCL/DHT data/power contacts)
//   slow red blinking -> readings couldn't be sent (Wi-Fi or server)
//   one short blink   -> a reading is being sent (on top of any of the above)

#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#include <DHT.h>

// Wi-Fi credentials live in secrets.h, which git ignores.
// Copy secrets.example.h to secrets.h and fill it in.
#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Missing secrets.h: copy secrets.example.h to secrets.h and fill in your Wi-Fi network"
#endif

const char* serverUrl = "http://rcsdnj-station.duckdns.org/api/temperatura";

// I2C pins. 8/9 are the ESP32-S3 defaults; avoid GPIO 35-37 (used by the OPI PSRAM).
const int I2C_SDA = 8;
const int I2C_SCL = 9;

// Temperature and humidity source: true for a DHT22, false for the AHT20.
// DHT22 wiring: VCC -> 3V3, GND -> GND, DATA -> GPIO 4, with a 10 kΩ pull-up
// from DATA to 3V3 (most DHT22 modules on a small PCB already have it).
const bool USE_DHT22 = false;
const int DHT_PIN = 4;

// The onboard RGB LED is on GPIO 48 on most ESP32-S3 boards. If yours doesn't
// light up, try 38 (used on some DevKitC-1 v1.1 boards).
const uint8_t LED_PIN = RGB_BUILTIN;
const uint8_t LED_BRIGHTNESS = 40;  // 0-255; full brightness is dazzling

// Station altitude in metres, to convert to sea-level pressure (what weather
// services report). Leave at 0 to send the raw pressure at the sensor.
const float ALTITUDE_M = 0.0;

// The AHT20 heats itself if read more often than every few seconds, and the
// DHT22 can't be read more often than every 2 s.
const unsigned long SEND_INTERVAL_MS = 10000;
const unsigned long WIFI_TIMEOUT_MS = 15000;
const uint16_t HTTP_TIMEOUT_MS = 5000;

Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp(&Wire);
DHT dht(DHT_PIN, DHT22);
bool ahtReady = false;
bool bmpReady = false;

unsigned long lastSend = 0;
bool firstSend = true;

// Faults since boot, printed with every reading so you can see whether a wiring fix helped.
unsigned long falhasSensor = 0;
unsigned long falhasEnvio = 0;
unsigned long envios = 0;

// Read by the LED task. A sensor fault takes priority over a send fault.
volatile bool sensorFault = false;
volatile bool sendFault = false;
// Set when a POST starts; the LED task clears it and shows one short blink.
volatile bool sendBlink = false;

// ---------------------------------------------------------------------------
// LED. Runs in its own task, so it keeps blinking while Wi-Fi or HTTP blocks.

void led(uint8_t r, uint8_t g, uint8_t b) {
  rgbLedWrite(LED_PIN, r * LED_BRIGHTNESS / 255, g * LED_BRIGHTNESS / 255, b * LED_BRIGHTNESS / 255);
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
      led(color == LED_IS_RED ? 255 : 0, color == LED_IS_GREEN ? 255 : 0, 0);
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

// Each sensor is (re)started independently, so a loose wire on one
// doesn't stop the other, and a sensor that comes back is picked up again.
void iniciarSensores() {
  if (!USE_DHT22 && !ahtReady) {
    ahtReady = aht.begin(&Wire);
    Serial.println(ahtReady ? "AHT20 encontrado." : "AHT20 não encontrado.");
  }

  if (!bmpReady) {
    // Combo boards usually put the BMP280 at 0x77, some at 0x76.
    bmpReady = bmp.begin(BMP280_ADDRESS) || bmp.begin(BMP280_ADDRESS_ALT);
    if (bmpReady) {
      // Forced mode: the sensor measures once when asked and sleeps otherwise.
      bmp.setSampling(Adafruit_BMP280::MODE_FORCED,
                      Adafruit_BMP280::SAMPLING_X2,    // temperature (used for compensation)
                      Adafruit_BMP280::SAMPLING_X16,   // pressure
                      Adafruit_BMP280::FILTER_OFF,
                      Adafruit_BMP280::STANDBY_MS_1);
    }
    Serial.println(bmpReady ? "BMP280 encontrado." : "BMP280 não encontrado.");
  }
}

// Reads the AHT20. Returns false, and restarts the sensor next time, if the
// reading is impossible.
bool lerAht(float& temp, float& umid) {
  sensors_event_t humidityEvent, tempEvent;
  if (!aht.getEvent(&humidityEvent, &tempEvent)) {
    Serial.println("AHT20 não respondeu (I2C).");
    ahtReady = false;
    return false;
  }
  temp = tempEvent.temperature;
  umid = humidityEvent.relative_humidity;

  // All-zero bytes from the sensor decode as exactly -50 °C and 0 %: the data
  // never arrived, usually because of a bad contact on SDA, SCL or power.
  if (temp <= -49.9 && umid <= 0.1) {
    Serial.println("AHT20 leitura inválida (I2C): bytes zerados, verifique os contatos.");
    ahtReady = false;
    return false;
  }
  if (isnan(temp) || isnan(umid) || temp < -40 || temp > 85 || umid < 0 || umid > 100) {
    Serial.printf("AHT20 leitura fora da faixa: %.1f °C, %.1f %%\n", temp, umid);
    ahtReady = false;
    return false;
  }
  return true;
}

// Reads the DHT22. It has no bus to restart: a failed read comes back as NaN.
bool lerDht(float& temp, float& umid) {
  temp = dht.readTemperature();
  umid = dht.readHumidity();
  if (isnan(temp) || isnan(umid)) {
    Serial.println("DHT22 não respondeu: verifique o fio de dados, o pull-up e a alimentação.");
    return false;
  }
  if (temp < -40 || temp > 80 || umid < 0 || umid > 100) {
    Serial.printf("DHT22 leitura fora da faixa: %.1f °C, %.1f %%\n", temp, umid);
    return false;
  }
  return true;
}

const char* nomeSensor() { return USE_DHT22 ? "DHT22" : "AHT20"; }

// Pressure in hPa, or NAN if it couldn't be read.
float lerPressao() {
  if (!bmpReady) return NAN;
  if (!bmp.takeForcedMeasurement()) {
    Serial.println("BMP280 não respondeu (I2C).");
    bmpReady = false;
    return NAN;
  }

  float hPa = bmp.readPressure() / 100.0;
  if (isnan(hPa) || hPa < 300 || hPa > 1100) {
    Serial.printf("BMP280 leitura fora da faixa: %.1f hPa\n", hPa);
    bmpReady = false;
    return NAN;
  }
  return ALTITUDE_M == 0 ? hPa : bmp.seaLevelForAltitude(ALTITUDE_M, hPa);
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

void setup() {
  Serial.begin(115200);
  xTaskCreate(ledTask, "led", 2048, nullptr, 1, nullptr);

  Wire.begin(I2C_SDA, I2C_SCL);
  if (USE_DHT22) dht.begin();
  iniciarSensores();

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
  iniciarSensores();
  float temp = NAN, umid = NAN;
  bool tempOk = USE_DHT22 ? lerDht(temp, umid) : (ahtReady && lerAht(temp, umid));
  float pressao = lerPressao();
  bool sensoresOk = tempOk && !isnan(pressao);

  // Diagnostic: the BMP280's own thermometer, to compare with the main sensor.
  if (tempOk && bmpReady) {
    float bmpTemp = bmp.readTemperature();
    Serial.printf("Temperatura %s=%.2f °C  BMP280=%.2f °C  diferença=%.2f\n",
                  nomeSensor(), temp, bmpTemp, temp - bmpTemp);
  }

  if (!sensoresOk) falhasSensor++;
  sensorFault = !sensoresOk;

  // Without temperature and humidity there's nothing the server would accept.
  if (!tempOk) {
    Serial.printf("Falhas desde o início: sensor=%lu envio=%lu (envios ok=%lu)\n",
                  falhasSensor, falhasEnvio, envios);
    return;
  }

  // Pressure is optional, so a BMP280 fault still lets temperature and humidity through.
  char payload[96];
  if (isnan(pressao)) {
    snprintf(payload, sizeof(payload),
             "{\"temperatura\":%.1f,\"humidade\":%.1f}", temp, umid);
  } else {
    snprintf(payload, sizeof(payload),
             "{\"temperatura\":%.1f,\"humidade\":%.1f,\"pressao\":%.1f}", temp, umid, pressao);
  }

  conectarWiFi();
  bool enviado = WiFi.status() == WL_CONNECTED && enviar(payload);
  if (enviado) {
    envios++;
  } else {
    falhasEnvio++;
  }
  sendFault = !enviado;

  if (falhasSensor > 0 || falhasEnvio > 0) {
    Serial.printf("Falhas desde o início: sensor=%lu envio=%lu (envios ok=%lu)\n",
                  falhasSensor, falhasEnvio, envios);
  }
}
