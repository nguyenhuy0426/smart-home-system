#ifndef BLE_MESH_HANDLER_H
#define BLE_MESH_HANDLER_H

#include <stdbool.h>

void ble_mesh_handler_init(bool app_config_present);
bool ble_mesh_handler_is_provisioned(void);
bool ble_mesh_handler_is_ready(void);
void ble_mesh_handler_rpl_reset(void);

#endif /* BLE_MESH_HANDLER_H */
