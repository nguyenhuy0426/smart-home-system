#include "mpr121_keypad.h"

#include "access_i2c_bus.h"
#include "board_pins.h"
#include "keypad_input.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>

#define TAG "MPR121_KEYPAD"

/* MPR121 register map */
#define MPR121_TOUCH_STATUS_L   0x00
#define MPR121_TOUCH_STATUS_H   0x01
#define MPR121_OOR_STATUS_L     0x02
#define MPR121_ELE_FILTERED     0x04
#define MPR121_ELE_BASELINE     0x1E
#define MPR121_MHDR             0x2B
#define MPR121_NHDR             0x2C
#define MPR121_NCLR             0x2D
#define MPR121_FDLR             0x2E
#define MPR121_MHDF             0x2F
#define MPR121_NHDF             0x30
#define MPR121_NCLF             0x31
#define MPR121_FDLF             0x32
#define MPR121_NHDT             0x33
#define MPR121_NCLT             0x34
#define MPR121_FDLT             0x35
#define MPR121_TOUCH_THRESHOLD  0x41
#define MPR121_RELEASE_THRESHOLD 0x42
#define MPR121_DEBOUNCE         0x5B
#define MPR121_CONFIG1          0x5C
#define MPR121_CONFIG2          0x5D
#define MPR121_ECR              0x5E
#define MPR121_AUTOCONFIG0      0x7B
#define MPR121_AUTOCONFIG1      0x7C
#define MPR121_USL              0x7D
#define MPR121_LSL              0x7E
#define MPR121_TL               0x7F
#define MPR121_SOFT_RESET       0x80

/* Touch threshold 16 and release threshold 10 reject all floating/proximity noise */
#define DEFAULT_TOUCH_THRESHOLD   16
#define DEFAULT_RELEASE_THRESHOLD 10

/*
 * Power-on values of CONFIG1/CONFIG2 from the MPR121 datasheet register map.
 * Both are non-zero, which makes them the one pair of registers that can tell
 * a live part from a bus that answers every read with 0x00.
 */
#define MPR121_CONFIG1_POR 0x10
#define MPR121_CONFIG2_POR 0x24

/*
 * ECR high bits: CL=01 (initialize baseline from the first sample, baseline
 * tracking on) and ELEPROX=00. The low nibble is ELE_EN, the count of
 * electrodes to scan, which is OR-ed in at run time because the driver settles
 * on the largest count the hardware will actually hold.
 */
#define MPR121_ECR_CL 0x40

/* One electrode per key: ELE0..ELE11 map to '1'..'9','*','0','#'. The labels
 * mirror s_electrode_map in keypad_input.c and exist only so a degraded scan can
 * name the keys it has lost. */
#define KEYPAD_ELECTRODE_COUNT 12
#define KEYPAD_ELECTRODE_LABELS "123456789*0#"

/*
 * The ECR is verified on this cadence even while every read is succeeding. A
 * glitch on the bus can land inside a write and drop the part back to stop
 * mode: it still ACKs its address and still answers reads, but every filtered
 * and baseline register reads 0 and no touch is ever reported. Recovering only
 * from the I2C error path cannot see that, because there is no error to see.
 */
#define MPR121_HEALTH_CHECK_INTERVAL_MS 1000

/* An intermittently bad bus never produces three failures in a row, so a
 * consecutive-only counter never fires. This is the second trigger: too many
 * failures inside one window, however they are spaced. */
#define MPR121_ERROR_WINDOW_MS          2000
#define MPR121_ERROR_WINDOW_LIMIT       8U

static bool s_ready;
static bool s_fault_pending;
static i2c_master_dev_handle_t s_device;
static uint16_t s_previous_touched;
static unsigned s_consecutive_i2c_errors;
static unsigned s_configuration_loss_count;
static unsigned s_window_i2c_errors;
static int64_t s_window_started_ms;
static int64_t s_last_health_check_ms;
static unsigned s_total_i2c_errors;
static unsigned s_bus_reset_count;
/* Electrodes actually scanning: KEYPAD_ELECTRODE_COUNT when the hardware is
 * healthy, fewer when it refuses to scan the full set. */
static uint8_t s_active_electrodes;

static esp_err_t mpr121_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t data[2] = {reg, value};
    return i2c_master_transmit(s_device, data, sizeof(data), 50);
}

