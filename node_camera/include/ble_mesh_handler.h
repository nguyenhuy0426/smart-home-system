#ifndef BLE_MESH_HANDLER_H
#define BLE_MESH_HANDLER_H

#include <stdbool.h>

bool ble_mesh_handler_init(void);
bool ble_mesh_handler_shutdown(bool release_memory);
bool ble_mesh_handler_release_unused_memory(void);
bool ble_mesh_handler_memory_released(void);
typedef bool (*ble_mesh_transition_callback_t)(void *context);
void ble_mesh_handler_set_transition_callback(
        ble_mesh_transition_callback_t callback, void *context);
bool ble_mesh_handler_request_committed_transition(void);
bool ble_mesh_handler_is_provisioned(void);
bool ble_mesh_handler_is_ready(void);
void ble_mesh_handler_get_state(bool *ready, bool *provisioned);

#endif /* BLE_MESH_HANDLER_H */
