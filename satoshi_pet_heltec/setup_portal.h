#pragma once

// WiFi setup portal: an open "SatoshiPet-Setup" access point with a captive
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

// Blocks until the pet joins a network (true; credentials saved by the WiFi
// driver) or `timeoutMs` passes with nobody using the portal (false; 0 waits
// forever). Leaves the radio in station mode either way.
bool runSetupPortal(const char *apName, unsigned long timeoutMs, PortalStatusFn status);
