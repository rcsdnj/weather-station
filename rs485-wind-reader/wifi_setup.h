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
const unsigned long WIFI_OUTAGE_LIMIT_MS = 5 * 60 * 1000; // outage tolerated before setup mode
const unsigned long PORTAL_TIMEOUT_S = 180;

// Optional, in secrets.h: a password (8+ characters) for the setup network.
#ifdef PORTAL_PASSWORD
static_assert(sizeof(PORTAL_PASSWORD) > 8, "PORTAL_PASSWORD needs at least 8 characters");
const char* const portalPassword = PORTAL_PASSWORD;
#else
const char* const portalPassword = nullptr;
#endif

bool tryNetwork(const String& ssid, const String& password) {
  if (ssid.isEmpty()) return false;

  Serial.print("Connecting to Wi-Fi " + ssid);
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), password.c_str());
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_TIMEOUT_MS) {
    delay(500);
    Serial.print(".");
  }
  bool ok = WiFi.status() == WL_CONNECTED;
  Serial.println(ok ? "\nWi-Fi connected: " + WiFi.localIP().toString()
                    : String("\nCould not connect to Wi-Fi."));
  return ok;
}

// Blocks until a network is chosen and works, or the time runs out.
bool openPortal(const char* name) {
  Serial.printf("Setup mode: join the network \"%s\" and open http://192.168.4.1\n", name);

  WiFiManager wm;
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
  // The time limit restarts whenever the page is used. It must not wait for phones to
  // leave: one that remembers this network would keep the board away from the router.
  bool ok = wm.startConfigPortal(name, portalPassword);
  WiFi.mode(WIFI_STA);

  if (!ok) {
    Serial.println("Setup mode closed without a new network.");
    return false;
  }
  Preferences prefs;
  prefs.begin("wifi-setup", false);
  prefs.putString("ssid", WiFi.SSID());
  prefs.putString("password", WiFi.psk());
  prefs.end();
  Serial.println("Network saved: " + WiFi.SSID());
  return true;
}

// Call before every send. "name" is the setup network's name. "fault" is set while
// there is no network, so the LED shows it during setup mode too.
void connectWiFi(const char* name, volatile bool& fault) {
  static bool everConnected = false;
  static unsigned long lastOnline = 0;

  bool ok = WiFi.status() == WL_CONNECTED;
  if (!ok) ok = tryNetwork(WIFI_SSID, WIFI_PASSWORD);
  if (!ok) {
    fault = true;
    Preferences prefs;
    String ssid, password;
    if (prefs.begin("wifi-setup", true)) {  // fails if nothing was ever saved
      ssid = prefs.getString("ssid", "");
      password = prefs.getString("password", "");
      prefs.end();
    }
    ok = tryNetwork(ssid, password);
  }
  // Right after power-on, open setup mode at once. Later, only after a long outage.
  if (!ok && (!everConnected || millis() - lastOnline >= WIFI_OUTAGE_LIMIT_MS)) {
    ok = openPortal(name);
  }
  if (ok) {
    everConnected = true;
    lastOnline = millis();
  }
}
