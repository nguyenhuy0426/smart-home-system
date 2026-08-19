#pragma once

#include <Arduino.h>

namespace http_api {

// Starts the control server on port 80. It stays up in both provisioning mode
// and normal streaming mode: the laptop uses it first to hand over WiFi
// credentials and afterwards to check health or make the board forget them.
//
// Pass allowProvisioning=true only while the setup AP is the interface. That
// link is WPA2 and exists solely for setup, so an unauthenticated POST
// /provision on it is fine. On the LAN it is not: anyone there could move the
// camera onto their own access point, or knock it off the network by naming
// one that does not exist. Once on the station link the server answers /status
// to anyone and gates /forget behind CONTROL_TOKEN.
void begin(bool allowProvisioning);

void loop();

// True exactly once, after a provisioning request has joined the router and
// the reply has had time to reach the laptop over the setup AP. The caller
// uses it as the cue to shut the AP down and start streaming.
bool consumeStationHandoff();

}  // namespace http_api
