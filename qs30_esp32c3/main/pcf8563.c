#include "pcf8563.h"

#include <stdint.h>
#include <string.h>

#include "board_config.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define PCF8563_REG_CONTROL1 0x00
#define PCF8563_REG_SECONDS  0x02
#define PCF8563_CONTROL1_STOP (1U << 5)
#define PCF8563_SECONDS_VL    (1U << 7)
#define PCF8563_TIMEOUT_MS    1000

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_device;
static SemaphoreHandle_t s_mutex;

static uint8_t bcd_encode(int value)
{
    return (uint8_t)(((value / 10) << 4) | (value % 10));
}

static bool bcd_decode(uint8_t value, int *result)
{
    int high = (value >> 4) & 0x0f;
    int low = value & 0x0f;
    if (high > 9 || low > 9) {
        return false;
    }
    *result = high * 10 + low;
    return true;
}

static bool is_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int days_in_month(int year, int month)
{
    static const uint8_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month == 2 && is_leap_year(year)) {
        return 29;
    }
    return days[month - 1];
}

bool pcf8563_datetime_is_valid(const pcf8563_datetime_t *datetime)
{
    if (datetime == NULL || datetime->year < 2000 || datetime->year > 2099 ||
        datetime->month < 1 || datetime->month > 12 || datetime->day < 1 ||
        datetime->hour < 0 || datetime->hour > 23 || datetime->minute < 0 ||
        datetime->minute > 59 || datetime->second < 0 || datetime->second > 59) {
        return false;
    }
    return datetime->day <= days_in_month(datetime->year, datetime->month);
}

static int calculate_weekday(int year, int month, int day)
{
    static const int offsets[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (month < 3) {
        year--;
    }
    return (year + year / 4 - year / 100 + year / 400 + offsets[month - 1] + day) % 7;
}

static esp_err_t read_registers(uint8_t reg, uint8_t *data, size_t length)
{
    return i2c_master_transmit_receive(s_device, &reg, 1, data, length, PCF8563_TIMEOUT_MS);
}

static esp_err_t write_registers(uint8_t reg, const uint8_t *data, size_t length)
{
    uint8_t buffer[8];
    if (length > sizeof(buffer) - 1) {
        return ESP_ERR_INVALID_SIZE;
    }
    buffer[0] = reg;
    memcpy(buffer + 1, data, length);
    return i2c_master_transmit(s_device, buffer, length + 1, PCF8563_TIMEOUT_MS);
}

esp_err_t pcf8563_init(void)
{
    if (s_device != NULL) {
        return ESP_OK;
    }

    s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_I2C_SDA_GPIO,
        .scl_io_num = BOARD_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_config, &s_bus);
    if (err != ESP_OK) {
        return err;
    }

    i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_PCF8563_ADDRESS,
        .scl_speed_hz = BOARD_I2C_FREQUENCY_HZ,
    };
    return i2c_master_bus_add_device(s_bus, &device_config, &s_device);
}

esp_err_t pcf8563_get_datetime(pcf8563_datetime_t *datetime, bool *valid)
{
    if (datetime == NULL || valid == NULL || s_device == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    uint8_t control1;
    uint8_t registers[7];
    esp_err_t err = read_registers(PCF8563_REG_CONTROL1, &control1, 1);
    if (err == ESP_OK) {
        err = read_registers(PCF8563_REG_SECONDS, registers, sizeof(registers));
    }
    xSemaphoreGive(s_mutex);
    if (err != ESP_OK) {
        return err;
    }

    pcf8563_datetime_t decoded = { 0 };
    int two_digit_year;
    bool bcd_valid =
        bcd_decode(registers[0] & 0x7f, &decoded.second) &&
        bcd_decode(registers[1] & 0x7f, &decoded.minute) &&
        bcd_decode(registers[2] & 0x3f, &decoded.hour) &&
        bcd_decode(registers[3] & 0x3f, &decoded.day) &&
        bcd_decode(registers[5] & 0x1f, &decoded.month) &&
        bcd_decode(registers[6], &two_digit_year);
    decoded.weekday = registers[4] & 0x07;
    decoded.year = 2000 + two_digit_year;

    *datetime = decoded;
    *valid = bcd_valid && !(registers[0] & PCF8563_SECONDS_VL) &&
             !(control1 & PCF8563_CONTROL1_STOP) && decoded.weekday <= 6 &&
             pcf8563_datetime_is_valid(&decoded);
    return ESP_OK;
}

esp_err_t pcf8563_set_datetime(const pcf8563_datetime_t *datetime)
{
    if (s_device == NULL || !pcf8563_datetime_is_valid(datetime)) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t registers[7] = {
        bcd_encode(datetime->second),
        bcd_encode(datetime->minute),
        bcd_encode(datetime->hour),
        bcd_encode(datetime->day),
        (uint8_t)calculate_weekday(datetime->year, datetime->month, datetime->day),
        bcd_encode(datetime->month), /* Century bit is clear for 2000-2099. */
        bcd_encode(datetime->year - 2000),
    };

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    uint8_t original_control1 = 0;
    bool control_read = false;
    esp_err_t err = read_registers(PCF8563_REG_CONTROL1, &original_control1, 1);
    control_read = (err == ESP_OK);
    if (err == ESP_OK) {
        uint8_t stopped_control1 = original_control1 | PCF8563_CONTROL1_STOP;
        err = write_registers(PCF8563_REG_CONTROL1, &stopped_control1, 1);
    }
    if (err == ESP_OK) {
        err = write_registers(PCF8563_REG_SECONDS, registers, sizeof(registers));
    }

    /* Always try to restart the oscillator if CONTROL1 was read successfully. */
    if (control_read) {
        uint8_t running_control1 = original_control1 & ~PCF8563_CONTROL1_STOP;
        esp_err_t restart_err = write_registers(PCF8563_REG_CONTROL1, &running_control1, 1);
        if (err == ESP_OK) {
            err = restart_err;
        }
    }
    xSemaphoreGive(s_mutex);
    return err;
}
