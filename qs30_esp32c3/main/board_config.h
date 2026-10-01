#pragma once

#include "driver/gpio.h"

/* RTC */
#define BOARD_I2C_SCL_GPIO       GPIO_NUM_3
#define BOARD_I2C_SDA_GPIO       GPIO_NUM_4
#define BOARD_PCF8563_ADDRESS    0x51
#define BOARD_I2C_FREQUENCY_HZ   100000

/* Six cascaded 74HC595 devices */
#define BOARD_595_DATA_GPIO      GPIO_NUM_5
#define BOARD_595_CLOCK_GPIO     GPIO_NUM_6
#define BOARD_595_LATCH_GPIO     GPIO_NUM_7
#define BOARD_595_OE_GPIO        GPIO_NUM_1
#define BOARD_595_OE_DISABLED_LEVEL 1
#define BOARD_595_OE_ENABLED_LEVEL  0

/* Active-high board status LED; on means the AP and portal are ready. */
#define BOARD_STATUS_LED_GPIO    GPIO_NUM_0
#define BOARD_STATUS_LED_ON_LEVEL 1
#define BOARD_STATUS_LED_OFF_LEVEL 0

/* The button is active low. GPIO9 is also an ESP32-C3 strapping pin. */
#define BOARD_BUTTON_GPIO        GPIO_NUM_9

/* Change these two values after bench testing if the HV enable is inverted. */
#define BOARD_HVEN_GPIO          GPIO_NUM_10
#define BOARD_HVEN_ACTIVE_LEVEL  1
#define BOARD_HVEN_INACTIVE_LEVEL (!BOARD_HVEN_ACTIVE_LEVEL)
