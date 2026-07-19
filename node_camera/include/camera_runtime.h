#ifndef CAMERA_RUNTIME_H
#define CAMERA_RUNTIME_H

#include <stdbool.h>

typedef struct {
    bool nvs_ready;
    bool config_provisioned;
    bool gateway_configured;
} camera_runtime_state_t;

bool camera_runtime_start(const camera_runtime_state_t *state);
void camera_runtime_update_config_state(bool config_provisioned,
                                        bool gateway_configured);

#endif
