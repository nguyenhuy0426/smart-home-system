#include "rtsp_service.h"

#include <WiFi.h>

#include "CRtspSession.h"
#include "OV2640Streamer.h"

namespace rtsp {
namespace {

constexpr uint16_t kPort = 8554;

// 80 ms between frames is 12.5 fps, inside the 10-15 fps the laptop pipeline
// was sized for. Pushing harder makes the ESP32 drop packets rather than
// deliver more usable frames.
constexpr uint32_t kFrameIntervalMs = 80;

WiFiServer server(kPort);
CStreamer *streamer = nullptr;
CRtspSession *session = nullptr;

// The session stores a pointer to its socket and never owns it, so the socket
// has to outlive the session. One long-lived object serves that purpose and
// avoids leaking a WiFiClient on every reconnect.
WiFiClient client;

String advertisedUrl;
bool running = false;
uint32_t lastFrameMs = 0;

void dropSession() {
    delete session;
    session = nullptr;
    client.stop();
    Serial.println("[rtsp] client gone");
}

}  // namespace

void begin(OV2640 &cam, const IPAddress &ip) {
    if (running) {
        return;
    }
    streamer = new OV2640Streamer(&cam);
    streamer->setURI(ip.toString() + ":" + String(kPort));
    advertisedUrl = "rtsp://" + ip.toString() + ":" + String(kPort) + "/mjpeg/1";

    server.begin();
    running = true;
    lastFrameMs = millis();
    Serial.printf("[rtsp] serving %s\n", advertisedUrl.c_str());
}

void loop() {
    if (!running) {
        return;
    }

    if (session != nullptr) {
        session->handleRequests(0);
        if (session->m_stopped) {
            dropSession();
            return;
        }
        const uint32_t now = millis();
        // Unsigned subtraction keeps this correct across the millis() rollover.
        if (now - lastFrameMs >= kFrameIntervalMs) {
            streamer->streamImage(now);
            lastFrameMs = now;
        }
        return;
    }

    WiFiClient incoming = server.accept();
    if (!incoming) {
        return;
    }
    client = incoming;
    session = new CRtspSession(&client, streamer);
    lastFrameMs = millis();
    Serial.printf("[rtsp] client %s connected\n",
                  client.remoteIP().toString().c_str());
}

bool isRunning() { return running; }

bool hasClient() { return session != nullptr; }

String url() { return advertisedUrl; }

}  // namespace rtsp
