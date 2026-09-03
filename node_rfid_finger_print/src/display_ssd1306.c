#include "display_ssd1306.h"
#include "board_pins.h"
#include "qrcodegen.h"
#include "prov_seal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>


#define TAG "SSD1306"

static i2c_master_dev_handle_t s_i2c_dev = NULL;
/* Latches the "panel missing" warning so the retry loop logs it once, not
 * once per probe. Cleared as soon as the panel answers again. */
static bool s_absence_reported = false;
static bool s_is_ready = false;
static uint8_t s_framebuffer[SSD1306_WIDTH * SSD1306_HEIGHT / 8];

/* 6x8 Basic ASCII Font (0x20 - 0x7E) */
static const uint8_t s_font6x8[][6] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* 0x20 (space) */
    {0x00, 0x00, 0x5F, 0x00, 0x00, 0x00}, /* ! */
    {0x00, 0x07, 0x00, 0x07, 0x00, 0x00}, /* " */
    {0x14, 0x7F, 0x14, 0x7F, 0x14, 0x00}, /* # */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12, 0x00}, /* $ */
    {0x23, 0x13, 0x08, 0x64, 0x62, 0x00}, /* % */
    {0x36, 0x49, 0x55, 0x22, 0x50, 0x00}, /* & */
    {0x00, 0x05, 0x03, 0x00, 0x00, 0x00}, /* ' */
    {0x00, 0x1C, 0x22, 0x41, 0x00, 0x00}, /* ( */
    {0x00, 0x41, 0x22, 0x1C, 0x00, 0x00}, /* ) */
    {0x08, 0x2A, 0x1C, 0x2A, 0x08, 0x00}, /* * */
    {0x08, 0x08, 0x3E, 0x08, 0x08, 0x00}, /* + */
    {0x00, 0x50, 0x30, 0x00, 0x00, 0x00}, /* , */
    {0x08, 0x08, 0x08, 0x08, 0x08, 0x00}, /* - */
    {0x00, 0x60, 0x60, 0x00, 0x00, 0x00}, /* . */
    {0x20, 0x10, 0x08, 0x04, 0x02, 0x00}, /* / */
    {0x3E, 0x51, 0x49, 0x45, 0x3E, 0x00}, /* 0 */
    {0x00, 0x42, 0x7F, 0x40, 0x00, 0x00}, /* 1 */
    {0x42, 0x61, 0x51, 0x49, 0x46, 0x00}, /* 2 */
    {0x21, 0x41, 0x45, 0x4B, 0x31, 0x00}, /* 3 */
    {0x18, 0x14, 0x12, 0x7F, 0x10, 0x00}, /* 4 */
    {0x27, 0x45, 0x45, 0x45, 0x39, 0x00}, /* 5 */
    {0x3C, 0x4A, 0x49, 0x49, 0x30, 0x00}, /* 6 */
    {0x01, 0x71, 0x09, 0x05, 0x03, 0x00}, /* 7 */
    {0x36, 0x49, 0x49, 0x49, 0x36, 0x00}, /* 8 */
    {0x06, 0x49, 0x49, 0x29, 0x1E, 0x00}, /* 9 */
    {0x00, 0x36, 0x36, 0x00, 0x00, 0x00}, /* : */
    {0x00, 0x56, 0x36, 0x00, 0x00, 0x00}, /* ; */
    {0x00, 0x08, 0x14, 0x22, 0x41, 0x00}, /* < */
    {0x14, 0x14, 0x14, 0x14, 0x14, 0x00}, /* = */
    {0x00, 0x41, 0x22, 0x14, 0x08, 0x00}, /* > */
    {0x02, 0x01, 0x51, 0x09, 0x06, 0x00}, /* ? */
    {0x32, 0x49, 0x79, 0x41, 0x3E, 0x00}, /* @ */
    {0x7E, 0x11, 0x11, 0x11, 0x7E, 0x00}, /* A */
    {0x7F, 0x49, 0x49, 0x49, 0x36, 0x00}, /* B */
    {0x3E, 0x41, 0x41, 0x41, 0x22, 0x00}, /* C */
    {0x7F, 0x41, 0x41, 0x22, 0x1C, 0x00}, /* D */
    {0x7F, 0x49, 0x49, 0x49, 0x41, 0x00}, /* E */
    {0x7F, 0x09, 0x09, 0x01, 0x01, 0x00}, /* F */
    {0x3E, 0x41, 0x41, 0x51, 0x32, 0x00}, /* G */
    {0x7F, 0x08, 0x08, 0x08, 0x7F, 0x00}, /* H */
    {0x00, 0x41, 0x7F, 0x41, 0x00, 0x00}, /* I */
    {0x20, 0x40, 0x41, 0x3F, 0x01, 0x00}, /* J */
    {0x7F, 0x08, 0x14, 0x22, 0x41, 0x00}, /* K */
    {0x7F, 0x40, 0x40, 0x40, 0x40, 0x00}, /* L */
    {0x7F, 0x02, 0x04, 0x02, 0x7F, 0x00}, /* M */
    {0x7F, 0x04, 0x08, 0x10, 0x7F, 0x00}, /* N */
    {0x3E, 0x41, 0x41, 0x41, 0x3E, 0x00}, /* O */
    {0x7F, 0x09, 0x09, 0x09, 0x06, 0x00}, /* P */
    {0x3E, 0x41, 0x51, 0x21, 0x5E, 0x00}, /* Q */
    {0x7F, 0x09, 0x19, 0x29, 0x46, 0x00}, /* R */
    {0x46, 0x49, 0x49, 0x49, 0x31, 0x00}, /* S */
    {0x01, 0x01, 0x7F, 0x01, 0x01, 0x00}, /* T */
    {0x3F, 0x40, 0x40, 0x40, 0x3F, 0x00}, /* U */
    {0x1F, 0x20, 0x40, 0x20, 0x1F, 0x00}, /* V */
    {0x7F, 0x20, 0x18, 0x20, 0x7F, 0x00}, /* W */
    {0x63, 0x14, 0x08, 0x14, 0x63, 0x00}, /* X */
    {0x03, 0x04, 0x78, 0x04, 0x03, 0x00}, /* Y */
    {0x61, 0x51, 0x49, 0x45, 0x43, 0x00}, /* Z */
    {0x00, 0x7F, 0x41, 0x41, 0x00, 0x00}, /* [ */
    {0x02, 0x04, 0x08, 0x10, 0x20, 0x00}, /* \ */
    {0x00, 0x41, 0x41, 0x7F, 0x00, 0x00}, /* ] */
    {0x04, 0x02, 0x01, 0x02, 0x04, 0x00}, /* ^ */
    {0x40, 0x40, 0x40, 0x40, 0x40, 0x00}, /* _ */
    {0x00, 0x01, 0x02, 0x04, 0x00, 0x00}, /* ` */
    {0x20, 0x54, 0x54, 0x54, 0x78, 0x00}, /* a */
    {0x7F, 0x48, 0x44, 0x44, 0x38, 0x00}, /* b */
    {0x38, 0x44, 0x44, 0x44, 0x20, 0x00}, /* c */
    {0x38, 0x44, 0x44, 0x48, 0x7F, 0x00}, /* d */
    {0x38, 0x54, 0x54, 0x54, 0x18, 0x00}, /* e */
    {0x08, 0x7E, 0x09, 0x01, 0x02, 0x00}, /* f */
    {0x08, 0x14, 0x54, 0x54, 0x3C, 0x00}, /* g */
    {0x7F, 0x08, 0x04, 0x04, 0x78, 0x00}, /* h */
    {0x00, 0x44, 0x7D, 0x40, 0x00, 0x00}, /* i */
    {0x20, 0x40, 0x44, 0x3D, 0x00, 0x00}, /* j */
    {0x00, 0x7F, 0x10, 0x28, 0x44, 0x00}, /* k */
    {0x00, 0x41, 0x7F, 0x40, 0x00, 0x00}, /* l */
    {0x7C, 0x04, 0x18, 0x04, 0x78, 0x00}, /* m */
    {0x7C, 0x08, 0x04, 0x04, 0x78, 0x00}, /* n */
    {0x38, 0x44, 0x44, 0x44, 0x38, 0x00}, /* o */
    {0x7C, 0x14, 0x14, 0x14, 0x08, 0x00}, /* p */
    {0x08, 0x14, 0x14, 0x18, 0x7C, 0x00}, /* q */
    {0x7C, 0x08, 0x04, 0x04, 0x08, 0x00}, /* r */
    {0x48, 0x54, 0x54, 0x54, 0x20, 0x00}, /* s */
    {0x04, 0x3F, 0x44, 0x40, 0x20, 0x00}, /* t */
    {0x3C, 0x40, 0x40, 0x20, 0x7C, 0x00}, /* u */
    {0x1C, 0x20, 0x40, 0x20, 0x1C, 0x00}, /* v */
    {0x3C, 0x40, 0x30, 0x40, 0x3C, 0x00}, /* w */
    {0x44, 0x28, 0x10, 0x28, 0x44, 0x00}, /* x */
    {0x0C, 0x50, 0x50, 0x50, 0x3C, 0x00}, /* y */
    {0x44, 0x64, 0x54, 0x4C, 0x44, 0x00}, /* z */
    {0x00, 0x08, 0x36, 0x41, 0x00, 0x00}, /* { */
    {0x00, 0x00, 0x7F, 0x00, 0x00, 0x00}, /* | */
    {0x00, 0x41, 0x36, 0x08, 0x00, 0x00}, /* } */
    {0x08, 0x08, 0x2A, 0x1C, 0x08, 0x00}, /* ~ */
};

