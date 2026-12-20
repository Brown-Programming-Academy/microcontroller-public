// =====================================================================
// HW 5 - Digital level (ESP32-S3, ESP-IDF) - SOLUTION
// ---------------------------------------------------------------------
// Hardware:
//   MPU6050 accelerometer  - I2C   (SDA=8, SCL=9, addr 0x68)
//   MAX7219 8x8 LED matrix - SPI   (MOSI=11, SCLK=12, CS=10, write only)
//   PC / Serial Monitor    - UART0 (115200 8N1)
//
// Behavior:
//   Every 50ms read the acceleration, subtract the calibration offset and
//   draw ONE lit LED ("bubble") whose column/row follow the tilt.
//   UART commands:  zero | bright N | stream on|off
//   While streaming, a line is printed every 200ms.
// =====================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_err.h"

// ---------- pin assignment ----------
#define I2C_SDA_PIN  8
#define I2C_SCL_PIN  9
#define MPU_ADDR     0x68

#define SPI_MOSI_PIN 11
#define SPI_SCLK_PIN 12
#define SPI_CS_PIN   10

#define BAUD_RATE    115200

// ---------- settings ----------
#define LOOP_MS      50
#define STREAM_MS    200
#define ONE_G        16384          // MPU6050 at +-2g: 16384 LSB = 1g
#define LINE_MAX_LEN 32

// ---------- MPU6050 registers ----------
#define MPU_REG_WHO_AM_I   0x75
#define MPU_REG_PWR_MGMT_1 0x6B
#define MPU_REG_ACCEL_XOUT 0x3B

// ---------- MAX7219 registers ----------
#define MAX_REG_DECODE     0x09
#define MAX_REG_INTENSITY  0x0A
#define MAX_REG_SCANLIMIT  0x0B
#define MAX_REG_SHUTDOWN   0x0C
#define MAX_REG_TEST       0x0F     // rows use registers 0x01..0x08

static i2c_master_dev_handle_t mpu;
static spi_device_handle_t     max7219;

// =====================================================================
// I2C - MPU6050
// =====================================================================
static void i2c_setup(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port          = I2C_NUM_0,
        .sda_io_num        = I2C_SDA_PIN,
        .scl_io_num        = I2C_SCL_PIN,
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = MPU_ADDR,
        .scl_speed_hz    = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &mpu));
}

// Returns true if the sensor answered and is awake.
static bool mpu_init(void)
{
    uint8_t reg = MPU_REG_WHO_AM_I, id = 0;
    if (i2c_master_transmit_receive(mpu, &reg, 1, &id, 1, 100) != ESP_OK || id != 0x68) {
        printf("ERR: MPU6050 not found (WHO_AM_I = 0x%02X)\n", id);
        return false;
    }
    // the chip boots in sleep mode - clear the SLEEP bit
    uint8_t wake[2] = { MPU_REG_PWR_MGMT_1, 0x00 };
    if (i2c_master_transmit(mpu, wake, sizeof wake, 100) != ESP_OK) {
        printf("ERR: MPU6050 wake-up failed\n");
        return false;
    }
    printf("MPU6050 OK (WHO_AM_I = 0x%02X)\n", id);
    return true;
}

// One burst read of 6 bytes: XH XL YH YL ZH ZL (big-endian int16)
static bool mpu_read(int16_t *ax, int16_t *ay, int16_t *az)
{
    uint8_t reg = MPU_REG_ACCEL_XOUT, b[6];
    if (i2c_master_transmit_receive(mpu, &reg, 1, b, sizeof b, 100) != ESP_OK)
        return false;
    *ax = (int16_t)((b[0] << 8) | b[1]);
    *ay = (int16_t)((b[2] << 8) | b[3]);
    *az = (int16_t)((b[4] << 8) | b[5]);
    return true;
}

// =====================================================================
// SPI - MAX7219
// =====================================================================
static void spi_setup(void)
{
    spi_bus_config_t bus_cfg = {
        .mosi_io_num   = SPI_MOSI_PIN,
        .miso_io_num   = -1,
        .sclk_io_num   = SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = 1000000,
        .mode           = 0,
        .spics_io_num   = SPI_CS_PIN,
        .queue_size     = 1,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev_cfg, &max7219));
}

