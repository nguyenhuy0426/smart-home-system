#pragma once

#include <Arduino.h>

// WiFi credentials for the router the board should join. The password is only
// ever held in RAM and NVS; it is never logged and never reported back over
// HTTP.
struct WifiCredentials {
    String ssid;
    String password;

    bool isUsable() const { return ssid.length() > 0; }
};

// Reads the credentials stored by a previous successful provisioning. On a
// board that has never been provisioned it falls back to the build-time
// defaults from secrets.h, so one flashed for a known network comes up without
// a provisioning round trip. After clearCredentials() that fallback is off:
// the board stays in provisioning mode until it is given a network again.
WifiCredentials loadCredentials();

void saveCredentials(const WifiCredentials &credentials);

// Wipes the stored network and suppresses the build-time fallback, so the board
// really does come back up with nowhere to go but the setup AP.
void clearCredentials();

// Joins the network and waits up to timeoutMs for an IP. Leaves the radio in
// whatever mode the caller selected, so it works for both the plain STA boot
// path and the AP+STA path used while provisioning.
bool joinNetwork(const WifiCredentials &credentials, uint32_t timeoutMs);

// Brings up the setup access point the laptop connects to in order to hand
// over credentials. Returns false if the AP could not start at all.
bool startSetupAccessPoint();

// SSID of the setup access point, so the README, the laptop client, and the
// serial log all quote the same name.
const char *setupAccessPointSsid();