static bool ssd1306_send_cmd(uint8_t cmd)
{
    if (s_i2c_dev == NULL) return false;
    uint8_t buffer[2] = {0x00, cmd};
    return i2c_master_transmit(s_i2c_dev, buffer, sizeof(buffer), 50) == ESP_OK;
}

static bool ssd1306_send_data(const uint8_t *data, size_t length)
{
    if (s_i2c_dev == NULL || data == NULL || length == 0) return false;
    uint8_t buffer[129];
    buffer[0] = 0x40; /* Co = 0, D/C# = 1 */
    size_t chunk_size = 128;
    for (size_t offset = 0; offset < length; offset += chunk_size) {
        size_t current_chunk = (length - offset < chunk_size) ? (length - offset) : chunk_size;
        memcpy(buffer + 1, data + offset, current_chunk);
        if (i2c_master_transmit(s_i2c_dev, buffer, current_chunk + 1, 100) != ESP_OK) {
            return false;
        }
    }
    return true;
}

bool display_ssd1306_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) return false;
    s_is_ready = false;

    /*
     * This function is retried for as long as the panel stays missing, so any
     * handle from a previous attempt has to be released first. Adding a device
     * without removing the old one leaked one i2c_master_dev_handle_t per
     * retry, which on a node whose OLED never appears is an unbounded leak.
     */
    if (s_i2c_dev != NULL) {
        i2c_master_bus_rm_device(s_i2c_dev);
        s_i2c_dev = NULL;
    }

    uint8_t addr = 0x3C;
    if (i2c_master_probe(bus, 0x3C, 20) != ESP_OK) {
        if (i2c_master_probe(bus, 0x3D, 20) == ESP_OK) {
            addr = 0x3D;
        } else {
            /* Logged once per absence, not once per retry: the caller polls
             * this until the panel shows up and the old unconditional warning
             * buried every other line in the console. */
            if (!s_absence_reported) {
                s_absence_reported = true;
                ESP_LOGW(TAG, "SSD1306 OLED not found at 0x3C/0x3D on SDA=%d SCL=%d;"
                        " retrying quietly in the background",
                        BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO);
            }
            return false;
        }
    }
    s_absence_reported = false;

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bus, &dev_cfg, &s_i2c_dev) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register SSD1306 I2C device");
        s_i2c_dev = NULL;
        return false;
    }

    /* SSD1306 Initialization Sequence */
    const uint8_t init_cmds[] = {
        0xAE,       /* Display OFF */
        0xD5, 0x80, /* Set Display Clock Divide Ratio / Osc Freq */
        0xA8, 0x3F, /* Set Multiplex Ratio (64) */
        0xD3, 0x00, /* Set Display Offset (0) */
        0x40,       /* Set Display Start Line (0) */
        0x8D, 0x14, /* Enable Charge Pump */
        0x20, 0x00, /* Memory Addressing Mode: Horizontal */
        0xA1,       /* Segment Re-map: Column 127 is SEG0 */
        0xC8,       /* COM Output Scan Direction: Remapped */
        0xDA, 0x12, /* COM Pins Hardware Config: Alternative */
        0x81, 0xCF, /* Contrast Control */
        0xD9, 0xF1, /* Pre-charge Period */
        0xDB, 0x40, /* VCOMH Deselect Level */
        0xA4,       /* Entire Display ON (Resume to RAM) */
        0xA6,       /* Normal Display (non-inverted) */
        0x2E,       /* Deactivate Scroll */
        0xAF        /* Display ON */
    };

    for (size_t i = 0; i < sizeof(init_cmds); i++) {
        if (!ssd1306_send_cmd(init_cmds[i])) {
            ESP_LOGE(TAG, "SSD1306 init cmd 0x%02X failed", init_cmds[i]);
            return false;
        }
    }

    s_is_ready = true;
    ESP_LOGI(TAG, "SSD1306 0.96\" OLED initialized at I2C address 0x%02X (128x64)", addr);
    display_ssd1306_clear();
    return true;
}

