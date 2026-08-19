#pragma once

#include <OV2640.h>

// Brings up the OV2640 at VGA 640x480, the resolution the laptop pipeline
// expects. Returns false if the sensor never answered, which on this board
// almost always means power or ribbon seating rather than software.
bool cameraBegin(OV2640 &cam);
