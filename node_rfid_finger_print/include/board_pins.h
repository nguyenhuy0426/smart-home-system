#ifndef BOARD_PINS_H
#define BOARD_PINS_H

/*
 * Single source of truth for the ESP32-S3-DevKitC-1 access-node wiring.
 * Keep every physical GPIO here so duplicate ownership fails at compile time.
 */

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

#ifndef CONFIG_ACCESS_OLED_CONTROLLER_SSD1306
#define CONFIG_ACCESS_OLED_CONTROLLER_SSD1306 1
#endif

/* Relay module input. The module must contain a GPIO-compatible driver stage;
 * GPIO4 must never drive a bare relay coil. VCC is a module property, not an
 * ESP32 firmware setting, and must be checked on the actual relay module. */
#define BOARD_RELAY_GPIO            GPIO_NUM_4
#define BOARD_RELAY_ACTIVE_LEVEL    CONFIG_ACCESS_RELAY_ACTIVE_LEVEL
/* Keep the existing sdkconfig key for compatibility; runtime semantics are a
 * post-removal release delay, not a retriggerable unlock pulse. */
#define BOARD_RELAY_RELEASE_DELAY_MS CONFIG_ACCESS_RELAY_UNLOCK_PULSE_MS

/* 0.96-inch I2C OLED. Runtime probing selects the ACKing 0x3C/0x3D address.
 * Controller identity is a build/hardware choice; the current implementation
 * supports SSD1306 only and logs that it is configured, not auto-detected. */
#define BOARD_OLED_SDA_GPIO         GPIO_NUM_8
#define BOARD_OLED_SCL_GPIO         GPIO_NUM_9
#define BOARD_OLED_I2C_PORT         (-1)
#define BOARD_OLED_I2C_ADDR_PRIMARY 0x3C
#define BOARD_OLED_I2C_ADDR_ALT     0x3D
#define BOARD_OLED_I2C_SCL_HZ       400000
#define BOARD_OLED_HEIGHT_PX        64

/* MFRC522 SPI2. IRQ is intentionally unused. NRSTPD is active-low and is
 * driven by the MFRC522 owner during initialization and recovery. */
#define BOARD_SPI_HOST              SPI2_HOST
#define BOARD_RC522_CS_GPIO         GPIO_NUM_10
#define BOARD_RC522_MOSI_GPIO       GPIO_NUM_11
#define BOARD_RC522_SCK_GPIO        GPIO_NUM_12
#define BOARD_RC522_MISO_GPIO       GPIO_NUM_13
#define BOARD_RC522_RST_GPIO        GPIO_NUM_14

/* BIOSEC TM1026M / TZM1026 six-pin mapping. Pin 1 V_TOUCH and pin 3 VCC are
 * both 3V3; pin 6 is GND. Pin 2 TOUCH_OUT -> GPIO17. Pin 4 module TX -> ESP32
 * GPIO15 RX, and pin 5 module RX <- ESP32 GPIO16 TX. UART1 is fixed at
 * 115200 8N1. TOUCH_OUT is active-high while V_TOUCH is 3V3. */
#define BOARD_TZM_UART               UART_NUM_1
#define BOARD_TZM_TOUCH_OUT_GPIO     GPIO_NUM_17
#define BOARD_TZM_TOUCH_ACTIVE_LEVEL 1
#define BOARD_TZM_ESP_TX_GPIO        GPIO_NUM_16
#define BOARD_TZM_ESP_RX_GPIO        GPIO_NUM_15
#define BOARD_TZM_BAUD_RATE          115200

/* On-board BOOT button; hold to open the RFID enrollment window. */
#define BOARD_ENROLL_BUTTON_GPIO    GPIO_NUM_0
#define BOARD_ENROLL_BUTTON_HOLD_MS 3000
#define BOARD_ENROLL_WINDOW_MS      30000

/* External fingerprint maintenance button, verified active-high: VCC=3V3,
 * GND=GND, SIG->GPIO5, released 0 V, pressed ~3.3 V, externally driven with
 * no internal pulls. Hold/debounce timing lives in fingerprint_button.h. */
#define BOARD_FP_ENROLL_BUTTON_GPIO GPIO_NUM_5

#define BOARD_USED_GPIO_MASK ( \
        (1ULL << BOARD_RELAY_GPIO) | \
        (1ULL << BOARD_OLED_SDA_GPIO) | \
        (1ULL << BOARD_OLED_SCL_GPIO) | \
        (1ULL << BOARD_RC522_CS_GPIO) | \
        (1ULL << BOARD_RC522_MOSI_GPIO) | \
        (1ULL << BOARD_RC522_SCK_GPIO) | \
        (1ULL << BOARD_RC522_MISO_GPIO) | \
        (1ULL << BOARD_RC522_RST_GPIO) | \
        (1ULL << BOARD_TZM_TOUCH_OUT_GPIO) | \
        (1ULL << BOARD_TZM_ESP_TX_GPIO) | \
        (1ULL << BOARD_TZM_ESP_RX_GPIO) | \
        (1ULL << BOARD_ENROLL_BUTTON_GPIO) | \
        (1ULL << BOARD_FP_ENROLL_BUTTON_GPIO))

_Static_assert(__builtin_popcountll(BOARD_USED_GPIO_MASK) == 13,
        "Duplicate GPIO ownership in access-node board map");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_RELAY_GPIO), "Invalid relay GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_OLED_SDA_GPIO), "Invalid OLED SDA GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_OLED_SCL_GPIO), "Invalid OLED SCL GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_RC522_CS_GPIO), "Invalid RC522 CS GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_RC522_MOSI_GPIO), "Invalid RC522 MOSI GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_RC522_SCK_GPIO), "Invalid RC522 SCK GPIO");
_Static_assert(GPIO_IS_VALID_GPIO(BOARD_RC522_MISO_GPIO), "Invalid RC522 MISO GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_RC522_RST_GPIO), "Invalid RC522 RST GPIO");
_Static_assert(GPIO_IS_VALID_GPIO(BOARD_TZM_TOUCH_OUT_GPIO), "Invalid TZM1026 touch GPIO");
_Static_assert(GPIO_IS_VALID_OUTPUT_GPIO(BOARD_TZM_ESP_TX_GPIO), "Invalid TZM1026 TX GPIO");
_Static_assert(GPIO_IS_VALID_GPIO(BOARD_TZM_ESP_RX_GPIO), "Invalid TZM1026 RX GPIO");
_Static_assert(GPIO_IS_VALID_GPIO(BOARD_FP_ENROLL_BUTTON_GPIO),
        "Invalid fingerprint maintenance button GPIO");
_Static_assert(BOARD_RELAY_ACTIVE_LEVEL == 0 || BOARD_RELAY_ACTIVE_LEVEL == 1,
        "Relay active level must be 0 or 1");

#endif /* BOARD_PINS_H */
