#include "display_st7789.h"
#include "qrcodegen.h"
#include "prov_seal.h"

#include "board_pins.h"
#include "sensor_status.h"


#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TAG "DISPLAY_ST7789"

#define DISPLAY_WIDTH_PX 240
#define DISPLAY_HEIGHT_PX 240
#define FONT_WIDTH_PX 8
#define FONT_HEIGHT_PX 8
#define DISPLAY_BAND_HEIGHT_PX 24
#define STRIPE_PIXELS (DISPLAY_WIDTH_PX * DISPLAY_BAND_HEIGHT_PX)
#define STRIPE_BYTES (STRIPE_PIXELS * 2)

#define DISPLAY_SPI_CLOCK_HZ (40 * 1000 * 1000)
#define DISPLAY_TRANS_QUEUE_DEPTH 10
#define DISPLAY_DMA_WAIT_TICKS pdMS_TO_TICKS(1000)
#define DISPLAY_ERROR_LOG_PERIOD 60

/* RGB565 */
#define COLOR_BLACK         0x0000u
#define COLOR_WHITE         0xFFFFu
#define COLOR_RED           0xF800u
#define COLOR_GREEN         0x07E0u
#define COLOR_CYAN          0x07FFu
#define COLOR_BLUE          0x001Fu
#define COLOR_AMBER         0xFD20u
#define COLOR_BOX_BG        0xEF7Du  /* light grey box background */
#define COLOR_LIGHT_MUTED   0x52AAu  /* dark slate grey for readable text */
#define COLOR_LIGHT_DIVIDER 0xC618u  /* light grey border */
#define COLOR_ACCENT_BLUE   0x027Fu  /* deep blue accent */

typedef struct {
    uint16_t background;
    uint16_t foreground;
    uint16_t muted;
    uint16_t divider;
    uint16_t box_bg;
    uint16_t accent;
    uint16_t ok;
    uint16_t warning;
    uint16_t error;
    const char *name;
} display_palette_t;

static const display_palette_t LIGHT_PALETTE = {
    .background = COLOR_WHITE,
    .foreground = COLOR_BLACK,
    .muted = COLOR_LIGHT_MUTED,
    .divider = COLOR_LIGHT_DIVIDER,
    .box_bg = COLOR_BOX_BG,
    .accent = COLOR_ACCENT_BLUE,
    .ok = 0x04C0u,
    .warning = 0xC400u,
    .error = 0xD800u,
    .name = "LIGHT",
};

/*
 * 8x8 glyphs for ASCII 0x20..0x5F (public domain font8x8_basic).
 */
