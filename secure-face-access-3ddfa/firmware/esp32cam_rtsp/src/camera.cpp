#include "camera.h"

#include <Arduino.h>
#include <esp_camera.h>

#include "camera_pins.h"

namespace {

// 640x480 keeps the face large enough for the 3DDFA landmark stage while
// staying inside what an ESP32 can JPEG-encode and push at ~10-15 fps.
constexpr framesize_t kFrameSize = FRAMESIZE_VGA;

// Lower number means better quality and bigger frames. 12 is the usual
// compromise on this board: sharp enough for recognition, small enough that
// the WiFi radio keeps up.
constexpr int kJpegQuality = 12;

camera_config_t buildConfig() {
    camera_config_t config = {};
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Y2_GPIO_NUM;
    config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM;
    config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM;
    config.pin_d7 = Y9_GPIO_NUM;
    config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM;
    config.pin_href = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_JPEG;
    config.frame_size = kFrameSize;
    config.jpeg_quality = kJpegQuality;

    // Two frame buffers in PSRAM let capture and transmit overlap. Without
    // PSRAM there is only room for one, and the stream simply runs slower
    // instead of failing to start.
    if (psramFound()) {
        config.fb_count = 2;
        config.fb_location = CAMERA_FB_IN_PSRAM;
        config.grab_mode = CAMERA_GRAB_LATEST;
    } else {
        config.fb_count = 1;
        config.fb_location = CAMERA_FB_IN_DRAM;
        config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
    }
    return config;
}

}  // namespace

bool cameraBegin(OV2640 &cam) {
    esp_err_t status = cam.init(buildConfig());
    if (status != ESP_OK) {
        Serial.printf("[camera] init failed: 0x%x\n", status);
        return false;
    }

    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor != nullptr) {
        // The OV2640 module ships mounted upside down on most AI-Thinker
        // clones; correcting it here keeps the laptop from having to rotate
        // every frame before detection.
        sensor->set_vflip(sensor, 1);
        sensor->set_hmirror(sensor, 0);
    }

    Serial.printf("[camera] ready, psram=%d\n", psramFound() ? 1 : 0);
    return true;
}
