// ESP32-CAM (AI-Thinker) RTSP frame source.
//
// The board does one job: publish VGA JPEG frames over RTSP so the laptop can
// run detection, landmarks, quality gating, and matching. It holds no
// templates, makes no access decision, and drives no relay.
//
// Boot path:
//   stored or built-in credentials -> join router -> serve RTSP
//   no credentials, or join fails  -> setup AP -> wait for POST /provision

#include <Arduino.h>
#include <OV2640.h>
#include <WiFi.h>

#include "camera.h"
#include "http_api.h"
#include "provisioning.h"
#include "rtsp_service.h"

namespace {

constexpr uint32_t kBootJoinTimeoutMs = 15000;

OV2640 camera;
bool cameraReady = false;

void startStreaming() {
    if (!cameraReady) {
        Serial.println("[main] camera unavailable, not starting RTSP");
        return;
    }
    rtsp::begin(camera, WiFi.localIP());
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println();
    Serial.println("[main] esp32cam_rtsp starting");

    cameraReady = cameraBegin(camera);
    if (!cameraReady) {
        // Keep going rather than halting: the control server still answers, so
        // the board reports the fault instead of looking simply dead.
        Serial.println("[main] check the ribbon cable and the 5V supply");
    }

    const WifiCredentials stored = loadCredentials();
    if (stored.isUsable()) {
        WiFi.mode(WIFI_STA);
        if (joinNetwork(stored, kBootJoinTimeoutMs)) {
            http_api::begin(/*allowProvisioning=*/false);
            startStreaming();
            return;
        }
        Serial.println("[main] stored network unreachable, falling back to setup AP");
    }

    startSetupAccessPoint();
    http_api::begin(/*allowProvisioning=*/true);
    Serial.printf("[main] join \"%s\" then POST /provision to 192.168.4.1\n",
                  setupAccessPointSsid());
}

void loop() {
    http_api::loop();

    if (http_api::consumeStationHandoff()) {
        // Provisioning succeeded. Drop the setup AP so the board presents a
        // single interface, then start serving on the address the laptop was
        // already given.
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        Serial.println("[main] setup AP closed");
        startStreaming();
    }

    rtsp::loop();
}
