#ifndef WATCHDOG_H
#define WATCHDOG_H

#include <esp_task_wdt.h>

// Feed the task watchdog, but only from a task that is on it. The main loop
// joins the watchdog at the end of a paired boot; Wi-Fi setup, the welcome
// and the setup portal run before that (and the portal and the setup sleep
// take the task off it). There esp_task_wdt_reset() fails and logs
// "task not found" on every call, which flooded the serial port (thousands
// of lines, each written out synchronously) and slowed the setup screens.
// Call this, never esp_task_wdt_reset() directly (test/portal_speed_test.py).
inline void feedWatchdog() {
  if (esp_task_wdt_status(NULL) == ESP_OK) esp_task_wdt_reset();
}

#endif
