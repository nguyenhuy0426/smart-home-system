#ifndef BOARD_PINS_H
#define BOARD_PINS_H

/*
 * Centralized pin map for the environment sensor node.
 * Board: ESP32-S3-DevKitC-1 (see platformio.ini).
 *
 * All pins below are the confirmed target wiring and are valid /
 * non-conflicting on the ESP32-S3.
 *
 * ESP32-S3 ADC1 mapping: GPIO1..GPIO10 == ADC1_CH0..ADC1_CH9.
 * ESP32-S3 ADC2 mapping: GPIO11..GPIO20 == ADC2_CH0..ADC2_CH9.
 * GPIO35 is NOT ADC-capable on the ESP32-S3.
 */

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "hal/spi_types.h"

/* ---- Confirmed environment-node wiring ---- */

/* Sharp GP2Y1010AU0F bare sensor: LED control is active-low on GPIO4 and
 * Vo is physically wired to GPIO5 / ADC1_CH4. The sensor is present, but the
 * production ADC safety gate is intentionally fail-closed. The separately
 * authorized direct bench mode still requires an explicit serial arm after
 * every boot and is not electrical safety verification. ESP-IDF 5.3.2
 * documents a recommended calibrated 12 dB range of 150..2450 mV and notes
 * that the nominal full scale is limited by VDD_A. No disconnected maximum-Vo
 * measurement or divider/buffer proof is recorded for this 5 V sensor yet.
 * Attenuation is not input over-voltage protection, so GPIO5 must not even be
 * configured as an ADC input until that physical evidence exists. */
#define BOARD_GP2Y1010_LED_GPIO                GPIO_NUM_4
#define BOARD_GP2Y1010_ADC_GPIO                GPIO_NUM_5
#define BOARD_GP2Y1010_ADC_CHANNEL             ADC_CHANNEL_4
#define BOARD_GP2Y1010_CONNECTED               1
#define BOARD_GP2Y1010_ADC_SAFETY_VERIFIED     0
#define BOARD_GP2Y1010_DIRECT_BENCH_MODE        1
#define BOARD_GP2Y1010_ADC_CAUTION_MV           2200
#define BOARD_GP2Y1010_ADC_HARD_STOP_MV         2400
#define BOARD_GP2Y1010_ADC_SATURATION_MARGIN    32

#if BOARD_GP2Y1010_ADC_SAFETY_VERIFIED != 0 && \
        BOARD_GP2Y1010_ADC_SAFETY_VERIFIED != 1
#error "BOARD_GP2Y1010_ADC_SAFETY_VERIFIED must be 0 or 1"
#endif

#if BOARD_GP2Y1010_DIRECT_BENCH_MODE != 0 && \
        BOARD_GP2Y1010_DIRECT_BENCH_MODE != 1
#error "BOARD_GP2Y1010_DIRECT_BENCH_MODE must be 0 or 1"
#endif

_Static_assert(BOARD_GP2Y1010_ADC_HARD_STOP_MV <= 2400 &&
        BOARD_GP2Y1010_ADC_HARD_STOP_MV > BOARD_GP2Y1010_ADC_CAUTION_MV,
        "GP2Y direct-bench hard stop must be above caution and <= 2400 mV");

_Static_assert(BOARD_GP2Y1010_LED_GPIO == GPIO_NUM_4 &&
        BOARD_GP2Y1010_ADC_GPIO == GPIO_NUM_5 &&
        BOARD_GP2Y1010_ADC_CHANNEL == ADC_CHANNEL_4,
        "GP2Y1010AU0F wiring requires LED GPIO4 and Vo GPIO5/ADC1_CH4");

/* CJMCU-680 / BME680 over I2C: SDA -> GPIO8, SCL -> GPIO9. */
#define BOARD_BME680_SDA_GPIO       GPIO_NUM_8
#define BOARD_BME680_SCL_GPIO       GPIO_NUM_9

/* Keep the dust input on ADC1 and place MQ-7 on its requested GPIO20/ADC2.
 * GPIO20 is also USB D+ on ESP32-S3, so the native USB/OTG connector must not
 * be used while MQ-7 AO is attached. The board's external USB-UART bridge does
 * not consume GPIO20. */
#define BOARD_GP2Y1010_ADC_UNIT     ADC_UNIT_1
#define BOARD_MQ7_ADC_UNIT          ADC_UNIT_2

/* MQ-7 CO sensor analog output (AO) -> GPIO20 / ADC2_CH9.
 * The breakout exposes only VCC/GND/AO (no MCU heater control).
 * TODO_HW_CONFIRM: MQ-7 module VCC is 5 V. The AO output swing must be
 * measured on the actual breakout and, if it can exceed the ESP32-S3 ADC
 * input range, an external voltage divider must be added before trusting
 * these readings. Do not assume AO is inherently ADC-safe. */
#define BOARD_MQ7_ADC_GPIO          GPIO_NUM_20
#define BOARD_MQ7_ADC_CHANNEL       ADC_CHANNEL_9

_Static_assert(BOARD_MQ7_ADC_UNIT == ADC_UNIT_2 &&
        BOARD_MQ7_ADC_GPIO == GPIO_NUM_20 &&
        BOARD_MQ7_ADC_CHANNEL == ADC_CHANNEL_9,
        "MQ7 wiring contract requires GPIO20/ADC2_CH9");

