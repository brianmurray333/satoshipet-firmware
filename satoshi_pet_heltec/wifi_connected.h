#ifndef WIFI_CONNECTED_H
#define WIFI_CONNECTED_H

// "Connected!" after the pet joins a Wi-Fi network (0.1.38): a Wi-Fi sign
// whose arcs fill one by one, then a ripple goes out with twinkles, and
// "to <network>" under the title (wifi_connected.cpp).

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// How long it plays (the plain screen it replaced held for 1.5 s)
const unsigned long WIFI_CONNECTED_MS = 1800;

// Plays it (blocking, about WIFI_CONNECTED_MS, ~25 fps, watchdog fed); a
// press after the first part skips the rest. ssid: the network just joined
// (WiFi.SSID()); empty leaves the second line off.
void showWifiConnected(SSD1306Wire &d, const String &ssid);

// "to <ssid>" in the small font, cut with "..." to fit 124 px; "" if the
// name is empty. Sets the small font.
String wifiConnectedLine(SSD1306Wire &d, const String &ssid);

// One frame, t ms in (line from wifiConnectedLine). Calls display().
void drawWifiConnectedFrame(SSD1306Wire &d, unsigned long t, const String &line);

#endif