static esp_err_t mpr121_read_block(uint8_t reg, uint8_t *out, size_t length)
{
    /* The MPR121 auto-increments its register pointer across a repeated-start
     * read, so one transaction covers a contiguous register window. */
    return i2c_master_transmit_receive(s_device, &reg, 1, out, length, 50);
}

static esp_err_t mpr121_read_reg16(uint8_t reg, uint16_t *out)
{
    uint8_t buf[2] = {0};
    esp_err_t error = mpr121_read_block(reg, buf, sizeof(buf));
    if (error != ESP_OK) return error;
    *out = (uint16_t)((uint16_t)buf[1] << 8 | buf[0]);
    return ESP_OK;
}

/*
 * Largest ELE_EN value the part will actually hold, or 0 if it will not scan at
 * all.
 *
 * The ECR is the one register whose write has a physical side effect: a
 * non-zero ELE_EN starts the charge/discharge cycle on that many electrodes.
 * On this board the part accepts ELE0..ELE7 and resets itself the moment ELE8
 * joins the scan -- the ECR comes back 0x00 and CONFIG2 reverts to its reset
 * default, and it does so identically at 1 uA and at 16 uA of charge current,
 * so it is that electrode rather than the total scan current.
 *
 * ELE_EN is a count, not a bitmap, so electrodes can only be enabled as the
 * prefix ELE0..ELE(n-1) and a bad electrode cannot be skipped. Running the
 * longest good prefix is therefore the most the driver can do: the keys below
 * the fault work, and the ones at or above it stay dead until the wiring is
 * fixed.
 *
 * OVCF is bit 15 of the touch status word, the bit the scan path masks off with
 * 0x0FFF. It latches and is cleared by writing a 1 back to it, so it is cleared
 * before each step to keep the reading specific to that step.
 */
static uint8_t mpr121_probe_max_electrodes(void)
{
    uint8_t held = 0;

    for (uint8_t count = 1; count <= KEYPAD_ELECTRODE_COUNT; ++count) {
        (void)mpr121_write_reg(MPR121_TOUCH_STATUS_H, 0x80); /* clear latched OVCF */
        (void)mpr121_write_reg(MPR121_ECR, 0x00);

        uint8_t want = (uint8_t)(MPR121_ECR_CL | count);
        if (mpr121_write_reg(MPR121_ECR, want) != ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(20));

        uint8_t readback = 0;
        uint16_t status = 0;
        uint8_t reg = MPR121_ECR;
        if (i2c_master_transmit_receive(s_device, &reg, 1, &readback, 1, 50) != ESP_OK ||
                mpr121_read_reg16(MPR121_TOUCH_STATUS_L, &status) != ESP_OK) {
            break;
        }
        if (readback != want) {
            ESP_LOGE(TAG, "MPR121 stops scanning when ELE%u is enabled (ECR=0x%02X, "
                    "overcurrent=%d). ELE0..ELE%u scan correctly, so the part and the "
                    "bus are fine: check ELE%u on the module for a short to GND or 3V3, "
                    "or a damaged pad.",
                    count - 1U, readback, (int)((status & 0x8000U) != 0U),
                    count - 2U, count - 1U);
            break;
        }
        held = count;
    }

    (void)mpr121_write_reg(MPR121_ECR, 0x00);
    return held;
}

