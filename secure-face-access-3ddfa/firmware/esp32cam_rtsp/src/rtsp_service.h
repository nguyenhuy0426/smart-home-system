#pragma once

#include <Arduino.h>
#include <OV2640.h>

namespace rtsp {

// Starts listening on port 8554. The advertised URL is built from ip, so pass
// the station address the laptop was told about.
void begin(OV2640 &cam, const IPAddress &ip);

// Services the current client and paces frames. Call from loop().
void loop();

bool isRunning();

bool hasClient();

// rtsp://<ip>:8554/mjpeg/1 -- the exact string that goes into config.yaml.
String url();

}  // namespace rtsp