static const uint8_t s_font8x8[0x60 - 0x20][FONT_HEIGHT_PX] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* space */
    {0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00}, /* ! */
    {0x36, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* " */
    {0x36, 0x36, 0x7F, 0x36, 0x7F, 0x36, 0x36, 0x00}, /* # */
    {0x0C, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x0C, 0x00}, /* $ */
    {0x00, 0x63, 0x33, 0x18, 0x0C, 0x66, 0x63, 0x00}, /* % */
    {0x1C, 0x36, 0x1C, 0x6E, 0x3B, 0x33, 0x6E, 0x00}, /* & */
    {0x06, 0x06, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00}, /* ' */
    {0x18, 0x0C, 0x06, 0x06, 0x06, 0x0C, 0x18, 0x00}, /* ( */
    {0x06, 0x0C, 0x18, 0x18, 0x18, 0x0C, 0x06, 0x00}, /* ) */
    {0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00}, /* * */
    {0x00, 0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x00}, /* + */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x06}, /* , */
    {0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00}, /* - */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00}, /* . */
    {0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x01, 0x00}, /* / */
    {0x3E, 0x63, 0x73, 0x7B, 0x6F, 0x67, 0x3E, 0x00}, /* 0 */
    {0x0C, 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x00}, /* 1 */
    {0x1E, 0x33, 0x30, 0x1C, 0x06, 0x33, 0x3F, 0x00}, /* 2 */
    {0x1E, 0x33, 0x30, 0x1C, 0x30, 0x33, 0x1E, 0x00}, /* 3 */
    {0x38, 0x3C, 0x36, 0x33, 0x7F, 0x30, 0x78, 0x00}, /* 4 */
    {0x3F, 0x03, 0x1F, 0x30, 0x30, 0x33, 0x1E, 0x00}, /* 5 */
    {0x1C, 0x06, 0x03, 0x1F, 0x33, 0x33, 0x1E, 0x00}, /* 6 */
    {0x3F, 0x33, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x00}, /* 7 */
    {0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E, 0x00}, /* 8 */
    {0x1E, 0x33, 0x33, 0x3E, 0x30, 0x18, 0x0E, 0x00}, /* 9 */
    {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x00}, /* : */
    {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x06}, /* ; */
    {0x18, 0x0C, 0x06, 0x03, 0x06, 0x0C, 0x18, 0x00}, /* < */
    {0x00, 0x00, 0x3F, 0x00, 0x00, 0x3F, 0x00, 0x00}, /* = */
    {0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00}, /* > */
    {0x1E, 0x33, 0x30, 0x18, 0x0C, 0x00, 0x0C, 0x00}, /* ? */
    {0x3E, 0x63, 0x7B, 0x7B, 0x7B, 0x03, 0x1E, 0x00}, /* @ */
    {0x0C, 0x1E, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x00}, /* A */
    {0x3F, 0x66, 0x66, 0x3E, 0x66, 0x66, 0x3F, 0x00}, /* B */
    {0x3C, 0x66, 0x03, 0x03, 0x03, 0x66, 0x3C, 0x00}, /* C */
    {0x1F, 0x36, 0x66, 0x66, 0x66, 0x36, 0x1F, 0x00}, /* D */
    {0x7F, 0x46, 0x16, 0x1E, 0x16, 0x46, 0x7F, 0x00}, /* E */
    {0x7F, 0x46, 0x16, 0x1E, 0x16, 0x06, 0x0F, 0x00}, /* F */
    {0x3C, 0x66, 0x03, 0x03, 0x73, 0x66, 0x7C, 0x00}, /* G */
    {0x33, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00}, /* H */
    {0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, /* I */
    {0x78, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E, 0x00}, /* J */
    {0x67, 0x66, 0x36, 0x1E, 0x36, 0x66, 0x67, 0x00}, /* K */
    {0x0F, 0x06, 0x06, 0x06, 0x46, 0x66, 0x7F, 0x00}, /* L */
    {0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x00}, /* M */
    {0x63, 0x67, 0x6F, 0x7B, 0x73, 0x63, 0x63, 0x00}, /* N */
    {0x1C, 0x36, 0x63, 0x63, 0x63, 0x36, 0x1C, 0x00}, /* O */
    {0x3F, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x0F, 0x00}, /* P */
    {0x1E, 0x33, 0x33, 0x33, 0x3B, 0x1E, 0x38, 0x00}, /* Q */
    {0x3F, 0x66, 0x66, 0x3E, 0x36, 0x66, 0x67, 0x00}, /* R */
    {0x1E, 0x33, 0x07, 0x0E, 0x38, 0x33, 0x1E, 0x00}, /* S */
    {0x3F, 0x2D, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, /* T */
    {0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3F, 0x00}, /* U */
    {0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00}, /* V */
    {0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00}, /* W */
    {0x63, 0x63, 0x36, 0x1C, 0x1C, 0x36, 0x63, 0x00}, /* X */
    {0x33, 0x33, 0x33, 0x1E, 0x0C, 0x0C, 0x1E, 0x00}, /* Y */
    {0x7F, 0x63, 0x31, 0x18, 0x4C, 0x66, 0x7F, 0x00}, /* Z */
    {0x1E, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1E, 0x00}, /* [ */
    {0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x40, 0x00}, /* \ */
    {0x1E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x00}, /* ] */
    {0x08, 0x1C, 0x36, 0x63, 0x00, 0x00, 0x00, 0x00}, /* ^ */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF}, /* _ */
};

static bool s_init_attempted;
static bool s_ready;
static bool s_spi_bus_owned;
static esp_lcd_panel_io_handle_t s_panel_io;
static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_stripe;
static SemaphoreHandle_t s_stripe_free;
static uint32_t s_draw_error_count;
static uint32_t s_render_count;
static int s_band_y;
static int s_band_height;
static display_st7789_theme_t s_theme = DISPLAY_ST7789_THEME_LIGHT;

static bool on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
        esp_lcd_panel_io_event_data_t *event_data, void *user_ctx)
{
    (void)panel_io;
    (void)event_data;
    (void)user_ctx;
    BaseType_t higher_priority_woken = pdFALSE;
    xSemaphoreGiveFromISR(s_stripe_free, &higher_priority_woken);
    return higher_priority_woken == pdTRUE;
}

static const uint8_t *glyph_for(char character)
{
    if (character >= 'a' && character <= 'z') {
        character = (char)(character - 'a' + 'A');
    }
    if (character < 0x20 || character > 0x5F) {
        character = '?';
    }
    return s_font8x8[character - 0x20];
}

static void stripe_fill(uint16_t color)
{
    for (size_t i = 0; i < STRIPE_PIXELS; ++i) {
        s_stripe[i] = color;
    }
}

static void band_put_pixel(int x, int y, uint16_t color)
{
    if (x < 0 || x >= DISPLAY_WIDTH_PX || y < s_band_y ||
            y >= s_band_y + s_band_height) return;
    s_stripe[(y - s_band_y) * DISPLAY_WIDTH_PX + x] = color;
}