static bool mpr121_write_configuration(uint8_t electrodes)
{
    /* Put into stop mode during register configuration */
    if (mpr121_write_reg(MPR121_ECR, 0x00) != ESP_OK) return false;

    /* Filtering for rising signals */
    const uint8_t rising_filter[] = {0x01, 0x01, 0x0E, 0x00};
    for (size_t i = 0; i < sizeof(rising_filter); ++i) {
        if (mpr121_write_reg((uint8_t)(MPR121_MHDR + i), rising_filter[i]) != ESP_OK) {
            return false;
        }
    }

    /* Filtering for falling signals */
    const uint8_t falling_filter[] = {0x01, 0x05, 0x01, 0x00};
    for (size_t i = 0; i < sizeof(falling_filter); ++i) {
        if (mpr121_write_reg((uint8_t)(MPR121_MHDF + i), falling_filter[i]) != ESP_OK) {
            return false;
        }
    }

    /* Filtering for touched state */
    const uint8_t touched_filter[] = {0x00, 0x00, 0x00};
    for (size_t i = 0; i < sizeof(touched_filter); ++i) {
        if (mpr121_write_reg((uint8_t)(MPR121_NHDT + i), touched_filter[i]) != ESP_OK) {
            return false;
        }
    }

    /* Set touch and release thresholds for all 12 electrodes */
    for (uint8_t electrode = 0; electrode < 12; electrode++) {
        uint8_t touch_reg = MPR121_TOUCH_THRESHOLD + electrode * 2;
        uint8_t release_reg = MPR121_RELEASE_THRESHOLD + electrode * 2;
        if (mpr121_write_reg(touch_reg, DEFAULT_TOUCH_THRESHOLD) != ESP_OK ||
                mpr121_write_reg(release_reg, DEFAULT_RELEASE_THRESHOLD) != ESP_OK) {
            return false;
        }
    }

    /* Debounce: 2 touch samples, 2 release samples */
    if (mpr121_write_reg(MPR121_DEBOUNCE, 0x22) != ESP_OK) return false;

    /* AFE configuration: CDC=16uA, CDT=0.5us, ESI=4ms (CONFIG2=0x22) */
    if (mpr121_write_reg(MPR121_CONFIG1, 0x10) != ESP_OK ||
            mpr121_write_reg(MPR121_CONFIG2, 0x22) != ESP_OK) return false;

    /* Disable auto-configuration loop */
    (void)mpr121_write_reg(MPR121_AUTOCONFIG0, 0x00);
    (void)mpr121_write_reg(MPR121_AUTOCONFIG1, 0x00);

    /*
     * Verify the stop-mode writes before enabling the run mode. CONFIG2 and the
     * E0 touch threshold are both written to values that differ from their
     * reset defaults (0x24 and 0x00), so reading them back separates "no write
     * ever reaches the register file" from "the configuration lands but the
     * part refuses to stay in run mode". Those two faults present identically
     * at the ECR and have completely different causes.
     */
    uint8_t verify_reg = MPR121_CONFIG2;
    uint8_t config2 = 0;
    uint8_t threshold = 0;
    if (i2c_master_transmit_receive(s_device, &verify_reg, 1, &config2, 1, 50) == ESP_OK) {
        verify_reg = MPR121_TOUCH_THRESHOLD;
        (void)i2c_master_transmit_receive(s_device, &verify_reg, 1, &threshold, 1, 50);
        if (config2 != 0x22 || threshold != DEFAULT_TOUCH_THRESHOLD) {
            ESP_LOGE(TAG, "MPR121 stop-mode writes did not stick: CONFIG2=0x%02X "
                    "(wrote 0x22) E0_touch_threshold=0x%02X (wrote 0x%02X)",
                    config2, threshold, DEFAULT_TOUCH_THRESHOLD);
        } else {
            ESP_LOGI(TAG, "MPR121 stop-mode configuration verified: CONFIG2=0x%02X threshold=0x%02X",
                    config2, threshold);
        }
    }

    /* Start scanning ELE0..ELE(electrodes-1) with CL=01, so baseline tracking is
     * initialized from the first sample. */
    uint8_t ecr_run = (uint8_t)(MPR121_ECR_CL | electrodes);
    esp_err_t error = mpr121_write_reg(MPR121_ECR, ecr_run);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "MPR121 ECR enable failed: %s", esp_err_to_name(error));
        return false;
    }

    vTaskDelay(pdMS_TO_TICKS(50));

    /*
     * An ACKed write proves nothing on a bus whose SDA is held low: every byte
     * looks acknowledged and every register still reads back 0x00. Reading the
     * ECR back is what separates a configured part from a bus that merely
     * appears to accept configuration, and without it this function reports
     * success for a keypad that will never report a touch.
     */
    uint8_t ecr_reg = MPR121_ECR;
    uint8_t ecr = 0;
    error = i2c_master_transmit_receive(s_device, &ecr_reg, 1, &ecr, 1, 50);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "MPR121 ECR readback failed: %s", esp_err_to_name(error));
        return false;
    }
    if (ecr != ecr_run) {
        ESP_LOGE(TAG, "MPR121 ECR readback=0x%02X after writing 0x%02X", ecr, ecr_run);
        return false;
    }
    s_active_electrodes = electrodes;
    return true;
}


/*
 * Reads the two registers whose reset values are documented non-zero, right
 * after a soft reset. The address ACK alone cannot distinguish a working
 * MPR121 from one that is under-powered or held in reset: both acknowledge
 * their address, and only the second returns 0x00 for every register and
 * silently discards every write. Returns false when the register file does not
 * look like an MPR121 that has just reset.
 */
