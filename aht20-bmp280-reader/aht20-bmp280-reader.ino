// Outdoor station: AHT20 (temperature, humidity) + BMP280 (pressure) on an ESP32-S3.
//
// Board: "ESP32S3 Dev Module". For the N16R8 module set Flash Size 16MB,
// PSRAM "OPI PSRAM" and, to see Serial over the USB port, USB CDC On Boot "Enabled".
// Libraries: "Adafruit AHTX0" and "Adafruit BMP280" (Library Manager).

#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>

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

// Station altitude in metres, to convert to sea-level pressure (what weather
// services report). Leave at 0 to send the raw pressure at the sensor.
const float ALTITUDE_M = 0.0;

// The AHT20 heats itself if read more often than every few seconds.
const unsigned long SEND_INTERVAL_MS = 10000;
const unsigned long WIFI_TIMEOUT_MS = 15000;
const uint16_t HTTP_TIMEOUT_MS = 5000;

Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp(&Wire);
bool ahtReady = false;
bool bmpReady = false;

unsigned long lastSend = 0;
bool firstSend = true;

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
  if (!ahtReady) {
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

// Pressure in hPa, or NAN if it couldn't be read.
float lerPressao() {
  if (!bmpReady) return NAN;
  if (!bmp.takeForcedMeasurement()) {
    bmpReady = false;
    return NAN;
  }

  float hPa = bmp.readPressure() / 100.0;
  if (isnan(hPa) || hPa < 300 || hPa > 1100) {
    bmpReady = false;
    return NAN;
  }
  return ALTITUDE_M == 0 ? hPa : bmp.seaLevelForAltitude(ALTITUDE_M, hPa);
}

void enviar(const char* payload) {
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.begin(serverUrl);
  http.addHeader("Content-Type", "application/json");

  int httpCode = http.POST((uint8_t*)payload, strlen(payload));
  if (httpCode == HTTP_CODE_OK) {
    Serial.printf("Enviado: %s\n", payload);
  } else if (httpCode > 0) {
    Serial.printf("Servidor recusou (%d): %s -> %s\n", httpCode, payload, http.getString().c_str());
  } else {
    Serial.printf("Erro ao enviar POST: %s\n", http.errorToString(httpCode).c_str());
  }
  http.end();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(I2C_SDA, I2C_SCL);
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

  conectarWiFi();
  if (WiFi.status() != WL_CONNECTED) return;

  iniciarSensores();
  if (!ahtReady) return;

  sensors_event_t humidityEvent, tempEvent;
  if (!aht.getEvent(&humidityEvent, &tempEvent)) {
    Serial.println("Leitura inválida do AHT20.");
    ahtReady = false;
    return;
  }
  float temp = tempEvent.temperature;
  float umid = humidityEvent.relative_humidity;
  float pressao = lerPressao();

  // Pressure is optional, so a BMP280 fault still lets temperature and humidity through.
  char payload[96];
  if (isnan(pressao)) {
    snprintf(payload, sizeof(payload),
             "{\"temperatura\":%.1f,\"humidade\":%.1f}", temp, umid);
  } else {
    snprintf(payload, sizeof(payload),
             "{\"temperatura\":%.1f,\"humidade\":%.1f,\"pressao\":%.1f}", temp, umid, pressao);
  }
  enviar(payload);
}
