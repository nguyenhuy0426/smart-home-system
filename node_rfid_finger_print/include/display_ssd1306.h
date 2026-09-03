#ifndef DISPLAY_SSD1306_H
#define DISPLAY_SSD1306_H

#include "access_i2c_bus.h"
#include <stdbool.h>
#include <stdint.h>

#define SSD1306_WIDTH   128
#define SSD1306_HEIGHT  64

typedef enum {
    DISPLAY_ENROLL_NONE = 0,
    DISPLAY_ENROLL_RFID,
    DISPLAY_ENROLL_FP,
    DISPLAY_ENROLL_FACE,
    DISPLAY_ENROLL_DELETE,
} display_enroll_type_t;

typedef struct {
    bool rfid_ready;
    bool fp_ready;
    bool wifi_ready;
    bool door_unlocked;
    char ip_str[16];
    char event_title[24];
    char event_detail[24];
    char event_result[24];
    int64_t event_expiry_ms;

    /* Dedicated Enrollment Mode state */
    bool enroll_active;
    display_enroll_type_t enroll_type;
    int enroll_stage;
    char enroll_prompt[32];
    int64_t enroll_deadline_ms;
} display_state_t;

bool display_ssd1306_init(i2c_master_bus_handle_t bus);
bool display_ssd1306_is_ready(void);
void display_ssd1306_clear(void);
void display_ssd1306_refresh(const display_state_t *state);
void display_ssd1306_set_event(display_state_t *state, const char *title, const char *detail, const char *result, uint32_t duration_ms);
void display_ssd1306_set_enroll_mode(display_state_t *state, display_enroll_type_t type, int stage, const char *prompt, uint32_t duration_ms);
void display_ssd1306_clear_enroll_mode(display_state_t *state);
bool display_ssd1306_show_qr(const char *qr_text);
bool display_ssd1306_show_qr_modules(const uint8_t *qrcode);

#endif /* DISPLAY_SSD1306_H */

