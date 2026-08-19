#include "access_i2c_bus.h"
#include "board_pins.h"
#include "esp_log.h"

#include <stdio.h>

#define TAG "ACCESS_I2C"

static i2c_master_bus_handle_t s_bus;

bool access_i2c_bus_init(void)
{
    if (s_bus != NULL) return true;

    const i2c_master_bus_config_t config = {
        .i2c_port = BOARD_I2C_PORT,
        .sda_io_num = BOARD_I2C_SDA_GPIO,
        .scl_io_num = BOARD_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 2,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t error = i2c_new_master_bus(&config, &s_bus);
    if (error != ESP_OK) {
        s_bus = NULL;
        ESP_LOGE(TAG, "shared bus init failed: %s; keypad unavailable",
                esp_err_to_name(error));
        return false;
    }

    ESP_LOGI(TAG, "shared bus ready SDA=%d SCL=%d clock=%d Hz devices=MPR121(0x%02X)",
            BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO, BOARD_I2C_SCL_HZ,
            BOARD_MPR121_I2C_ADDR);
    access_i2c_bus_scan();
    return true;
}

void access_i2c_bus_scan(void)
{
    if (s_bus == NULL) return;

    /*
     * An ACK is nothing more than SDA being low at the ninth clock, so a bus
     * whose SDA is stuck low answers for every address on it. Sweeping the
     * whole 7-bit range separates the two cases that otherwise look identical
     * from a single probe: exactly one responder means a real part, and a wall
     * of responders means the line is held low and no register access on this
     * bus can be trusted.
     */
    char line[256];
    int offset = 0;
    unsigned found = 0;
    for (uint8_t address = 0x08; address <= 0x77; ++address) {
        if (i2c_master_probe(s_bus, address, 20) != ESP_OK) continue;
        ++found;
        int written = snprintf(line + offset, sizeof(line) - (size_t)offset,
                "%s0x%02X", found == 1U ? "" : " ", address);
        if (written <= 0 || (size_t)(offset + written) >= sizeof(line)) break;
        offset += written;
    }
    if (found == 0U) {
        ESP_LOGE(TAG, "bus scan: no device answered on SDA=%d SCL=%d; check wiring and power",
                BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO);
    } else if (found > 4U) {
        ESP_LOGE(TAG, "bus scan: %u addresses answered -- SDA=%d is stuck low or "
                "unpulled, not %u real devices; every read returns 0x00 and every "
                "write is silently discarded. Fit external pull-ups (2.2k-10k to "
                "3V3) on SDA and SCL and check the MPR121 module power.",
                found, BOARD_I2C_SDA_GPIO, found);
    } else {
        ESP_LOGI(TAG, "bus scan: %u device(s) answered: %s", found, line);
    }
}

i2c_master_bus_handle_t access_i2c_bus_handle(void)
{
    return s_bus;
}

void access_i2c_bus_recover(const char *reason)
{
    if (s_bus == NULL) return;
    esp_err_t error = i2c_master_bus_reset(s_bus);
    ESP_LOGW(TAG, "bus recovery (%s): %s", reason != NULL ? reason : "unspecified",
            esp_err_to_name(error));
}
