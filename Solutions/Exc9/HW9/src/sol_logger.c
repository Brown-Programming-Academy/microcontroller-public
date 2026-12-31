// =====================================================================
// HW 9 - Field data logger (ESP32-S3, ESP-IDF)
// ---------------------------------------------------------------------
// LED: GPIO5 -> 220 ohm -> LED -> GND
// Button: GPIO4 -> button -> GND (internal pull-up)
//
// The device is in deep sleep most of the time:
//   timer wake  - take one sample and go back to sleep
//   button wake - report mode (light sleep + watchdog)
// Data is kept in RTC memory that survives deep sleep AND watchdog reset.
// =====================================================================
#include <stdbool.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/uart.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#define LED_PIN            GPIO_NUM_5
#define BUTTON_PIN         GPIO_NUM_4

#define SAMPLE_PERIOD_SEC  10
#define REPORT_IDLE_MS     10000
#define HEARTBEAT_SEC      1
#define LONG_PRESS_MS      2000
#define WDT_TIMEOUT_MS     3000
#define HISTORY_SIZE       5
#define US_PER_SEC         1000000ULL
#define DATA_MAGIC         0x10663A7A

// RTC_DATA_ATTR is not enough here: it is loaded again from flash after a
// watchdog reset. RTC_NOINIT_ATTR is never initialized, so we check a magic
// number to know if the content is valid.
typedef struct {
    uint32_t magic;
    int sample_count;
    int wdt_resets;
    int samples[HISTORY_SIZE];      // circular buffer
} logger_data_t;

static RTC_NOINIT_ATTR logger_data_t data;

// wait until all the text was sent, otherwise sleep cuts it in the middle
static void flush_console(void)
{
    fflush(stdout);
    uart_wait_tx_idle_polling(CONFIG_ESP_CONSOLE_UART_NUM);
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool button_pressed(void)
{
    return gpio_get_level(BUTTON_PIN) == 0;
}

static void wait_release(void)
{
    while (button_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    vTaskDelay(pdMS_TO_TICKS(50));      // debounce
}

static void blink(int ms)
{
    gpio_set_level(LED_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(ms));
    gpio_set_level(LED_PIN, 0);
}

static void setup_pins(void)
{
    rtc_gpio_deinit(BUTTON_PIN);        // give the pin back after deep sleep

    gpio_reset_pin(BUTTON_PIN);
    gpio_set_direction(BUTTON_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BUTTON_PIN, GPIO_PULLUP_ONLY);
    gpio_sleep_sel_dis(BUTTON_PIN);     // same configuration in light sleep

    gpio_reset_pin(LED_PIN);
    gpio_set_direction(LED_PIN, GPIO_MODE_OUTPUT);
    gpio_sleep_sel_dis(LED_PIN);
}

static void go_deep_sleep(void)
{
    // a button that is still pressed would wake us immediately
    wait_release();
    printf("Going to deep sleep...\n");
    flush_console();

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_sleep_enable_timer_wakeup(SAMPLE_PERIOD_SEC * US_PER_SEC);

    // keep the RTC peripherals on, so the pull-up works during deep sleep
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    rtc_gpio_pullup_en(BUTTON_PIN);
    rtc_gpio_pulldown_dis(BUTTON_PIN);
    esp_sleep_enable_ext0_wakeup(BUTTON_PIN, 0);

    esp_deep_sleep_start();             // never returns
}

static void take_sample(void)
{
    int value = 20 + esp_random() % 16;     // simulated temperature 20..35

    data.samples[data.sample_count % HISTORY_SIZE] = value;
    data.sample_count++;

    printf("\nSample #%d: %d C\n", data.sample_count, value);
    blink(200);
}

static void print_report(void)
{
    int stored = data.sample_count < HISTORY_SIZE ? data.sample_count : HISTORY_SIZE;

    printf("\n===== REPORT =====\n");
    printf("Total samples:   %d\n", data.sample_count);

    if (stored == 0) {
        printf("No samples yet\n");
    } else {
        int min = 0, max = 0, sum = 0;

        printf("Last samples:    ");
        for (int i = 0; i < stored; i++) {      // oldest first
            int value = data.samples[(data.sample_count - stored + i) % HISTORY_SIZE];

            if (i == 0 || value < min) min = value;
            if (i == 0 || value > max) max = value;
            sum += value;
            printf("%d ", value);
        }
        printf("\nMin / Max / Avg: %d / %d / %.1f\n", min, max, (double)sum / stored);
    }

    printf("Watchdog resets: %d\n", data.wdt_resets);
    printf("==================\n");
}

// stop feeding the watchdog, it will reset the chip
static void hang(void)
{
    printf("\nLong press: the program is stuck now...\n");
    flush_console();
    gpio_set_level(LED_PIN, 1);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// called while the button is down, returns only after a short press
static void handle_press(void)
{
    int64_t start = now_ms();

    while (button_pressed()) {
        esp_task_wdt_reset();
        if (now_ms() - start >= LONG_PRESS_MS) {
            hang();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    vTaskDelay(pdMS_TO_TICKS(50));      // debounce
}

static void report_mode(void)
{
    // the press that woke us only opens the report
    wait_release();

    // the task WDT is already running (ESP-IDF default), change its settings
    esp_task_wdt_config_t config = {
        .timeout_ms     = WDT_TIMEOUT_MS,
        .idle_core_mask = 0,            // watch only our task
        .trigger_panic  = true,         // reset the chip on timeout
    };
    ESP_ERROR_CHECK(esp_task_wdt_reconfigure(&config));
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    print_report();

    // light sleep wakes on the button or after one second
    gpio_wakeup_enable(BUTTON_PIN, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup(HEARTBEAT_SEC * US_PER_SEC);

    int64_t last_press = now_ms();

    while (now_ms() - last_press < REPORT_IDLE_MS) {
        esp_task_wdt_reset();

        if (!button_pressed()) {
            flush_console();
            esp_light_sleep_start();    // returns after wake up
        }

        if (button_pressed()) {
            handle_press();
            print_report();
            last_press = now_ms();
        } else {
            blink(100);                 // heartbeat
        }
    }

    ESP_ERROR_CHECK(esp_task_wdt_delete(NULL));
    gpio_wakeup_disable(BUTTON_PIN);
}

void app_main(void)
{
    setup_pins();

    esp_reset_reason_t reason = esp_reset_reason();

    if (reason == ESP_RST_POWERON || data.magic != DATA_MAGIC) {
        data = (logger_data_t){ .magic = DATA_MAGIC };
    }

    switch (reason) {
    case ESP_RST_DEEPSLEEP:
        if (esp_sleep_get_wakeup_causes() & BIT(ESP_SLEEP_WAKEUP_EXT0)) {
            report_mode();
        } else {
            take_sample();
        }
        break;

    case ESP_RST_TASK_WDT:
        data.wdt_resets++;
        printf("\nThe watchdog reset the chip! (reset #%d)\n", data.wdt_resets);
        break;

    default:
        vTaskDelay(pdMS_TO_TICKS(2000));    // let the monitor connect
        printf("\n=== Field data logger ===\n");
        break;
    }

    go_deep_sleep();
}