/* ST7789 1.3" 240x240 SPI display on SPI2_HOST.
 * HW_CONFIRMED wiring: SDA->GPIO11, SCL->GPIO12, RES->GPIO14, DC->GPIO13,
 * BLK->GPIO15. The module has NO CS pad (CS tied low on-board).
 *  - CS = GPIO_NUM_NC (-1): esp_lcd passes cs_gpio_num straight into
 *    spi_device_interface_config_t.spics_io_num, where -1 is the documented
 *    "no CS" value. Such modules need SPI mode 3 instead of mode 0
 *    (see display_st7789.c).
 *  - RST = GPIO14 (RES pad IS wired): with CS tied low the panel's serial
 *    bit counter can only be resynchronized by a hardware RESX pulse, so
 *    the wired reset line MUST be driven. Leaving it floating holds the
 *    panel in reset and every init command (including SWRESET) is lost. */
#define BOARD_ST7789_SPI_HOST       SPI2_HOST
#define BOARD_ST7789_CS_GPIO        GPIO_NUM_NC /* module has no CS pad */
#define BOARD_ST7789_MOSI_GPIO      GPIO_NUM_11 /* module SDA */
#define BOARD_ST7789_SCLK_GPIO      GPIO_NUM_12 /* module SCL */
#define BOARD_ST7789_DC_GPIO        GPIO_NUM_13
#define BOARD_ST7789_RST_GPIO       GPIO_NUM_14 /* module RES, active low */
#define BOARD_ST7789_BL_GPIO        GPIO_NUM_15 /* module BLK, assumed active-high (TODO_HW_CONFIRM) */

/*
 * Returns the ESP32-S3 ADC1 channel for a GPIO, or -1 if the pin is not
 * ADC1-capable. ESP32-S3 ADC1 covers GPIO1..GPIO10 (ADC1_CH0..CH9).
 */
static inline int board_pins_adc_channel_for_gpio(adc_unit_t unit, int gpio)
{
    if (unit == ADC_UNIT_1 && gpio >= 1 && gpio <= 10) {
        return gpio - 1;
    }
    if (unit == ADC_UNIT_2 && gpio >= 11 && gpio <= 20) {
        return gpio - 11;
    }
    return -1;
}

/* Both ESP32-S3 ADC units expose channels 0..9. */
static inline bool board_pins_is_valid_adc_channel(int channel)
{
    return channel >= ADC_CHANNEL_0 && channel <= ADC_CHANNEL_9;
}

/* Boot-time sanity log for the analog wiring assumptions. */
static inline void board_pins_report_conflicts(void)
{
    ESP_LOGI("BOARD_PINS", "active map: MQ7=GPIO%d/ADC2_CH%d "
            "GP2Y1010AU0F=LED_GPIO%d/Vo_GPIO%d/ADC1_CH%d/safety_%s/bench_%s "
            "BME680=SDA%d/SCL%d ST7789=MOSI%d/SCLK%d/DC%d/RST%d/BL%d "
            "DHT22=removed",
            BOARD_MQ7_ADC_GPIO, BOARD_MQ7_ADC_CHANNEL,
            BOARD_GP2Y1010_LED_GPIO, BOARD_GP2Y1010_ADC_GPIO,
            BOARD_GP2Y1010_ADC_CHANNEL,
            BOARD_GP2Y1010_ADC_SAFETY_VERIFIED ? "verified" : "blocked",
            BOARD_GP2Y1010_DIRECT_BENCH_MODE ? "enabled" : "disabled",
            BOARD_BME680_SDA_GPIO, BOARD_BME680_SCL_GPIO,
            BOARD_ST7789_MOSI_GPIO, BOARD_ST7789_SCLK_GPIO,
            BOARD_ST7789_DC_GPIO, BOARD_ST7789_RST_GPIO,
            BOARD_ST7789_BL_GPIO);
    ESP_LOGW("BOARD_PINS",
            "MQ-7 AO on ADC2_CH%d (GPIO%d/USB_D+) is driven from a 5 V module; "
            "do not use native USB concurrently; verify "
            "the real AO swing and add a divider if it exceeds the ADC input "
            "range (TODO_HW_CONFIRM).",
            BOARD_MQ7_ADC_CHANNEL, BOARD_MQ7_ADC_GPIO);
    if (BOARD_GP2Y1010_DIRECT_BENCH_MODE) {
        ESP_LOGW("BOARD_PINS",
                "GP2Y1010AU0F DIRECT_BENCH is enabled but starts disarmed; "
                "this is not production electrical-safety verification. "
                "Software caution=%dmV hard_stop=%dmV",
                BOARD_GP2Y1010_ADC_CAUTION_MV,
                BOARD_GP2Y1010_ADC_HARD_STOP_MV);
    }
}

/* On-board BOOT button (active low, internal pull-up). Held for
 * PAIRING_BUTTON_HOLD_MS it opens the secure QR pairing window. */
#define BOARD_PAIRING_BUTTON_GPIO GPIO_NUM_0

#endif /* BOARD_PINS_H */