static void fill_rect(int x, int y, int width, int height, uint16_t color)
{
    int x0 = x < 0 ? 0 : x;
    int x1 = x + width > DISPLAY_WIDTH_PX ? DISPLAY_WIDTH_PX : x + width;
    int y0 = y < s_band_y ? s_band_y : y;
    int y1 = y + height > s_band_y + s_band_height
            ? s_band_y + s_band_height : y + height;
    if (x0 >= x1 || y0 >= y1) return;
    for (int pixel_y = y0; pixel_y < y1; ++pixel_y) {
        uint16_t *row = &s_stripe[(pixel_y - s_band_y) * DISPLAY_WIDTH_PX];
        for (int pixel_x = x0; pixel_x < x1; ++pixel_x) row[pixel_x] = color;
    }
}

static void draw_text(int x, int y, const char *text, int scale,
        uint16_t color)
{
    if (text == NULL || scale < 1 || scale > 4) return;
    for (size_t column = 0; text[column] != '\0'; ++column) {
        int character_x = x + (int)column * FONT_WIDTH_PX * scale;
        if (character_x >= DISPLAY_WIDTH_PX) break;
        const uint8_t *glyph = glyph_for(text[column]);
        for (int glyph_y = 0; glyph_y < FONT_HEIGHT_PX; ++glyph_y) {
            uint8_t row_bits = glyph[glyph_y];
            for (int glyph_x = 0; glyph_x < FONT_WIDTH_PX; ++glyph_x) {
                if ((row_bits & (1u << glyph_x)) == 0) continue;
                int pixel_x = character_x + glyph_x * scale;
                int pixel_y = y + glyph_y * scale;
                for (int scale_y = 0; scale_y < scale; ++scale_y) {
                    for (int scale_x = 0; scale_x < scale; ++scale_x) {
                        band_put_pixel(pixel_x + scale_x,
                                pixel_y + scale_y, color);
                    }
                }
            }
        }
    }
}

static int text_width(const char *text, int scale)
{
    return text == NULL ? 0 : (int)strlen(text) * FONT_WIDTH_PX * scale;
}

static void draw_text_right(int right_x, int y, const char *text, int scale,
        uint16_t color)
{
    draw_text(right_x - text_width(text, scale), y, text, scale, color);
}

static void draw_text_centered(int x0, int x1, int y, const char *text, int scale,
        uint16_t color)
{
    int w = text_width(text, scale);
    int x = x0 + ((x1 - x0) - w) / 2;
    if (x < x0) x = x0;
    draw_text(x, y, text, scale, color);
}

static void log_draw_failure_throttled(const char *what, esp_err_t error)
{
    if (s_draw_error_count % DISPLAY_ERROR_LOG_PERIOD == 0) {
        ESP_LOGW(TAG, "%s failed: %s (occurrence %u)", what,
                esp_err_to_name(error), (unsigned)(s_draw_error_count + 1));
    }
    ++s_draw_error_count;
}

static bool stripe_present(void)
{
    esp_err_t error = esp_lcd_panel_draw_bitmap(s_panel,
            0, s_band_y, DISPLAY_WIDTH_PX, s_band_y + s_band_height, s_stripe);
    if (error != ESP_OK) {
        xSemaphoreGive(s_stripe_free);
        log_draw_failure_throttled("draw_bitmap", error);
        return false;
    }
    return true;
}

static void display_teardown(void)
{
    if (s_panel != NULL) {
        (void)esp_lcd_panel_del(s_panel);
        s_panel = NULL;
    }
    if (s_panel_io != NULL) {
        (void)esp_lcd_panel_io_del(s_panel_io);
        s_panel_io = NULL;
    }
    if (s_spi_bus_owned) {
        (void)spi_bus_free(BOARD_ST7789_SPI_HOST);
        s_spi_bus_owned = false;
    }
    if (s_stripe != NULL) {
        heap_caps_free(s_stripe);
        s_stripe = NULL;
    }
    if (s_stripe_free != NULL) {
        vSemaphoreDelete(s_stripe_free);
        s_stripe_free = NULL;
    }
}

static bool init_failed(const char *step, esp_err_t error)
{
    ESP_LOGE(TAG, "%s failed: %s; display disabled", step, esp_err_to_name(error));
    display_teardown();
    return false;
}