bool display_ssd1306_is_ready(void)
{
    return s_is_ready;
}

static void set_pixel(int x, int y, bool on)
{
    if (x < 0 || x >= SSD1306_WIDTH || y < 0 || y >= SSD1306_HEIGHT) return;
    int index = x + (y / 8) * SSD1306_WIDTH;
    if (on) {
        s_framebuffer[index] |= (1 << (y % 8));
    } else {
        s_framebuffer[index] &= ~(1 << (y % 8));
    }
}

static void draw_char(int x, int y, char c, bool invert)
{
    if (c < 0x20 || c > 0x7E) c = '?';
    int glyph_idx = c - 0x20;
    const uint8_t *glyph = s_font6x8[glyph_idx];
    for (int col = 0; col < 6; col++) {
        uint8_t line = glyph[col];
        for (int row = 0; row < 8; row++) {
            bool pixel = (line & (1 << row)) != 0;
            if (invert) pixel = !pixel;
            set_pixel(x + col, y + row, pixel);
        }
    }
}

static void draw_string(int x, int y, const char *str, bool invert)
{
    if (str == NULL) return;
    int curr_x = x;
    while (*str) {
        if (curr_x + 6 > SSD1306_WIDTH) break;
        draw_char(curr_x, y, *str, invert);
        curr_x += 6;
        str++;
    }
}

