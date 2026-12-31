// =====================================================================
// HW 9 - Field data logger (ESP32-S3, ESP-IDF)
// ---------------------------------------------------------------------
// LED: GPIO5 -> 220 ohm -> LED -> GND
// Button: GPIO4 -> button -> GND (internal pull-up)
//
// The requirements are in HW9_data_logger.png, hints in HW9_hints.png
// =====================================================================
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"

#define LED_PIN            GPIO_NUM_5
#define BUTTON_PIN         GPIO_NUM_4

#define SAMPLE_PERIOD_SEC  10
#define REPORT_IDLE_MS     10000
#define HEARTBEAT_SEC      1
#define LONG_PRESS_MS      2000
#define WDT_TIMEOUT_MS     3000
#define HISTORY_SIZE       5

void app_main(void)
{
}