bool display_st7789_init(void)
{
    if (s_init_attempted) {
        return s_ready;
    }
    s_init_attempted = true;

    gpio_config_t backlight_config = {
        .pin_bit_mask = 1ULL << BOARD_ST7789_BL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&backlight_config);
    if (error != ESP_OK) return init_failed("backlight gpio_config", error);
    (void)gpio_set_level(BOARD_ST7789_BL_GPIO, 0);

    s_stripe_free = xSemaphoreCreateBinary();
    if (s_stripe_free == NULL) {
        return init_failed("stripe semaphore create", ESP_ERR_NO_MEM);
    }
    (void)xSemaphoreGive(s_stripe_free);

    s_stripe = heap_caps_malloc(STRIPE_BYTES, MALLOC_CAP_DMA);
    if (s_stripe == NULL) {
        return init_failed("DMA stripe alloc", ESP_ERR_NO_MEM);
    }

    spi_bus_config_t bus_config = {
        .mosi_io_num = BOARD_ST7789_MOSI_GPIO,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_ST7789_SCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = STRIPE_BYTES,
    };
    error = spi_bus_initialize(BOARD_ST7789_SPI_HOST, &bus_config,
            SPI_DMA_CH_AUTO);
    if (error != ESP_OK) return init_failed("spi_bus_initialize", error);
    s_spi_bus_owned = true;

    esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = BOARD_ST7789_CS_GPIO,
        .dc_gpio_num = BOARD_ST7789_DC_GPIO,
        .spi_mode = BOARD_ST7789_CS_GPIO < 0 ? 3 : 0,
        .pclk_hz = DISPLAY_SPI_CLOCK_HZ,
        .trans_queue_depth = DISPLAY_TRANS_QUEUE_DEPTH,
        .on_color_trans_done = on_color_trans_done,
        .user_ctx = NULL,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    error = esp_lcd_new_panel_io_spi(
            (esp_lcd_spi_bus_handle_t)BOARD_ST7789_SPI_HOST,
            &io_config, &s_panel_io);
    if (error != ESP_OK) return init_failed("esp_lcd_new_panel_io_spi", error);

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = BOARD_ST7789_RST_GPIO,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    error = esp_lcd_new_panel_st7789(s_panel_io, &panel_config, &s_panel);
    if (error != ESP_OK) return init_failed("esp_lcd_new_panel_st7789", error);

    error = esp_lcd_panel_reset(s_panel);
    if (error != ESP_OK) return init_failed("panel reset", error);
    vTaskDelay(pdMS_TO_TICKS(120));
    error = esp_lcd_panel_init(s_panel);
    if (error != ESP_OK) return init_failed("panel init", error);

    error = esp_lcd_panel_invert_color(s_panel, true);
    if (error != ESP_OK) return init_failed("invert_color", error);

    error = esp_lcd_panel_disp_on_off(s_panel, true);
    if (error != ESP_OK) return init_failed("disp_on_off", error);

    /* Clear screen to white */
    for (int band_y = 0; band_y < DISPLAY_HEIGHT_PX;
            band_y += DISPLAY_BAND_HEIGHT_PX) {
        if (xSemaphoreTake(s_stripe_free, DISPLAY_DMA_WAIT_TICKS) != pdTRUE) {
            return init_failed("clear-screen stripe wait", ESP_ERR_TIMEOUT);
        }
        s_band_y = band_y;
        s_band_height = DISPLAY_BAND_HEIGHT_PX;
        stripe_fill(COLOR_WHITE);
        if (!stripe_present()) {
            return init_failed("clear-screen draw", ESP_FAIL);
        }
    }

    (void)gpio_set_level(BOARD_ST7789_BL_GPIO, 1);
    s_ready = true;
    ESP_LOGI(TAG, "ST7789 240x240 ready (White Theme Fixed)");
    return true;
}

typedef enum {
    DISPLAY_TIME_UNSYNCED = 0,
    DISPLAY_TIME_UTC,
    DISPLAY_TIME_LOCAL_DAY,
    DISPLAY_TIME_LOCAL_NIGHT,
} display_time_state_t;

typedef struct {
    char clock_value[12];
    char date_value[20];
    char primary_value[16];
    char humidity_value[16];
    char pressure_value[16];
    char gas_value[16];
    char mq7_value[16];
    char dust_value[16];
    char network_header[16];
    display_time_state_t time_state;
    sensor_status_t primary_status;
    sensor_status_t bme_status;
    sensor_status_t gas_status;
    sensor_status_t mq7_status;
    sensor_status_t dust_status;
    bool wifi_connected;
    bool provisioned;
    bool ble_mesh_ready;
    access_status_snapshot_t access_status;
    bool access_status_stale;
    int64_t access_status_age_ms;
    int8_t access_status_rssi;
} display_frame_t;

static const char *access_module_short(uint8_t state)
{
    switch (state) {
    case ACCESS_STATUS_MODULE_READY: return "RDY";
    case ACCESS_STATUS_MODULE_ACTIVE: return "ACT";
    case ACCESS_STATUS_MODULE_ERROR: return "ERR";
    default: return "OFF";
    }
}

