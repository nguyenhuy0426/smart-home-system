#ifndef BLE_MESH_HANDLER_H
#define BLE_MESH_HANDLER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool ble_mesh_handler_init(bool app_config_present);
bool ble_mesh_handler_is_provisioned(void);
bool ble_mesh_handler_is_ready(void);
bool ble_mesh_handler_publish_access_status(const uint8_t *payload, size_t length);

#endif /* BLE_MESH_HANDLER_H */
