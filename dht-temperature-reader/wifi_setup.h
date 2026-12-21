// Wi-Fi connection with a setup mode, shared by the sketches.
// This file is identical in every sketch folder: change one, copy it to the others.
//
// Networks are tried in this order:
//   1. the one in secrets.h (skipped if WIFI_SSID is "")
//   2. the last one chosen in setup mode, kept in flash
//   3. setup mode: the board opens its own Wi-Fi network. Join it with a phone and
//      a page opens (or go to http://192.168.4.1) where you pick the network.
//
// Setup mode closes after a few minutes and the known networks are tried again,
// so a board recovers by itself when the router was only slow or switched off.
//
// Library: "WiFiManager" by tzapu (Library Manager).
#pragma once

#include <WiFi.h>
#include <WiFiManager.h>
#include <Preferences.h>

const unsigned long WIFI_TIMEOUT_MS = 15000;               // for each known network
const unsigned long WIFI_OFFLINE_ANTES_MS = 5 * 60 * 1000; // outage tolerated before setup mode
const unsigned long PORTAL_TIMEOUT_S = 180;

// Optional, in secrets.h: a password (8+ characters) for the setup network.
#ifdef PORTAL_PASSWORD
static_assert(sizeof(PORTAL_PASSWORD) > 8, "PORTAL_PASSWORD needs at least 8 characters");
const char* const portalPassword = PORTAL_PASSWORD;
#else
const char* const portalPassword = nullptr;
#endif

bool tentarRede(const String& ssid, const String& senha) {
  if (ssid.isEmpty()) return false;

  Serial.print("Conectando-se ao WiFi " + ssid);
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), senha.c_str());
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < WIFI_TIMEOUT_MS) {
    delay(500);
    Serial.print(".");
  }
  bool ok = WiFi.status() == WL_CONNECTED;
  Serial.println(ok ? "\nWiFi conectado: " + WiFi.localIP().toString()
                    : String("\nFalha ao conectar ao WiFi."));
  return ok;
}

// Blocks until a network is chosen and works, or the time runs out.
bool abrirPortal(const char* nome) {
  Serial.printf("Modo de configuração: conecte-se à rede \"%s\" e abra http://192.168.4.1\n", nome);

  WiFiManager wm;
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
  // The time limit restarts whenever the page is used. It must not wait for phones to
  // leave: one that remembers this network would keep the board away from the router.
  bool ok = wm.startConfigPortal(nome, portalPassword);
  WiFi.mode(WIFI_STA);

  if (!ok) {
    Serial.println("Modo de configuração encerrado sem uma rede nova.");
    return false;
  }
  Preferences prefs;
  prefs.begin("wifi-setup", false);
  prefs.putString("ssid", WiFi.SSID());
  prefs.putString("senha", WiFi.psk());
  prefs.end();
  Serial.println("Rede salva: " + WiFi.SSID());
  return true;
}

// Call before every send. "nome" is the setup network's name. "falha" is set while
// there is no network, so the LED shows it during setup mode too.
void conectarWiFi(const char* nome, volatile bool& falha) {
  static bool jaConectou = false;
  static unsigned long ultimaConexao = 0;

  bool ok = WiFi.status() == WL_CONNECTED;
  if (!ok) ok = tentarRede(WIFI_SSID, WIFI_PASSWORD);
  if (!ok) {
    falha = true;
    Preferences prefs;
    String ssid, senha;
    if (prefs.begin("wifi-setup", true)) {  // fails if nothing was ever saved
      ssid = prefs.getString("ssid", "");
      senha = prefs.getString("senha", "");
      prefs.end();
    }
    ok = tentarRede(ssid, senha);
  }
  // Right after power-on, open setup mode at once. Later, only after a long outage.
  if (!ok && (!jaConectou || millis() - ultimaConexao >= WIFI_OFFLINE_ANTES_MS)) {
    ok = abrirPortal(nome);
  }
  if (ok) {
    jaConectou = true;
    ultimaConexao = millis();
  }
}
