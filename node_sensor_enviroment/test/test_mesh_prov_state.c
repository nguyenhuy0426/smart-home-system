/*
 * Guards the boot-time reconciliation between the BLE Mesh stack's own
 * provisioning record and this node's application config (mesh_prov_state.h).
 *
 * Observed on real hardware (environment node, 2026-08-24 serial capture):
 *   I NODE_SENSOR_MAIN: NVS unprovisioned; secure QR pairing starts once BLE Mesh is up
 *   I BLE_MESH_HANDLER: Node already provisioned in BLE Mesh
 *   I BLE_MESH_HANDLER: Node provisioning complete. Address: 0x0003
 *   I BLE_MESH_HANDLER: provisioning enable complete error=-120 ready=1
 *   I PAIRING_FSM: Pairing started for NODE-ENV-01 (120s window)
 *
 * The two layers disagreed. The application had no Wi-Fi/auth config, so it
 * opened a pairing window and rendered the QR, but the mesh stack still held a
 * provisioning record from an earlier session and therefore never advertised
 * the unprovisioned beacon. esp_ble_mesh_node_prov_enable() answered -EALREADY.
 * The node looked ready to pair and was in fact impossible to pair: the gateway
 * had nothing to discover.
 *
 * Wiping the stale record is also the security-correct action. The leftover
 * record carries the NetKey/AppKey from a provisioning run that used the OOB
 * secret which has since been rotated, so resuming it would keep a compromised
 * key alive. Re-provisioning derives everything fresh from a new Static OOB.
 *
 * The handler previously reset only when the stored address was not a valid
 * unicast, which caught the 0x0000 case and missed this one.
 */
#include <assert.h>
#include <stdio.h>

#include "mesh_prov_state.h"

static void test_fresh_node_waits_for_pairing(void)
{
    /* Nothing stored anywhere: the normal first boot. */
    assert(mesh_prov_decide(false, false, false) == MESH_PROV_ACTION_IDLE);
}

static void test_unassigned_address_is_reset(void)
{
    /* The 0x0000 regression mesh_address.h was introduced for. */
    assert(mesh_prov_decide(true, false, false) == MESH_PROV_ACTION_RESET);
    assert(mesh_prov_decide(true, false, true) == MESH_PROV_ACTION_RESET);
}

static void test_orphaned_stack_record_without_app_config_is_reset(void)
{
    /* The hardware finding above: stack holds a valid 0x0003, app config gone. */
    assert(mesh_prov_decide(true, true, false) == MESH_PROV_ACTION_RESET);
}

static void test_both_layers_agreeing_is_kept(void)
{
    /* A genuinely commissioned node must survive a reboot untouched. */
    assert(mesh_prov_decide(true, true, true) == MESH_PROV_ACTION_KEEP);
}

static void test_app_config_without_stack_record_stays_idle(void)
{
    /* Mirror image: config survived, mesh record did not. There is no stack
     * record to wipe, so the only honest action is to wait rather than to
     * pretend the node is on the mesh. */
    assert(mesh_prov_decide(false, false, true) == MESH_PROV_ACTION_IDLE);
    assert(mesh_prov_decide(false, true, true) == MESH_PROV_ACTION_IDLE);
}

int main(void)
{
    test_fresh_node_waits_for_pairing();
    test_unassigned_address_is_reset();
    test_orphaned_stack_record_without_app_config_is_reset();
    test_both_layers_agreeing_is_kept();
    test_app_config_without_stack_record_stays_idle();
    printf("mesh_prov_state_tests: all passed\n");
    return 0;
}
