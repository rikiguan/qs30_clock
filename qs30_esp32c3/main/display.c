#include "display.h"

#include <stdint.h>

#include "board_config.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define SHIFT_REGISTER_COUNT 6

typedef struct {
    uint8_t stage;
    uint8_t q;
} output_pin_t;

/* stage is zero-based: 0 = the first 74HC595 connected to ESP32 DSIN. */
static const output_pin_t s_digit_map[4][10] = {
    {
        { 0, 6 }, { 0, 2 }, { 0, 3 }, { 0, 4 }, { 0, 1 },
        { 0, 0 }, { 1, 2 }, { 1, 1 }, { 0, 5 }, { 0, 7 },
    },
    {
        { 2, 2 }, { 1, 5 }, { 1, 6 }, { 1, 7 }, { 1, 4 },
        { 1, 3 }, { 2, 5 }, { 2, 4 }, { 2, 1 }, { 2, 3 },
    },
    {
        { 4, 3 }, { 3, 5 }, { 3, 6 }, { 3, 7 }, { 3, 4 },
        { 3, 3 }, { 4, 5 }, { 4, 4 }, { 4, 1 }, { 4, 2 },
    },
    {
        { 5, 6 }, { 5, 1 }, { 5, 2 }, { 5, 3 }, { 4, 7 },
        { 4, 6 }, { 5, 0 }, { 5, 7 }, { 5, 4 }, { 5, 5 },
    },
};

static const output_pin_t s_colon_outputs[] = {
    { 3, 2 }, /* ONE1 */
    { 3, 1 }, /* ONE2 */
};

static SemaphoreHandle_t s_mutex;

static inline void set_output(uint8_t registers[SHIFT_REGISTER_COUNT], output_pin_t output)
{
    registers[output.stage] |= (uint8_t)(1U << output.q);
}

static void shift_and_latch(const uint8_t registers[SHIFT_REGISTER_COUNT])
{
    gpio_set_level(BOARD_595_LATCH_GPIO, 0);

    /*
     * The first bit shifted through stage 1 eventually reaches stage 6 Q7.
     * Sending stage 6/Q7 first and stage 1/Q0 last therefore recreates each
     * byte's Q0..Q7 bitmap after 48 clocks.
     */
    for (int stage = SHIFT_REGISTER_COUNT - 1; stage >= 0; --stage) {
        for (int q = 7; q >= 0; --q) {
            gpio_set_level(BOARD_595_CLOCK_GPIO, 0);
            gpio_set_level(BOARD_595_DATA_GPIO, (registers[stage] >> q) & 1U);
            gpio_set_level(BOARD_595_CLOCK_GPIO, 1);
        }
    }
    gpio_set_level(BOARD_595_CLOCK_GPIO, 0);
    gpio_set_level(BOARD_595_LATCH_GPIO, 1);
    gpio_set_level(BOARD_595_LATCH_GPIO, 0);
}

esp_err_t display_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* Preset output latches before switching pins to output mode. */
    gpio_set_level(BOARD_HVEN_GPIO, BOARD_HVEN_INACTIVE_LEVEL);
    gpio_set_level(BOARD_595_OE_GPIO, BOARD_595_OE_DISABLED_LEVEL);

    gpio_config_t config = {
        .pin_bit_mask = (1ULL << BOARD_595_DATA_GPIO) |
                        (1ULL << BOARD_595_CLOCK_GPIO) |
                        (1ULL << BOARD_595_LATCH_GPIO) |
                        (1ULL << BOARD_HVEN_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config_t config_1 = {
        .pin_bit_mask =(1ULL << BOARD_595_OE_GPIO),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    esp_err_t err = gpio_config(&config);
    if (err != ESP_OK) {
        return err;
    }

    err = gpio_config(&config_1);
    if (err != ESP_OK) {
        return err;
    }

    gpio_set_level(BOARD_HVEN_GPIO, BOARD_HVEN_INACTIVE_LEVEL);
    gpio_set_level(BOARD_595_OE_GPIO, BOARD_595_OE_DISABLED_LEVEL);
    gpio_set_level(BOARD_595_DATA_GPIO, 0);
    gpio_set_level(BOARD_595_CLOCK_GPIO, 0);
    gpio_set_level(BOARD_595_LATCH_GPIO, 0);
    display_blank();
    return ESP_OK;
}

void display_set_high_voltage(bool enabled)
{
    gpio_set_level(BOARD_HVEN_GPIO,
                   enabled ? BOARD_HVEN_ACTIVE_LEVEL : BOARD_HVEN_INACTIVE_LEVEL);
    gpio_set_level(BOARD_595_OE_GPIO,enabled ? BOARD_595_OE_ENABLED_LEVEL : BOARD_595_OE_DISABLED_LEVEL);

}

void display_blank(void)
{
    uint8_t registers[SHIFT_REGISTER_COUNT] = { 0 };
    if (s_mutex != NULL) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        shift_and_latch(registers);
        xSemaphoreGive(s_mutex);
    }
}

void display_set_digits(const uint8_t digits[4], bool colon_on)
{
    if (digits == NULL || s_mutex == NULL) {
        return;
    }

    uint8_t registers[SHIFT_REGISTER_COUNT] = { 0 };
    for (int tube = 0; tube < 4; ++tube) {
        if (digits[tube] > 9) {
            return;
        }
        set_output(registers, s_digit_map[tube][digits[tube]]);
    }
    if (colon_on) {
        for (size_t i = 0; i < sizeof(s_colon_outputs) / sizeof(s_colon_outputs[0]); ++i) {
            set_output(registers, s_colon_outputs[i]);
        }
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    shift_and_latch(registers);
    xSemaphoreGive(s_mutex);
}

void display_set_time(int hour, int minute, bool colon_on)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return;
    }
    const uint8_t digits[4] = {
        (uint8_t)(hour / 10), (uint8_t)(hour % 10),
        (uint8_t)(minute / 10), (uint8_t)(minute % 10),
    };
    display_set_digits(digits, colon_on);
}