static const char *access_event_short(uint8_t event)
{
    switch (event) {
    case ACCESS_STATUS_EVENT_RFID: return "RFID";
    case ACCESS_STATUS_EVENT_FINGERPRINT: return "FPR";
    case ACCESS_STATUS_EVENT_KEYPAD: return "KPAD";
    case ACCESS_STATUS_EVENT_ENROLL: return "ENRL";
    default: return "NONE";
    }
}

static const char *access_result_short(uint8_t result)
{
    switch (result) {
    case ACCESS_STATUS_RESULT_GRANTED: return "GRANTED";
    case ACCESS_STATUS_RESULT_DENIED: return "DENIED";
    case ACCESS_STATUS_RESULT_SENSOR_ERROR: return "ERROR";
    case ACCESS_STATUS_RESULT_ENROLLED: return "ENROLLED";
    case ACCESS_STATUS_RESULT_ALREADY_ENROLLED: return "ALREADY";
    case ACCESS_STATUS_RESULT_LOCKED: return "LOCKED";
    default: return "NONE";
    }
}

static void format_time(uint64_t epoch_ms, display_frame_t *frame)
{
    (void)snprintf(frame->clock_value, sizeof(frame->clock_value), "--:--:--");
    (void)snprintf(frame->date_value, sizeof(frame->date_value), "UNSYNCED");
    frame->time_state = DISPLAY_TIME_UNSYNCED;
    if (epoch_ms == 0) return;

    time_t seconds = (time_t)(epoch_ms / 1000ULL);
    struct tm broken_down;
    const char *timezone = getenv("TZ");
    bool has_timezone = timezone != NULL && timezone[0] != '\0';
    struct tm *converted = has_timezone
            ? localtime_r(&seconds, &broken_down)
            : gmtime_r(&seconds, &broken_down);
    if (converted == NULL || broken_down.tm_year < 124) return;

    (void)snprintf(frame->clock_value, sizeof(frame->clock_value),
            "%02d:%02d:%02d", broken_down.tm_hour, broken_down.tm_min,
            broken_down.tm_sec);
    (void)snprintf(frame->date_value, sizeof(frame->date_value),
            "%02d/%02d", broken_down.tm_mday, broken_down.tm_mon + 1);
    frame->time_state = DISPLAY_TIME_LOCAL_DAY;
}

static void format_frame(const environment_raw_sensor_sample_t *sample,
        bool wifi_connected, bool provisioned, bool ble_mesh_ready,
        const access_status_snapshot_t *access_status,
        bool access_status_stale, int64_t access_status_age_ms,
        int8_t access_status_rssi,
        display_frame_t *frame)
{
    memset(frame, 0, sizeof(*frame));
    format_time(sample->observed_at_epoch_ms, frame);
    frame->bme_status = sample->bme680_status;
    frame->gas_status = sample->bme680_gas_status;
    frame->mq7_status = sample->mq7_status;
    frame->dust_status = sample->gp2y1010_status;
    frame->wifi_connected = wifi_connected;
    frame->provisioned = provisioned;
    frame->ble_mesh_ready = ble_mesh_ready;
    if (access_status != NULL) frame->access_status = *access_status;
    frame->access_status_stale = access_status_stale;
    frame->access_status_age_ms = access_status_age_ms;
    frame->access_status_rssi = access_status_rssi;

    bool bme_valid = sample->bme680_status == SENSOR_STATUS_VALID &&
            isfinite(sample->bme680_temperature_degc) &&
            isfinite(sample->bme680_humidity_percent) &&
            isfinite(sample->pressure_hpa);

    if (bme_valid) {
        (void)snprintf(frame->primary_value, sizeof(frame->primary_value),
                "%.1fC", sample->bme680_temperature_degc);
        (void)snprintf(frame->humidity_value, sizeof(frame->humidity_value),
                "%.0f%%", sample->bme680_humidity_percent);
        (void)snprintf(frame->pressure_value, sizeof(frame->pressure_value),
                "%.0fhPa", sample->pressure_hpa);
        frame->primary_status = SENSOR_STATUS_VALID;
    } else {
        (void)snprintf(frame->primary_value, sizeof(frame->primary_value), "--.-C");
        (void)snprintf(frame->humidity_value, sizeof(frame->humidity_value), "--%%");
        (void)snprintf(frame->pressure_value, sizeof(frame->pressure_value), "---");
        frame->primary_status = sample->bme680_status;
    }

    if (sample->bme680_gas_status == SENSOR_STATUS_VALID &&
            isfinite(sample->gas_resistance_ohm)) {
        (void)snprintf(frame->gas_value, sizeof(frame->gas_value), "%.0fK",
                sample->gas_resistance_ohm / 1000.0);
    } else {
        (void)snprintf(frame->gas_value, sizeof(frame->gas_value), "---");
    }

    if (sample->mq7_status == SENSOR_STATUS_VALID && isfinite(sample->mq7_co_ppm)) {
        (void)snprintf(frame->mq7_value, sizeof(frame->mq7_value), "%.1fP",
                sample->mq7_co_ppm);
    } else if (sample->mq7_status != SENSOR_STATUS_NOT_INITIALIZED &&
               sample->mq7_status != SENSOR_STATUS_IO_ERROR) {
        (void)snprintf(frame->mq7_value, sizeof(frame->mq7_value), "%dmV",
                sample->mq7_adc_millivolts);
    } else {
        (void)snprintf(frame->mq7_value, sizeof(frame->mq7_value), "---");
    }

    gp2y_ui_text_t dust_text;
    gp2y_format_ui_text(sample->gp2y1010_direct_state,
            sample->gp2y1010_calibration_state,
            sample->gp2y1010_sample_count > 0,
            sample->gp2y1010_status == SENSOR_STATUS_STALE,
            sample->gp2y1010_vo_millivolts,
            sample->gp2y1010_delta_millivolts,
            sample->gp2y1010_sample_age_ms, &dust_text);
    (void)snprintf(frame->dust_value, sizeof(frame->dust_value), "%s",
            dust_text.value);

    (void)snprintf(frame->network_header, sizeof(frame->network_header), "%s",
            wifi_connected ? "WIFI" : (provisioned ? "OFFLINE" :
            (ble_mesh_ready ? "MESH" : "LOCAL")));
}

