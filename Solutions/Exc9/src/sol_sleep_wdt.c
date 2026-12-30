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

// kept during deep sleep (stored in RTC memory)
static RTC_DATA_ATTR int saved_value;
// lost during deep sleep (stored in normal RAM)
static int lost_value;

// wait until all the text was sent, otherwise sleep cuts it in the middle
static void flush_console(void)
{
    fflush(stdout);
    uart_wait_tx_idle_polling(CONFIG_ESP_CONSOLE_UART_NUM);
}

static void light_sleep_demo(void)
{
    int counter = 42;   // normal variable in RAM

    printf("\n[1] Light sleep for %d seconds...\n", LIGHT_SLEEP_SEC);
    flush_console();

    int64_t start = esp_timer_get_time();
    esp_sleep_enable_timer_wakeup(LIGHT_SLEEP_SEC * US_PER_SEC);
    esp_light_sleep_start();                    // returns after wake up

    printf("    Woke up after %lld ms, counter is still %d\n",
           (esp_timer_get_time() - start) / 1000, counter);
}

static void deep_sleep_demo(void)
{
    saved_value = 1234;
    lost_value  = 5678;

    printf("\n[2] Deep sleep for %d seconds (saved_value = %d, lost_value = %d)...\n",
           DEEP_SLEEP_SEC, saved_value, lost_value);
    flush_console();

    esp_sleep_enable_timer_wakeup(DEEP_SLEEP_SEC * US_PER_SEC);
    esp_deep_sleep_start();                     // never returns
}

static void watchdog_demo(void)
{
    // the task WDT is already running (ESP-IDF default), change its settings
    esp_task_wdt_config_t config = {
        .timeout_ms     = WDT_TIMEOUT_MS,
        .idle_core_mask = 0,                    // watch only our task
        .trigger_panic  = true,                 // reset the chip on timeout
    };
    ESP_ERROR_CHECK(esp_task_wdt_reconfigure(&config));
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));    // NULL = current task

    printf("\n[3] Watchdog, timeout is %d ms\n", WDT_TIMEOUT_MS);

    for (int i = 1; i <= 5; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_task_wdt_reset();                   // feed the watchdog
        printf("    %d: fed the watchdog\n", i);
    }

    printf("    Task is \"stuck\" now, no more feeding...\n");
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void app_main(void)
{
    for (size_t i = 10; i > 0; i--)
    {
        vTaskDelay(pdMS_TO_TICKS(1000)); // let the monitor connect
        printf("Start in: %d\n", i);
    }
    
    switch (esp_reset_reason()) {
    case ESP_RST_DEEPSLEEP:
        printf("\nWoke up from deep sleep, saved_value = %d, lost_value = %d\n",
               saved_value, lost_value);
        watchdog_demo();
        break;

    case ESP_RST_TASK_WDT:
        printf("\nThe watchdog reset the chip!\n");
        break;

    default:
        printf("\nPower on / reset button\n");
        break;
    }

    light_sleep_demo();
    deep_sleep_demo();
}
