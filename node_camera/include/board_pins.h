#ifndef BOARD_PINS_H
#define BOARD_PINS_H

/* AI-Thinker ESP32-CAM with OV2640. Keep all board-owned GPIO assignments in
 * one place so camera, flash-LED, and SDMMC conflicts are compile-time facts. */
#define BOARD_CAMERA_PIN_PWDN 32
#define BOARD_CAMERA_PIN_RESET -1
#define BOARD_CAMERA_PIN_XCLK 0
#define BOARD_CAMERA_PIN_SIOD 26
#define BOARD_CAMERA_PIN_SIOC 27
#define BOARD_CAMERA_PIN_D7 35
#define BOARD_CAMERA_PIN_D6 34
#define BOARD_CAMERA_PIN_D5 39
#define BOARD_CAMERA_PIN_D4 36
#define BOARD_CAMERA_PIN_D3 21
#define BOARD_CAMERA_PIN_D2 19
#define BOARD_CAMERA_PIN_D1 18
#define BOARD_CAMERA_PIN_D0 5
#define BOARD_CAMERA_PIN_VSYNC 25
#define BOARD_CAMERA_PIN_HREF 23
#define BOARD_CAMERA_PIN_PCLK 22

#define BOARD_FLASH_LED_PIN 4

/* ESP32 SDMMC host slot 1 fixed IOMUX pins. The AI-Thinker socket is wired to
 * these signals. One-bit mode uses only CLK/CMD/D0 and leaves GPIO4 available
 * to the flash LED; four-bit mode would conflict on D1/GPIO4. */
#define BOARD_SDMMC_SLOT 1
#define BOARD_SDMMC_PIN_CLK 14
#define BOARD_SDMMC_PIN_CMD 15
#define BOARD_SDMMC_PIN_D0 2
#define BOARD_SDMMC_PIN_D1 4
#define BOARD_SDMMC_PIN_D2 12
#define BOARD_SDMMC_PIN_D3 13

#if BOARD_FLASH_LED_PIN != BOARD_SDMMC_PIN_D1
#error "AI-Thinker flash LED / SDMMC D1 conflict assumption changed"
#endif

#endif
