#include "http_api.h"

#include <WebServer.h>
#include <WiFi.h>

#include "provisioning.h"
#include "rtsp_service.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

namespace http_api {
namespace {

constexpr uint32_t kJoinTimeoutMs = 15000;

// Presented by the laptop on /forget once the board is on the LAN.
constexpr char kTokenHeader[] = "X-Control-Token";

// The provisioning reply travels over the setup AP, so the AP has to stay up
// long enough for the laptop to actually receive it before we tear it down.
constexpr uint32_t kHandoffDelayMs = 2000;

WebServer server(80);

bool handoffPending = false;
uint32_t handoffAtMs = 0;
bool rebootPending = false;
uint32_t rebootAtMs = 0;

// True only while the setup AP is the way in. See begin() in http_api.h.
bool provisioningAllowed = false;

String jsonEscape(const String &value) {
    String escaped;
    escaped.reserve(value.length() + 8);
    for (size_t index = 0; index < value.length(); ++index) {
        const char character = value[index];
        switch (character) {
            case '"':
                escaped += "\\\"";
                break;
            case '\\':
                escaped += "\\\\";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(character) < 0x20) {
                    char buffer[7];
                    snprintf(buffer, sizeof(buffer), "\\u%04x", character);
                    escaped += buffer;
                } else {
                    escaped += character;
                }
        }
    }
    return escaped;
}

void sendJson(int code, const String &body) {
    server.send(code, "application/json", body);
}

void sendError(int code, const char *reason) {
    sendJson(code, String("{\"status\":\"error\",\"reason\":\"") + reason + "\"}");
}

// Compares the whole token every time rather than bailing at the first wrong
// character, so the time taken says nothing about how much of it was right.
bool hasValidControlToken() {
    const String expected = CONTROL_TOKEN;
    const String presented = server.header(kTokenHeader);
    if (expected.length() == 0 || presented.length() != expected.length()) {
        return false;
    }
    uint8_t difference = 0;
    for (size_t index = 0; index < expected.length(); ++index) {
        difference |= static_cast<uint8_t>(presented[index] ^ expected[index]);
    }
    return difference == 0;
}

// A minimal page so the board can also be provisioned from a phone when the
// dashboard is not at hand.
void handleRoot() {
    if (!provisioningAllowed) {
        // Serving the form here would invite someone to fill it in and get a
        // 403 for their trouble. Say why instead.
        server.send(200, "text/html",
                    F("<!doctype html><meta name=viewport content='width=device-width'>"
                      "<title>ESP32-CAM</title><h3>ESP32-CAM</h3>"
                      "<p>This board is already on a network. To move it to a "
                      "different one, make it forget its network first; it then "
                      "comes back up as an access point you can set up from."));
        return;
    }
    String page = F(
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>ESP32-CAM setup</title>"
        "<h3>ESP32-CAM setup</h3>"
        "<form method=POST action=/provision>"
        "<p>WiFi name<br><input name=ssid autocapitalize=off></p>"
        "<p>Password<br><input name=password type=password></p>"
        "<button>Connect</button></form>");
    server.send(200, "text/html", page);
}

void handleStatus() {
    const bool connected = WiFi.status() == WL_CONNECTED;
    String body = "{\"status\":\"ok\",\"connected\":";
    body += connected ? "true" : "false";
    body += ",\"ssid\":\"" + jsonEscape(WiFi.SSID()) + "\"";
    body += ",\"ip\":\"" + (connected ? WiFi.localIP().toString() : String("")) + "\"";
    body += ",\"rtsp\":\"" + jsonEscape(rtsp::url()) + "\"";
    body += ",\"streaming\":";
    body += rtsp::hasClient() ? "true" : "false";
    body += ",\"rssi\":" + String(connected ? WiFi.RSSI() : 0);
    body += ",\"heap\":" + String(ESP.getFreeHeap());
    body += "}";
    sendJson(200, body);
}

void handleProvision() {
    if (!provisioningAllowed) {
        // Refuse before touching the radio. Attempting the join and failing is
        // itself the denial of service: the board would leave the LAN for the
        // duration and, if the network named does not exist, not come back.
        sendError(403, "provisioning is only accepted over the setup access point");
        return;
    }

    const String ssid = server.arg("ssid");
    const String password = server.arg("password");
    if (ssid.length() == 0) {
        sendError(400, "ssid is required");
        return;
    }

    // AP+STA so the laptop keeps its connection to us while we try the router.
    // A failed attempt must not strand the board with no way back in.
    WiFi.mode(WIFI_AP_STA);
    const WifiCredentials candidate{ssid, password};
    if (!joinNetwork(candidate, kJoinTimeoutMs)) {
        WiFi.mode(WIFI_AP);
        sendError(502, "could not join that network");
        return;
    }

    saveCredentials(candidate);
    const String ip = WiFi.localIP().toString();
    String body = "{\"status\":\"connected\",\"ip\":\"" + ip + "\"";
    body += ",\"rtsp\":\"rtsp://" + ip + ":8554/mjpeg/1\"}";
    sendJson(200, body);

    handoffPending = true;
    handoffAtMs = millis() + kHandoffDelayMs;
}

// Offboarding for the camera itself: drop the stored credentials and come back
// up in provisioning mode. GPIO0 is the camera clock on this board, so there is
// no physical button available for this.
//
// It has to stay reachable on the LAN, because it is the only way to move a
// working board to another router. But unauthenticated it is also a reboot
// lever for anyone on the network, so over the station link it needs the token.
// Over the setup AP it stays open: nothing is stored there yet to protect, and
// the phone form has no way to send a header.
void handleForget() {
    if (!provisioningAllowed && !hasValidControlToken()) {
        sendError(401, "control token required");
        return;
    }

    clearCredentials();
    sendJson(200, "{\"status\":\"forgotten\"}");
    rebootPending = true;
    rebootAtMs = millis() + 500;
}

void handleNotFound() { sendError(404, "no such endpoint"); }

}  // namespace

void begin(bool allowProvisioning) {
    provisioningAllowed = allowProvisioning;

    // WebServer discards headers it was not told to keep, so the token would
    // read as absent without this.
    const char *collected[] = {kTokenHeader};
    server.collectHeaders(collected, 1);

    server.on("/", HTTP_GET, handleRoot);
    server.on("/status", HTTP_GET, handleStatus);
    server.on("/provision", HTTP_POST, handleProvision);
    server.on("/forget", HTTP_POST, handleForget);
    server.onNotFound(handleNotFound);
    server.begin();
    Serial.printf("[http] control server on port 80, provisioning %s\n",
                  allowProvisioning ? "open" : "closed");
}

void loop() {
    server.handleClient();
    if (rebootPending && millis() >= rebootAtMs) {
        Serial.println("[http] credentials cleared, restarting");
        ESP.restart();
    }
}

bool consumeStationHandoff() {
    if (!handoffPending || millis() < handoffAtMs) {
        return false;
    }
    handoffPending = false;
    // The setup AP is about to close. From here the LAN is the only way in, and
    // provisioning must not be reachable from there.
    provisioningAllowed = false;
    return true;
}

}  // namespace http_api
