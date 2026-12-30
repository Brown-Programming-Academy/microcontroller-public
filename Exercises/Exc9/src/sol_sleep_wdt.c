// =====================================================================
// Exercise 9 - Sleep modes and watchdog timer (ESP32-S3, ESP-IDF)
// ---------------------------------------------------------------------
// No extra hardware, watch the Serial Monitor (115200).
//
// The demo repeats these three steps:
//   1. Light sleep - CPU pauses, RAM is kept, the code CONTINUES.
//   2. Deep sleep  - almost everything is off, waking up REBOOTS the chip.
//                    Only RTC memory is kept.
//   3. Task WDT    - a task stops "feeding" the watchdog, so the chip
//                    is reset. Then we start again from step 1.
//
// After every boot, esp_reset_reason() tells us which step we are in.
// =====================================================================
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#define LIGHT_SLEEP_SEC  3
#define DEEP_SLEEP_SEC   5
#define WDT_TIMEOUT_MS   3000
#define US_PER_SEC       1000000ULL


void app_main(void)
{
}