static void draw_scene(const display_frame_t *frame,
        const display_palette_t *palette)
{
    /* -------------------------------------------------------------
     * Region 1: Header Bar (Y = 0..25)
     * ------------------------------------------------------------- */
    fill_rect(0, 0, DISPLAY_WIDTH_PX, 3, palette->accent);
    draw_text(10, 6, "SMART ACCESS", 1, palette->foreground);
    draw_text_right(230, 6, frame->clock_value, 1, palette->foreground);

    if (frame->access_status_stale) {
        draw_text(10, 16, "NODE: DISCONNECTED", 1, palette->warning);
    } else {
        draw_text(10, 16, "NODE: ACCESS LINK OK", 1, palette->ok);
    }
    draw_text_right(230, 16, frame->network_header, 1,
            frame->wifi_connected ? palette->ok : palette->accent);
    fill_rect(8, 26, 224, 1, palette->divider);

    /* -------------------------------------------------------------
     * Region 2: Keypad PIN Display Area (Y = 28..120) - LARGEST REGION
     * ------------------------------------------------------------- */
    draw_text(10, 30, "KEYPAD PIN ENTRY", 1, palette->accent);

    uint8_t digits = frame->access_status.keypad_digits;
    uint8_t last_ev_kind = frame->access_status.last_event_kind;
    uint8_t last_ev_res = frame->access_status.last_event_result;

    if (digits > 0) {
        draw_text_right(230, 30, "ENTERING...", 1, palette->accent);
    } else if (last_ev_kind == ACCESS_STATUS_EVENT_KEYPAD) {
        if (last_ev_res == ACCESS_STATUS_RESULT_GRANTED) {
            draw_text_right(230, 30, "GRANTED", 1, palette->ok);
        } else if (last_ev_res == ACCESS_STATUS_RESULT_DENIED) {
            draw_text_right(230, 30, "DENIED", 1, palette->error);
        } else if (last_ev_res == ACCESS_STATUS_RESULT_LOCKED) {
            draw_text_right(230, 30, "LOCKED", 1, palette->error);
        } else {
            draw_text_right(230, 30, "IDLE", 1, palette->muted);
        }
    } else {
        draw_text_right(230, 30, "IDLE", 1, palette->muted);
    }

    /* Outer box & inner box (X=12..228, Y=42..86, Height=44) */
    fill_rect(12, 42, 216, 44, palette->divider);
    fill_rect(14, 44, 212, 40, palette->box_bg);

    if (digits > 0) {
        /* Draw masked bullet dots for entered digits */
        uint8_t count = digits > 12 ? 12 : digits;
        int dot_size = 10;
        int dot_spacing = 6;
        int total_w = count * dot_size + (count - 1) * dot_spacing;
        int start_x = 12 + (216 - total_w) / 2;
        int dot_y = 44 + (40 - dot_size) / 2;
        for (uint8_t d = 0; d < count; ++d) {
            fill_rect(start_x + d * (dot_size + dot_spacing), dot_y,
                    dot_size, dot_size, palette->foreground);
        }
    } else if (last_ev_kind == ACCESS_STATUS_EVENT_KEYPAD) {
        if (last_ev_res == ACCESS_STATUS_RESULT_GRANTED) {
            draw_text_centered(14, 226, 56, "ACCESS GRANTED", 2, palette->ok);
        } else if (last_ev_res == ACCESS_STATUS_RESULT_DENIED) {
            draw_text_centered(14, 226, 56, "ACCESS DENIED", 2, palette->error);
        } else if (last_ev_res == ACCESS_STATUS_RESULT_LOCKED) {
            draw_text_centered(14, 226, 56, "LOCKED OUT", 2, palette->error);
        } else {
            draw_text_centered(14, 226, 56, "[ ENTER PIN # ]", 2, palette->muted);
        }
    } else {
        draw_text_centered(14, 226, 56, "[ ENTER PIN # ]", 2, palette->muted);
    }

    /* Keypad Sub-Info */
    char digit_str[32];
    (void)snprintf(digit_str, sizeof(digit_str), "DIGITS: %u/12", (unsigned)digits);
    draw_text(14, 92, digit_str, 1, palette->foreground);
    draw_text_right(226, 92, "*:CLR  #:ENTER", 1, palette->muted);

    char kpad_status[40];
    (void)snprintf(kpad_status, sizeof(kpad_status), "KPAD:%s  FPR:%s  RFID:%s",
            access_module_short(frame->access_status.keypad_state),
            access_module_short(frame->access_status.fingerprint_state),
            access_module_short(frame->access_status.rfid_state));
    draw_text(14, 106, kpad_status, 1, palette->muted);

    fill_rect(8, 120, 224, 1, palette->divider);

    /* -------------------------------------------------------------
     * Region 3: Access Node Status Panel (Y = 122..160)
     * ------------------------------------------------------------- */
    draw_text(10, 124, "ACCESS CONTROL", 1, palette->accent);
    if (frame->access_status_stale) {
        draw_text_right(230, 124, "MESH: NO LINK", 1, palette->warning);
    } else {
        draw_text_right(230, 124, "MESH: 0xC001", 1, palette->ok);
    }

    char event_buf[48];
    (void)snprintf(event_buf, sizeof(event_buf), "EV: %s %s",
            access_event_short(last_ev_kind),
            access_result_short(last_ev_res));
    draw_text(14, 136, event_buf, 1, palette->foreground);

    char age_buf[24];
    if (frame->access_status_stale) {
        (void)snprintf(age_buf, sizeof(age_buf), "AGE: STALE");
    } else {
        (void)snprintf(age_buf, sizeof(age_buf), "AGE: %lldS",
                (long long)(frame->access_status_age_ms / 1000));
    }
    draw_text_right(230, 136, age_buf, 1,
            frame->access_status_stale ? palette->warning : palette->muted);

    bool is_unlocked = (last_ev_res == ACCESS_STATUS_RESULT_GRANTED);
    draw_text(14, 148, is_unlocked ? "RELAY: UNLOCKED" : "RELAY: LOCKED", 1,
            is_unlocked ? palette->ok : palette->foreground);
    draw_text_right(230, 148, "AUTH: LOCAL-FIRST", 1, palette->muted);

    fill_rect(8, 160, 224, 1, palette->divider);

    /* -------------------------------------------------------------
     * Region 4: Environment Sensors Grid (Y = 162..238)
     * ------------------------------------------------------------- */
    draw_text(10, 164, "ENVIRONMENT SENSORS", 1, palette->accent);
    draw_text_right(230, 164,
            frame->bme_status == SENSOR_STATUS_VALID ? "BME680: OK" : "BME680: WAIT", 1,
            frame->bme_status == SENSOR_STATUS_VALID ? palette->ok : palette->warning);

    /* 3-column Sensor Grid */
    /* Row 1: Temp, Humidity, Pressure */
    draw_text(14, 176, "TEMP", 1, palette->muted);
    draw_text(14, 186, frame->primary_value, 2, palette->foreground);

    draw_text(94, 176, "HUMIDITY", 1, palette->muted);
    draw_text(94, 186, frame->humidity_value, 2, palette->foreground);

    draw_text(174, 176, "PRESSURE", 1, palette->muted);
    draw_text(174, 186, frame->pressure_value, 1, palette->foreground);

    /* Row 2: Gas, CO (MQ7), Dust */
    draw_text(14, 206, "GAS(RES)", 1, palette->muted);
    draw_text(14, 216, frame->gas_value, 1, palette->foreground);

    draw_text(94, 206, "CO(MQ7)", 1, palette->muted);
    draw_text(94, 216, frame->mq7_value, 1, palette->foreground);

    draw_text(174, 206, "DUST", 1, palette->muted);
    draw_text(174, 216, frame->dust_value, 1, palette->foreground);

    fill_rect(8, 228, 224, 1, palette->divider);
    draw_text(10, 231, "ST7789 240x240", 1, palette->muted);
    draw_text_right(230, 231, "SYS: HEALTHY", 1, palette->muted);
}

