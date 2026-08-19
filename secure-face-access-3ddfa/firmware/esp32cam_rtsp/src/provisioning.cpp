#include "provisioning.h"

#include <Preferences.h>
#include <WiFi.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

namespace {

constexpr char kNamespace[] = "facecam";
constexpr char kKeySsid[] = "ssid";
constexpr char kKeyPassword[] = "pass";

// Set by clearCredentials(), cleared by saveCredentials(). Without it a wipe
// would only last until the next boot, because loadCredentials() would fall
// straight back to the build-time defaults.
constexpr char kKeyCleared[] = "cleared";

constexpr char kApSsid[] = "ESP32CAM-Setup";

// The AP hands out 192.168.4.x, which is the ESP32 default. Pinning it here
// means the laptop client can hard-code the provisioning endpoint instead of
// having to discover it.
const IPAddress kApAddress(192, 168, 4, 1);
const IPAddress kApNetmask(255, 255, 255, 0);

}  // namespace

const char *setupAccessPointSsid() { return kApSsid; }

WifiCredentials loadCredentials() {
    Preferences prefs;
    WifiCredentials credentials;
    bool cleared = false;
    if (prefs.begin(kNamespace, /*readOnly=*/true)) {
        credentials.ssid = prefs.getString(kKeySsid, "");
        credentials.password = prefs.getString(kKeyPassword, "");
        cleared = prefs.getBool(kKeyCleared, false);
        prefs.end();
    }
    // The build-time defaults are a first-boot convenience only. Once someone
    // has told the board to forget, rejoining the very network they asked it to
    // drop would make /forget a no-op that merely looks like it worked.
    if (!credentials.isUsable() && !cleared) {
        credentials.ssid = DEFAULT_WIFI_SSID;
        credentials.password = DEFAULT_WIFI_PASSWORD;
    }
    return credentials;
}

void saveCredentials(const WifiCredentials &credentials) {
    Preferences prefs;
    if (!prefs.begin(kNamespace, /*readOnly=*/false)) {
        Serial.println("[nvs] could not open namespace for write");
        return;
    }
    prefs.putString(kKeySsid, credentials.ssid);
    prefs.putString(kKeyPassword, credentials.password);
    prefs.remove(kKeyCleared);
    prefs.end();
}

void clearCredentials() {
    Preferences prefs;
    if (!prefs.begin(kNamespace, /*readOnly=*/false)) {
        Serial.println("[nvs] could not open namespace to clear");
        return;
    }
    prefs.clear();
    prefs.putBool(kKeyCleared, true);
    prefs.end();
}

bool joinNetwork(const WifiCredentials &credentials, uint32_t timeoutMs) {
    if (!credentials.isUsable()) {
        return false;
    }
    Serial.printf("[wifi] joining \"%s\"\n", credentials.ssid.c_str());
    WiFi.begin(credentials.ssid.c_str(), credentials.password.c_str());

    const uint32_t deadline = millis() + timeoutMs;
    while (millis() < deadline) {
        if (WiFi.status() == WL_CONNECTED) {
            // Modem sleep adds tens of milliseconds of jitter per frame, which
            // shows up as stutter in the RTSP stream.
            WiFi.setSleep(false);
            Serial.printf("[wifi] connected, ip=%s rssi=%d\n",
                          WiFi.localIP().toString().c_str(), WiFi.RSSI());
            return true;
        }
        delay(200);
    }
    Serial.printf("[wifi] join timed out, status=%d\n", WiFi.status());
    WiFi.disconnect();
    return false;
}

bool startSetupAccessPoint() {
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAPConfig(kApAddress, kApAddress, kApNetmask)) {
        Serial.println("[ap] softAPConfig failed");
        return false;
    }
    if (!WiFi.softAP(kApSsid, SOFTAP_PASSWORD)) {
        Serial.println("[ap] softAP failed");
        return false;
    }
    Serial.printf("[ap] \"%s\" up at %s\n", kApSsid,
                  WiFi.softAPIP().toString().c_str());
    return true;
}
