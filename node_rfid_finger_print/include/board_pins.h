#ifndef BOARD_PINS_H
#define BOARD_PINS_H

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "sdkconfig.h"

#ifndef CONFIG_ACCESS_RELAY_ACTIVE_LEVEL
#define CONFIG_ACCESS_RELAY_ACTIVE_LEVEL 1
#endif

#ifndef CONFIG_ACCESS_RELAY_UNLOCK_PULSE_MS
#define CONFIG_ACCESS_RELAY_UNLOCK_PULSE_MS 5000
#endif

#define BOARD_RELAY_GPIO            GPIO_NUM_4
#define BOARD_RELAY_ACTIVE_LEVEL    CONFIG_ACCESS_RELAY_ACTIVE_LEVEL
#define BOARD_RELAY_RELEASE_DELAY_MS CONFIG_ACCESS_RELAY_UNLOCK_PULSE_MS

#define BOARD_I2C_SDA_GPIO          GPIO_NUM_8
#define BOARD_I2C_SCL_GPIO          GPIO_NUM_9
#define BOARD_I2C_PORT              (-1)
#define BOARD_I2C_SCL_HZ            25000
#define BOARD_MPR121_I2C_ADDR       0x5A

#define BOARD_SPI_HOST              SPI2_HOST
#define BOARD_RC522_CS_GPIO         GPIO_NUM_10
#define BOARD_RC522_MOSI_GPIO       GPIO_NUM_11
#define BOARD_RC522_SCK_GPIO        GPIO_NUM_12
#define BOARD_RC522_MISO_GPIO       GPIO_NUM_13
#define BOARD_RC522_RST_GPIO        GPIO_NUM_14

#define BOARD_TZM_UART              UART_NUM_1
#define BOARD_TZM_UART_PORT         UART_NUM_1
#define BOARD_TZM_ESP_TX_GPIO       GPIO_NUM_16
#define BOARD_TZM_ESP_RX_GPIO       GPIO_NUM_15
#define BOARD_TZM_TOUCH_OUT_GPIO    GPIO_NUM_17
#define BOARD_TZM_TOUCH_ACTIVE_LEVEL 1
#define BOARD_TZM_BAUD_RATE         115200

#define BOARD_ENROLL_BUTTON_GPIO    GPIO_NUM_0
#define BOARD_ENROLL_BUTTON_HOLD_MS 3000
#define BOARD_ENROLL_WINDOW_MS      30000

/*
 * Secret fingerprint-enrollment button, active high (press to 3.3 V, pull
 * down required). GPIO5 carries no boot-strapping role on ESP32-S3, so a
 * wire held low or high by external test equipment cannot perturb boot the
 * way it can on GPIO0. The enrollment it triggers announces itself nowhere
 * -- no display, no mesh status, no gateway event.
 */
#define BOARD_FP_ENROLL_BUTTON_GPIO GPIO_NUM_5
#define BOARD_FP_ENROLL_ACTIVE_LEVEL 1

#endif /* BOARD_PINS_H */
