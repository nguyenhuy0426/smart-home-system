#ifndef BLE_MESH_HANDLER_H
#define BLE_MESH_HANDLER_H

#include <stdbool.h>

bool ble_mesh_handler_init(void);
bool ble_mesh_handler_is_provisioned(void);
bool ble_mesh_handler_is_ready(void);

#endif /* BLE_MESH_HANDLER_H */