// One 16-bit frame: {address, data}. CS rises at the end -> command latched.
static void max_write(uint8_t addr, uint8_t data)
{
    uint8_t tx[2] = { addr, data };
    spi_transaction_t t = { .length = 16, .tx_buffer = tx };
    ESP_ERROR_CHECK(spi_device_transmit(max7219, &t));
}

static void max_clear(void)
{
    for (int row = 1; row <= 8; row++)
        max_write(row, 0x00);
}

static void max_init(void)
{
    max_write(MAX_REG_TEST,      0x00);   // normal operation
    max_write(MAX_REG_DECODE,    0x00);   // matrix, no BCD decode
    max_write(MAX_REG_SCANLIMIT, 0x07);   // all 8 rows
    max_write(MAX_REG_INTENSITY, 0x04);   // medium brightness
    max_write(MAX_REG_SHUTDOWN,  0x01);   // wake up
    max_clear();
    printf("MAX7219 OK\n");
}

// Light exactly one LED at (col,row), everything else off.
static void draw_bubble(int col, int row)
{
    for (int r = 0; r < 8; r++)
        max_write(r + 1, (r == row) ? (uint8_t)(0x80 >> col) : 0x00);
}

// =====================================================================
// Helpers
// =====================================================================
static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// -1g..+1g -> 0..7  (clamped, so tilting past 1g just stays at the edge)
static int accel_to_pos(int a)
{
    return clamp((a + ONE_G) * 8 / (2 * ONE_G), 0, 7);
}

// =====================================================================
// UART - command console
// =====================================================================
static void uart_setup(void)
{
    uart_config_t cfg = {
        .baud_rate = BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_0, &cfg));
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
}

static int16_t off_x, off_y;          // calibration offsets
static bool    streaming = true;
static int16_t last_ax, last_ay;      // latest RAW readings (for "zero")

static void run_command(char *line)
{
    int n;

    if (strcmp(line, "zero") == 0) {
        off_x = last_ax;
        off_y = last_ay;
        printf("OK offset: ax=%d ay=%d\n", off_x, off_y);
    } else if (sscanf(line, "bright %d", &n) == 1) {
        if (n < 0 || n > 15) {
            printf("ERR: bright must be 0-15\n");
        } else {
            max_write(MAX_REG_INTENSITY, (uint8_t)n);
            printf("OK bright=%d\n", n);
        }
    } else if (strcmp(line, "stream on") == 0) {
        streaming = true;
        printf("OK stream=on\n");
    } else if (strcmp(line, "stream off") == 0) {
        streaming = false;
        printf("OK stream=off\n");
    } else if (line[0] != '\0') {
        printf("ERR: unknown command\n");
    }
}

// Non-blocking: collect characters until '\n', then run the command.
static void poll_uart(void)
{
    static char line[LINE_MAX_LEN];
    static int  len = 0;
    uint8_t c;

    while (uart_read_bytes(UART_NUM_0, &c, 1, 0) == 1) {
        if (c == '\r') continue;
        if (c == '\n') {
            line[len] = '\0';
            len = 0;
            run_command(line);
        } else if (len < LINE_MAX_LEN - 1) {
            line[len++] = (char)c;
        }
    }
}

// =====================================================================
// main
// =====================================================================
void app_main(void)
{
    uart_setup();
    i2c_setup();
    spi_setup();
    max_init();
    bool sensor_ok = mpu_init();

    int since_print = 0;
    while (true) {
        poll_uart();

        int16_t ax, ay, az;
        if (!sensor_ok) {
            // sensor missing: keep retrying, don't crash
            sensor_ok = mpu_init();
        } else if (!mpu_read(&ax, &ay, &az)) {
            printf("ERR: MPU6050 read failed\n");
            sensor_ok = false;
        } else {
            last_ax = ax;
            last_ay = ay;
            int cx = ax - off_x, cy = ay - off_y;
            int col = accel_to_pos(cx), row = accel_to_pos(cy);
            draw_bubble(col, row);

            since_print += LOOP_MS;
            if (streaming && since_print >= STREAM_MS) {
                since_print = 0;
                printf("ax=%6d  ay=%6d  az=%6d  -> (col %d, row %d)\n", cx, cy, az, col, row);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(sensor_ok ? LOOP_MS : 1000));
    }
}
