// Copy to secrets.h and fill in. secrets.h is gitignored and must never be
// committed.
//
// Leave DEFAULT_WIFI_SSID empty -- that is the normal case. The board then
// boots into SoftAP provisioning mode and waits for the laptop dashboard to
// hand it credentials, which is also the only way to keep the password out of
// firmware.bin: anything defined here is compiled in as plaintext and `strings`
// will find it. Fill them in only for a throwaway bench network.
#pragma once

#define DEFAULT_WIFI_SSID ""
#define DEFAULT_WIFI_PASSWORD ""

// Password for the board's own setup access point. WPA2 needs >= 8 chars.
#define SOFTAP_PASSWORD "esp32cam-setup"

// Required by POST /forget once the board is on the LAN. Generate your own:
//   head -c 24 /dev/urandom | base64 | tr -d '=+/' | cut -c1-24
// An empty token rejects every /forget over the station link, which locks the
// board to its current network until it is reflashed.
#define CONTROL_TOKEN "change-me-before-flashing"