static void draw_rect(int x, int y, int w, int h, bool fill, bool color)
{
    for (int i = x; i < x + w; i++) {
        for (int j = y; j < y + h; j++) {
            if (fill || i == x || i == x + w - 1 || j == y || j == y + h - 1) {
                set_pixel(i, j, color);
            }
        }
    }
}

static void flush_framebuffer(void)
{
    if (!s_is_ready) return;
    ssd1306_send_cmd(0x21); /* Set Column Address */
    ssd1306_send_cmd(0x00);
    ssd1306_send_cmd(127);
    ssd1306_send_cmd(0x22); /* Set Page Address */
    ssd1306_send_cmd(0x00);
    ssd1306_send_cmd(7);
    ssd1306_send_data(s_framebuffer, sizeof(s_framebuffer));
}

void display_ssd1306_clear(void)
{
    memset(s_framebuffer, 0, sizeof(s_framebuffer));
    flush_framebuffer();
}

void display_ssd1306_set_event(display_state_t *state, const char *title, const char *detail, const char *result, uint32_t duration_ms)
{
    if (state == NULL) return;
    strncpy(state->event_title, title ? title : "", sizeof(state->event_title) - 1);
    strncpy(state->event_detail, detail ? detail : "", sizeof(state->event_detail) - 1);
    strncpy(state->event_result, result ? result : "", sizeof(state->event_result) - 1);
    state->event_expiry_ms = (esp_timer_get_time() / 1000) + duration_ms;
}

