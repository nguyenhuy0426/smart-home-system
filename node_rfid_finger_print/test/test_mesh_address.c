/*
 * Guards mesh unicast address validation (mesh_address.h).
 *
 * Observed on real hardware: the access node came up logging
 *   "Node provisioning complete. Address: 0x0000"
 * and then published access status once a second with err=ESP_OK, while the
 * sensor node logged "Invalid source address 0x0000" and never left
 * access_stale=1. 0x0000 is the Mesh "unassigned" address, so every frame the
 * node emitted was dropped by every peer -- a node that looks healthy from its
 * own logs but is entirely mute on the network.
 *
 * The handler used to store s_is_provisioned = true straight from the event
 * without ever looking at the address. These tests pin the address rule down.
 */
#include <assert.h>
#include <stdio.h>

#include "mesh_address.h"

static void test_unassigned_address_is_not_a_valid_unicast(void)
{
    /* The exact value the access node reported on hardware. */
    assert(!mesh_addr_is_valid_unicast(0x0000));
}

static void test_unicast_range_boundaries(void)
{
    /* Mesh Profile 1.0.1 section 3.4.2: unicast is 0x0001..0x7FFF. */
    assert(mesh_addr_is_valid_unicast(0x0001));
    assert(mesh_addr_is_valid_unicast(0x0003)); /* the sensor node's address */
    assert(mesh_addr_is_valid_unicast(0x7FFF));
    assert(!mesh_addr_is_valid_unicast(0x8000)); /* first virtual address */
}

static void test_group_and_broadcast_addresses_are_not_unicast(void)
{
    assert(!mesh_addr_is_valid_unicast(0xC001)); /* the access-status group */
    assert(!mesh_addr_is_valid_unicast(0xFFFF)); /* all-nodes broadcast */
    assert(!mesh_addr_is_valid_unicast(0xC000));
}

int main(void)
{
    test_unassigned_address_is_not_a_valid_unicast();
    test_unicast_range_boundaries();
    test_group_and_broadcast_addresses_are_not_unicast();
    printf("mesh_address_tests: all passed\n");
    return 0;
}