static bool render_frame(const display_frame_t *frame,
        const display_palette_t *palette)
{
    for (int band_y = 0; band_y < DISPLAY_HEIGHT_PX;
            band_y += DISPLAY_BAND_HEIGHT_PX) {
        if (xSemaphoreTake(s_stripe_free, DISPLAY_DMA_WAIT_TICKS) != pdTRUE) {
            log_draw_failure_throttled("band wait", ESP_ERR_TIMEOUT);
            return false;
        }
        s_band_y = band_y;
        s_band_height = DISPLAY_BAND_HEIGHT_PX;
        stripe_fill(palette->background);
        draw_scene(frame, palette);
        if (!stripe_present()) return false;
    }
    return true;
}

void display_st7789_set_theme(display_st7789_theme_t theme)
{
    (void)theme;
    s_theme = DISPLAY_ST7789_THEME_LIGHT;
}

void display_st7789_render_sample_with_access(
        const environment_raw_sensor_sample_t *sample,
        bool wifi_connected,
        bool provisioned,
        bool ble_mesh_ready,
        const access_status_snapshot_t *access_status,
        bool access_status_stale,
        int64_t access_status_age_ms,
        int8_t access_status_rssi)
{
    if (!s_ready || sample == NULL) return;

    display_frame_t frame;
    format_frame(sample, wifi_connected, provisioned, ble_mesh_ready,
            access_status, access_status_stale, access_status_age_ms,
            access_status_rssi, &frame);
    const display_palette_t *palette = &LIGHT_PALETTE;
    if (!render_frame(&frame, palette)) return;

    ++s_render_count;
    ESP_LOGI(TAG, "render=%u theme=LIGHT time=%s primary=%s humidity=%s "
            "pressure=%s gas=%s mq7=%s dust=%s access_stale=%d "
            "digits=%u event=%s/%s",
            (unsigned)s_render_count, frame.clock_value,
            frame.primary_value, frame.humidity_value,
            frame.pressure_value, frame.gas_value, frame.mq7_value,
            frame.dust_value, frame.access_status_stale,
            (unsigned)frame.access_status.keypad_digits,
            access_event_short(frame.access_status.last_event_kind),
            access_result_short(frame.access_status.last_event_result));
}