void display_ssd1306_set_enroll_mode(display_state_t *state, display_enroll_type_t type, int stage, const char *prompt, uint32_t duration_ms)
{
    if (state == NULL) return;
    state->enroll_active = true;
    state->enroll_type = type;
    state->enroll_stage = stage;
    strncpy(state->enroll_prompt, prompt ? prompt : "", sizeof(state->enroll_prompt) - 1);
    state->enroll_deadline_ms = (esp_timer_get_time() / 1000) + duration_ms;
}

void display_ssd1306_clear_enroll_mode(display_state_t *state)
{
    if (state == NULL) return;
    state->enroll_active = false;
    state->enroll_type = DISPLAY_ENROLL_NONE;
    state->enroll_stage = 0;
    state->enroll_prompt[0] = '\0';
    state->enroll_deadline_ms = 0;
}

void display_ssd1306_refresh(const display_state_t *state)
{
    if (!s_is_ready || state == NULL) return;
    memset(s_framebuffer, 0, sizeof(s_framebuffer));

    int64_t now_ms = esp_timer_get_time() / 1000;
    bool is_enroll_active = state->enroll_active && (now_ms < state->enroll_deadline_ms);

    if (is_enroll_active) {
        /* ========================================================= */
        /* MODE 1: DEDICATED ENROLLMENT INTERFACE (CHE DO DANG KY)   */
        /* ========================================================= */
        draw_rect(0, 0, 128, 10, true, true);
        const char *header_title = "*** ENROLL MODE ***";
        switch (state->enroll_type) {
        case DISPLAY_ENROLL_RFID:   header_title = "** DANG KY THE RFID **"; break;
        case DISPLAY_ENROLL_FP:     header_title = "** DANG KY VAN TAY **"; break;
        case DISPLAY_ENROLL_FACE:   header_title = "** DANG KY GUONG MAT **"; break;
        case DISPLAY_ENROLL_DELETE: header_title = "** XOA CREDENTIAL **"; break;
        default: break;
        }
        draw_string(2, 1, header_title, true);

        /* Line 1 (y=13): Mode name */
        char mode_str[64];
        snprintf(mode_str, sizeof(mode_str), "Che do: DANG KY MOI");
        draw_string(2, 13, mode_str, false);

        /* Line 2 (y=23): Step / Prompt */
        char prompt_str[64];
        if (state->enroll_prompt[0] != '\0') {
            snprintf(prompt_str, sizeof(prompt_str), "%s", state->enroll_prompt);
        } else {
            snprintf(prompt_str, sizeof(prompt_str), "Tien trinh: [Dang cho]");
        }
        draw_string(2, 23, prompt_str, false);

        /* Line 3 (y=33): Countdown remaining (relay strictly locked) */
        int remain_sec = (int)((state->enroll_deadline_ms - now_ms) / 1000);
        if (remain_sec < 0) remain_sec = 0;
        char time_str[64];
        snprintf(time_str, sizeof(time_str), "Con: %ds (Safe-Lock)", remain_sec);
        draw_string(2, 33, time_str, false);

        /* Separator line at y=43 */
        draw_rect(0, 43, 128, 1, true, true);

        /* Bottom Instruction Bar (y=46..63) */
        draw_string(2, 46, ">>> DANG KY VA LUU <<<", false);
        draw_string(2, 55, "(Khong kich hoat mo)", false);
    } else {
        /* ========================================================= */
        /* MODE 2: AUTHENTICATION INTERFACE (CHE DO XAC THUC AN NINH)*/
        /* ========================================================= */
        bool has_active_event = (now_ms < state->event_expiry_ms && state->event_title[0] != '\0');

        /* Header Bar (Inverted) */
        draw_rect(0, 0, 128, 10, true, true);
        draw_string(4, 1, "SMART HOME ACCESS", true);

        /* Line 1: Sensor health (y=13) */
        char rfid_str[32];
        snprintf(rfid_str, sizeof(rfid_str), "RFID:%s", state->rfid_ready ? "OK" : "WAIT");
        draw_string(2, 13, rfid_str, false);

        char fp_str[32];
        snprintf(fp_str, sizeof(fp_str), "FP:%s", state->fp_ready ? "OK" : "WAIT");
        draw_string(72, 13, fp_str, false);

        /* Line 2: Door lock status (y=23) */
        char lock_str[64];
        snprintf(lock_str, sizeof(lock_str), "CUA:%s", state->door_unlocked ? "DA MO [UNLOCKED]" : "KHOA [LOCKED]");
        draw_string(2, 23, lock_str, false);

        /* Line 3: IP Address / Connectivity (y=33) */
        char ip_display[64];
        if (state->wifi_ready && state->ip_str[0] != '\0') {
            snprintf(ip_display, sizeof(ip_display), "IP:%s", state->ip_str);
        } else {
            snprintf(ip_display, sizeof(ip_display), "WiFi: Connecting...");
        }
        draw_string(2, 33, ip_display, false);

        /* Separator line at y=43 */
        draw_rect(0, 43, 128, 1, true, true);

        /* Bottom Activity / Event Box (y=46..63) */
        if (has_active_event) {
            draw_string(2, 46, state->event_title, false);
            char bottom_line[64];
            if (state->event_detail[0] != '\0') {
                snprintf(bottom_line, sizeof(bottom_line), "%s %s", state->event_detail, state->event_result);
            } else {
                snprintf(bottom_line, sizeof(bottom_line), "%s", state->event_result);
            }
            draw_string(2, 55, bottom_line, false);
        } else {
            draw_string(2, 46, "XAC THUC: SAN SANG", false);
            draw_string(2, 55, "Quet The / Van Tay...", false);
        }
    }

    flush_framebuffer();
}