static bool mpr121_probe_identity(void)
{
    uint8_t reg = MPR121_CONFIG1;
    uint8_t config[2] = {0};
    esp_err_t error = i2c_master_transmit_receive(s_device, &reg, 1, config, sizeof(config), 50);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "MPR121 identity read failed: %s", esp_err_to_name(error));
        return false;
    }
    if (config[0] == MPR121_CONFIG1_POR && config[1] == MPR121_CONFIG2_POR) {
        ESP_LOGI(TAG, "MPR121 identity OK: CONFIG1=0x%02X CONFIG2=0x%02X match the reset defaults",
                config[0], config[1]);
        return true;
    }
    if (config[0] == 0x00 && config[1] == 0x00) {
        ESP_LOGE(TAG, "MPR121 at 0x%02X acknowledges its address but its whole "
                "register file reads 0x00 (CONFIG1/CONFIG2 should be 0x%02X/0x%02X "
                "after reset). The part is not running: check that the module's VDD "
                "pin is on 3V3 and GND is common with the ESP32 -- an MPR121 "
                "phantom-powered through SDA/SCL still ACKs but never scans.",
                BOARD_MPR121_I2C_ADDR, MPR121_CONFIG1_POR, MPR121_CONFIG2_POR);
        return false;
    }
    ESP_LOGE(TAG, "device at 0x%02X returned CONFIG1=0x%02X CONFIG2=0x%02X, expected "
            "0x%02X/0x%02X: this is not a reset MPR121",
            BOARD_MPR121_I2C_ADDR, config[0], config[1],
            MPR121_CONFIG1_POR, MPR121_CONFIG2_POR);
    return false;
}

static bool mpr121_reset_and_identify(void)
{
    (void)mpr121_write_reg(MPR121_SOFT_RESET, 0x63);
    vTaskDelay(pdMS_TO_TICKS(50));
    return mpr121_probe_identity();
}

static bool mpr121_configure(void)
{
    if (!mpr121_reset_and_identify()) return false;
    if (mpr121_write_configuration(KEYPAD_ELECTRODE_COUNT)) return true;

    /*
     * The full set was refused. Rather than leave the keypad dead and retry the
     * identical sequence forever, find how many electrodes this hardware will
     * hold and run that many. Enabling the bad electrode resets the part, so the
     * probe destroys the configuration and it has to be written again afterwards.
     */
    if (!mpr121_reset_and_identify()) return false;
    uint8_t usable = mpr121_probe_max_electrodes();
    if (usable == 0U) {
        ESP_LOGE(TAG, "MPR121 will not scan even a single electrode");
        return false;
    }
    if (!mpr121_reset_and_identify()) return false;
    if (!mpr121_write_configuration(usable)) return false;

    ESP_LOGW(TAG, "MPR121 running degraded on %u of %u electrodes. Keys \"%.*s\" work; "
            "keys \"%s\" are dead until the wiring at ELE%u is repaired, so the *NNN# "
            "commands cannot be entered.",
            usable, KEYPAD_ELECTRODE_COUNT,
            (int)usable, KEYPAD_ELECTRODE_LABELS,
            KEYPAD_ELECTRODE_LABELS + usable, usable);
    return true;
}

bool mpr121_keypad_init(void)
{
    if (s_ready) return true;

    i2c_master_bus_handle_t bus = access_i2c_bus_handle();
    if (bus == NULL) {
        ESP_LOGE(TAG, "MPR121 init failed: shared I2C bus unavailable");
        return false;
    }

    esp_err_t error = i2c_master_probe(bus, BOARD_MPR121_I2C_ADDR, 50);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "MPR121 not found at I2C address=0x%02X: %s",
                BOARD_MPR121_I2C_ADDR, esp_err_to_name(error));
        return false;
    }
    ESP_LOGI(TAG, "MPR121 detected at I2C address=0x%02X", BOARD_MPR121_I2C_ADDR);

    i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_MPR121_I2C_ADDR,
        .scl_speed_hz = BOARD_I2C_SCL_HZ,
        .scl_wait_us = 2000,
    };
    error = i2c_master_bus_add_device(bus, &device_config, &s_device);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "MPR121 I2C device add failed: %s", esp_err_to_name(error));
        s_device = NULL;
        return false;
    }

    if (!mpr121_configure()) {
        ESP_LOGE(TAG, "MPR121 configuration failed");
        (void)i2c_master_bus_rm_device(s_device);
        s_device = NULL;
        return false;
    }

    s_previous_touched = 0;
    s_fault_pending = false;
    s_consecutive_i2c_errors = 0;
    s_window_i2c_errors = 0;
    s_window_started_ms = esp_timer_get_time() / 1000;
    s_last_health_check_ms = s_window_started_ms;
    s_ready = true;
    ESP_LOGI(TAG, "MPR121 3x4 capacitive touch keypad ready at %d Hz (threshold=16/10)",
            BOARD_I2C_SCL_HZ);
    return true;
}