void display_st7789_render_sample(
        const environment_raw_sensor_sample_t *sample,
        bool wifi_connected,
        bool provisioned,
        bool ble_mesh_ready)
{
    display_st7789_render_sample_with_access(sample, wifi_connected,
            provisioned, ble_mesh_ready, NULL, true, 0, 0);
}

bool display_st7789_show_qr_modules(const uint8_t *qrcode)
{
    if (!s_ready || qrcode == NULL) return false;

    int size = qrcodegen_getSize(qrcode);
    if (size > 33) return false;

    int scale = 6;
    int qr_px = size * scale;
    int x0 = (DISPLAY_WIDTH_PX - qr_px) / 2;
    int y0 = (DISPLAY_HEIGHT_PX - qr_px) / 2;

    for (int band_y = 0; band_y < DISPLAY_HEIGHT_PX; band_y += DISPLAY_BAND_HEIGHT_PX) {
        if (xSemaphoreTake(s_stripe_free, DISPLAY_DMA_WAIT_TICKS) != pdTRUE) {
            log_draw_failure_throttled("band wait", ESP_ERR_TIMEOUT);
            return false;
        }
        s_band_y = band_y;
        s_band_height = DISPLAY_BAND_HEIGHT_PX;
        stripe_fill(COLOR_WHITE);

        /* Top header text */
        draw_text_centered(0, DISPLAY_WIDTH_PX, 12, "SCAN QR TO PAIR", 1, COLOR_BLACK);

        /* Render QR dark modules */
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                if (qrcodegen_getModule(qrcode, x, y)) {
                    fill_rect(x0 + x * scale, y0 + y * scale, scale, scale, COLOR_BLACK);
                }
            }
        }

        /* Bottom subtext */
        draw_text_centered(0, DISPLAY_WIDTH_PX, 218, "SMART HOME PAIRING", 1, COLOR_LIGHT_MUTED);

        if (!stripe_present()) return false;
    }
    return true;
}

bool display_st7789_show_qr(const char *qr_text)
{
    if (!s_ready || qr_text == NULL) return false;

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
        ESP_LOGE(TAG, "Failed to encode QR text for ST7789");
        return false;
    }

    bool shown = display_st7789_show_qr_modules(qrcode);
    prov_seal_zeroize(tempBuffer, sizeof(tempBuffer));
    prov_seal_zeroize(qrcode, sizeof(qrcode));
    return shown;
}


