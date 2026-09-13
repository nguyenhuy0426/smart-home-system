#ifndef MESH_PROV_STATE_H
#define MESH_PROV_STATE_H

/*
 * Boot-time reconciliation of the two places a node records "I am
 * commissioned": the BLE Mesh stack's own provisioning record (NetKey, AppKey,
 * unicast address, kept in the mesh_core NVS namespace by the ESP-IDF stack)
 * and this application's config blob (SSID, auth_key, node id, kept in our own
 * namespace). They are written at different moments and cleared by different
 * code paths, so they can and do drift apart.
 *
 * Kept in a header of its own, next to mesh_address.h and for the same reason:
 * the rule is host-testable and both firmware trees apply the identical one.
 * See test_mesh_prov_state.c for the hardware capture that motivated it.
 */

#include <stdbool.h>

typedef enum {
    /* No stack record to act on. Fresh node, or one whose mesh record is
     * already gone: leave the stack alone and wait for a pairing trigger. */
    MESH_PROV_ACTION_IDLE = 0,
    /* Both layers agree the node is commissioned. Resume as provisioned. */
    MESH_PROV_ACTION_KEEP,
    /* The stack's record is stale or orphaned. Wipe it with
     * esp_ble_mesh_node_local_reset() so the node advertises the unprovisioned
     * beacon again and a fresh Static OOB pairing can assign new keys. */
    MESH_PROV_ACTION_RESET,
} mesh_prov_action_t;

/*
 * stack_provisioned  esp_ble_mesh_node_is_provisioned()
 * stack_addr_valid   mesh_addr_is_valid_unicast(primary element address)
 * app_config_present the application config blob loaded from our NVS namespace
 *
 * A stack record is only trustworthy when it carries a usable unicast address
 * AND the application still holds the config that pairing wrote alongside it.
 * Anything else is a leftover: keeping it makes the node undiscoverable (the
 * stack refuses to re-enable provisioning, answering -EALREADY) while also
 * keeping the NetKey/AppKey of a superseded pairing session alive.
 */
static inline mesh_prov_action_t mesh_prov_decide(bool stack_provisioned,
                                                  bool stack_addr_valid,
                                                  bool app_config_present)
{
    if (!stack_provisioned)
        return MESH_PROV_ACTION_IDLE;
    if (stack_addr_valid && app_config_present)
        return MESH_PROV_ACTION_KEEP;
    return MESH_PROV_ACTION_RESET;
}

#endif /* MESH_PROV_STATE_H */