bool mpr121_keypad_is_ready(void)
{
    return s_ready;
}

/*
 * Reads the ECR back and restores the full configuration when the part is not
 * in RUN mode. Returns true when scanning is confirmed or was restored.
 * `reason` names what triggered the check so a silent keypad can be traced to
 * either a bus fault or a configuration loss.
 */
static bool mpr121_verify_scanning(const char *reason)
{
    uint8_t reg = MPR121_ECR;
    uint8_t ecr = 0;
    esp_err_t error = i2c_master_transmit_receive(s_device, &reg, 1, &ecr, 1, 50);
    if (error == ESP_OK && ecr == (uint8_t)(MPR121_ECR_CL | s_active_electrodes)) {
        return true;
    }

    s_configuration_loss_count++;
    /* Scanning was stopped, so touches were missed. Whatever frame the caller
     * had open is no longer trustworthy and must be discarded. */
    s_fault_pending = true;
    ESP_LOGW(TAG, "MPR121 not scanning (%s): ECR=0x%02X read=%s losses=%u; reconfiguring",
            reason, ecr, esp_err_to_name(error), s_configuration_loss_count);

    if (error != ESP_OK) {
        /* The part did not answer at all. Clear a possibly stuck bus before
         * spending a full configuration sequence on it. */
        s_bus_reset_count++;
        access_i2c_bus_recover("MPR121 unresponsive");
    }

    /* Reconfigure with the count already known to work on this hardware, not the
     * full set: retrying a count the part has proven it will not hold would just
     * reset it again on every recovery. */
    if (!mpr121_write_configuration(s_active_electrodes)) {
        ESP_LOGE(TAG, "MPR121 reconfiguration failed; keypad remains silent");
        return false;
    }
    s_previous_touched = 0;
    s_consecutive_i2c_errors = 0;
    s_window_i2c_errors = 0;
    ESP_LOGI(TAG, "MPR121 recovered successfully; scanning resumed");
    return true;
}

static void mpr121_note_i2c_error(int64_t now_ms)
{
    s_total_i2c_errors++;
    s_consecutive_i2c_errors++;

    if (now_ms - s_window_started_ms >= MPR121_ERROR_WINDOW_MS) {
        s_window_started_ms = now_ms;
        s_window_i2c_errors = 0;
    }
    s_window_i2c_errors++;

    if (s_consecutive_i2c_errors >= 3U ||
            s_window_i2c_errors >= MPR121_ERROR_WINDOW_LIMIT) {
        ESP_LOGW(TAG, "MPR121 I2C errors consecutive=%u window=%u/%u total=%u",
                s_consecutive_i2c_errors, s_window_i2c_errors,
                MPR121_ERROR_WINDOW_LIMIT, s_total_i2c_errors);
        (void)mpr121_verify_scanning("I2C read failures");
        s_consecutive_i2c_errors = 0;
        s_window_i2c_errors = 0;
        s_last_health_check_ms = now_ms;
    }
}

char mpr121_keypad_scan(void)
{
    if (!s_ready) return 0;

    int64_t now_ms = esp_timer_get_time() / 1000;

    uint16_t touched = 0;
    esp_err_t error = mpr121_read_reg16(MPR121_TOUCH_STATUS_L, &touched);
    if (error != ESP_OK) {
        mpr121_note_i2c_error(now_ms);
        return 0;
    }
    s_consecutive_i2c_errors = 0;

    /* Successful reads prove the transport, not that the part is still
     * scanning: a stopped MPR121 answers every read with zeros. */
    if (now_ms - s_last_health_check_ms >= MPR121_HEALTH_CHECK_INTERVAL_MS) {
        s_last_health_check_ms = now_ms;
        if (!mpr121_verify_scanning("periodic health check")) return 0;
    }

    /* Mask to 12 electrodes only */
    touched &= 0x0FFF;

    char key = 0;
    keypad_touch_result_t result = keypad_decode_touch(touched, s_previous_touched, &key);
    s_previous_touched = touched;

    if (result == KEYPAD_TOUCH_INVALID) {
        /* More than one electrode went down inside a single scan interval. That
         * is a rollover or a noise burst, never a deliberate keypress, so the
         * caller has to discard whatever frame was open rather than let the
         * burst complete a PIN that the operator never finished typing. */
        s_fault_pending = true;
        ESP_LOGW(TAG, "MPR121 rejected simultaneous multi-electrode touch mask=0x%03X",
                (unsigned)touched);
        return 0;
    }

    if (result == KEYPAD_TOUCH_KEY_DOWN && key != 0) {
        /* Only the electrode index is logged. The decoded character is a PIN
         * digit and never reaches the serial log or any capture of it. */
        ESP_LOGD(TAG, "MPR121 key down electrode_mask=0x%03X", (unsigned)touched);
        return key;
    }
    return 0;
}

