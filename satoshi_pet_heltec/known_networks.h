#pragma once
#include <Arduino.h>

// Wi-Fi networks the pet has joined (home, grandparents', a phone hotspot),
// newest first, up to KNOWN_NETS_MAX. Away from the last one, the pet looks
// for any of these and joins the strongest it can hear.
//
// Stored in their own flash namespace. The passwords sit there as the Wi-Fi
// driver already keeps the current one; a factory reset forgets them all.

static const int KNOWN_NETS_MAX = 5;

int knownNetsCount();
bool knownNetsGet(int index, String &ssid, String &pass);
// Puts this network first (adds it, or moves it up and updates its
// password). Writes flash only when something changed.
void knownNetsRemember(const String &ssid, const String &pass);
void knownNetsClear();

// Which known network to join from a finished scan: the strongest one in
// range, or -1. ssids/rssis are the scan results.
int knownNetsPick(const String *ssids, const int *rssis, int count);