bool display_ssd1306_show_qr_modules(const uint8_t *qrcode)
{
    if (!s_is_ready || qrcode == NULL) return false;

    int size = qrcodegen_getSize(qrcode);
    if (size > 29) return false;

    memset(s_framebuffer, 0, sizeof(s_framebuffer));

    int scale = 2;
    int qr_px = size * scale; /* 29 * 2 = 58 px */
    int x0 = (SSD1306_WIDTH - qr_px) / 2; /* 35 */
    int y0 = (SSD1306_HEIGHT - qr_px) / 2; /* 3 */

    /* White quiet zone box around QR code */
    int quiet_x = 4;
    draw_rect(x0 - quiet_x, 0, qr_px + (quiet_x * 2), SSD1306_HEIGHT, true, true);

    /* Render modules: dark module -> black (0), light module -> white (1) */
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            bool dark = qrcodegen_getModule(qrcode, x, y);
            bool pixel_color = !dark; /* black on white quiet zone */
            for (int dy = 0; dy < scale; dy++) {
                for (int dx = 0; dx < scale; dx++) {
                    set_pixel(x0 + x * scale + dx, y0 + y * scale + dy, pixel_color);
                }
            }
        }
    }

    /* Side status markers */
    draw_string(2, 28, "PAIR", false);
    draw_string(98, 28, "120s", false);

    flush_framebuffer();
    return true;
}

bool display_ssd1306_show_qr(const char *qr_text)
{
    if (!s_is_ready || qr_text == NULL) return false;

    /*
     * qr_text is the Base32 Static OOB. qrcodegen copies it into tempBuffer as
     * raw segment data and then into qrcode as the module matrix, so after this
     * call the task stack holds two more recoverable copies of the secret long
     * after pairing_fsm has zeroized its own. Wipe both on every exit path, the
     * successful one included -- the panel already has the pixels it needs.
     */
    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];
    uint8_t tempBuffer[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];

    bool ok = qrcodegen_encodeText(qr_text, tempBuffer, qrcode,
                                   qrcodegen_Ecc_MEDIUM,
                                   qrcodegen_VERSION_MIN, 3,
                                   qrcodegen_Mask_AUTO, true);
    if (!ok) {
        prov_seal_zeroize(tempBuffer, sizeof(tempBuffer));
        prov_seal_zeroize(qrcode, sizeof(qrcode));
        ESP_LOGE(TAG, "Failed to encode QR text into Version <= 3 matrix");
        return false;
    }

    bool shown = display_ssd1306_show_qr_modules(qrcode);
    prov_seal_zeroize(tempBuffer, sizeof(tempBuffer));
    prov_seal_zeroize(qrcode, sizeof(qrcode));
    return shown;
}