bool mpr121_keypad_take_fault(void)
{
    bool fault = s_fault_pending;
    s_fault_pending = false;
    return fault;
}

void mpr121_keypad_log_diagnostics(void)
{
    if (!s_ready) return;

    uint16_t touched = 0;
    uint16_t out_of_range = 0;
    uint8_t filtered[24] = {0};   /* 0x04..0x1B: 12 x 10-bit, LSB byte first */
    uint8_t baseline[12] = {0};   /* 0x1E..0x29: 12 x upper 8 bits of 10-bit  */
    uint8_t ecr_reg = MPR121_ECR;
    uint8_t ecr = 0;

    if (mpr121_read_reg16(MPR121_TOUCH_STATUS_L, &touched) != ESP_OK ||
            mpr121_read_reg16(MPR121_OOR_STATUS_L, &out_of_range) != ESP_OK ||
            mpr121_read_block(MPR121_ELE_FILTERED, filtered, sizeof(filtered)) != ESP_OK ||
            mpr121_read_block(MPR121_ELE_BASELINE, baseline, sizeof(baseline)) != ESP_OK ||
            i2c_master_transmit_receive(s_device, &ecr_reg, 1, &ecr, 1, 50) != ESP_OK) {
        ESP_LOGW(TAG, "DIAG read failed; MPR121 transport unavailable");
        return;
    }

    /*
     * Per the MPR121 datasheet the baseline register holds the upper 8 bits of
     * the 10-bit baseline, so it is shifted left by two before being compared
     * with the 10-bit filtered value. The part touches an electrode when
     * (baseline - filtered) exceeds the touch threshold, which is exactly the
     * number printed here: pressing a key must push its delta above 16.
     */
    char deltas[160];
    char raw[220];
    int delta_offset = 0;
    int raw_offset = 0;
    for (unsigned electrode = 0; electrode < 12U; electrode++) {
        int value = (int)((uint16_t)filtered[electrode * 2U] |
                ((uint16_t)(filtered[electrode * 2U + 1U] & 0x03U) << 8));
        int base = (int)baseline[electrode] << 2;
        int written = snprintf(deltas + delta_offset,
                sizeof(deltas) - (size_t)delta_offset,
                "%s%d", electrode == 0U ? "" : " ", base - value);
        if (written <= 0 || (size_t)(delta_offset + written) >= sizeof(deltas)) break;
        delta_offset += written;
        /*
         * The absolute pair is what separates "idle, baseline tracking the
         * filtered value" from "stopped, every register reads zero". The delta
         * alone is 0 in both cases and cannot tell them apart.
         */
        written = snprintf(raw + raw_offset, sizeof(raw) - (size_t)raw_offset,
                "%s%d/%d", electrode == 0U ? "" : " ", value, base);
        if (written <= 0 || (size_t)(raw_offset + written) >= sizeof(raw)) break;
        raw_offset += written;
    }
    ESP_LOGI(TAG, "DIAG ecr=0x%02X(run=0x%02X) touch=0x%03X oor=0x%03X thr=%d "
            "i2c_err=%u bus_reset=%u cfg_loss=%u delta[e0..e11]=%s",
            ecr, (uint8_t)(MPR121_ECR_CL | s_active_electrodes),
            (unsigned)(touched & 0x0FFF), (unsigned)(out_of_range & 0x0FFF),
            DEFAULT_TOUCH_THRESHOLD, s_total_i2c_errors, s_bus_reset_count,
            s_configuration_loss_count, deltas);
    ESP_LOGI(TAG, "DIAG filtered/baseline[e0..e11]=%s", raw);
}
