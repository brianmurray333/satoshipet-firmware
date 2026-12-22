#pragma once

// WiFi setup portal: an open "SatoshiPet-Setup-XXXX" access point with a captive
// page that lists nearby networks, asks for the chosen network's password,
// then joins it. Replaces WiFiManager, whose fixed pages added a menu step,
// a slow blocking scan on every visit and hidden pages (firmware upload,
// erase) on an open network.
//
// Only four pages exist: /, /scan, /join and /connect (served by a small
// multi-connection HTTP server in setup_portal.cpp). Everything else
// redirects to / so phones open the captive sheet.

#include <Arduino.h>

// Draws a two-line status on the pet's screen (line2 may be nullptr).
typedef void (*PortalStatusFn)(const char *line1, const char *line2);

// Blocks until the pet joins a network that reaches the Ganamos server (true;
// credentials saved by the WiFi driver) or `timeoutMs` passes with nobody
// using the portal (false; 0 waits forever). While keepOpen() says so (e.g.
// plugged in), the timeout doesn't close it. Leaves the radio in station mode
// either way.
bool runSetupPortal(const char *apName, unsigned long timeoutMs, PortalStatusFn status, bool (*keepOpen)() = nullptr);

// This pet's setup network name: "SatoshiPet-Setup-" and four hex digits from
// its chip ID. Each pet's is its own, so a phone that joined one pet's setup
// network never drops onto another pet's (same name = same network to a
// phone) when the first one closes.
const char *setupApName();
