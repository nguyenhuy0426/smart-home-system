#ifndef MESH_ADDRESS_H
#define MESH_ADDRESS_H

/*
 * BLE Mesh address classification.
 *
 * Kept here rather than inline in the mesh handler so the rule is host-testable
 * and so both firmware trees apply the same one. See test_mesh_address.c for the
 * hardware failure that motivated it: a node provisioned at address 0x0000
 * reported success and published happily, but 0x0000 is the "unassigned"
 * address, so every peer rejected its frames as an invalid source.
 *
 * Mesh Profile 1.0.1 section 3.4.2:
 *   0x0000          unassigned
 *   0x0001..0x7FFF  unicast
 *   0x8000..0xBFFF  virtual
 *   0xC000..0xFFFF  group (0xFFFF = all-nodes broadcast)
 */

#include <stdbool.h>
#include <stdint.h>

#define MESH_ADDR_UNASSIGNED       0x0000
#define MESH_ADDR_UNICAST_FIRST    0x0001
#define MESH_ADDR_UNICAST_LAST     0x7FFF

/* True only for an address this node may legitimately use as its own source. */
static inline bool mesh_addr_is_valid_unicast(uint16_t addr)
{
    return addr >= MESH_ADDR_UNICAST_FIRST && addr <= MESH_ADDR_UNICAST_LAST;
}

#endif /* MESH_ADDRESS_H */
