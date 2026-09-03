#ifndef MESH_VENDOR_OPCODES_H
#define MESH_VENDOR_OPCODES_H

/*
 * Single registry for every BLE Mesh vendor opcode under CID 0x02E5.
 *
 * WHY THIS FILE EXISTS
 * --------------------
 * The numbers used to be spread across ble_mesh_handler.c, access_status_link.h and
 * the gateway's MeshVendorCodec.java, and two pairs drifted into collision:
 *
 *   0x04  ACCESS_STATUS  vs  RELAY_CTRL   -- both were registered in the node's
 *         vnd_op[] table with different min_len values, so the stack matched the
 *         first entry and applied the wrong length check to relay commands.
 *   0x05  KEYPAD_CMD     vs  FACE_CHALLENGE_REQUEST -- the node parsed every 0x05
 *         payload as a keypad command string, so a face-unlock challenge from the
 *         gateway was read as a command.
 *
 * ACCESS_STATUS moved to 0x0B and FACE_CHALLENGE_REQUEST to 0x0C. RELAY_CTRL and
 * KEYPAD_CMD kept their numbers because both sides already agreed on them.
 *
 * RULES
 * -----
 * - This list and MeshVendorCodec.java must stay identical. Change both together.
 * - New opcodes take the next free number at 0x0D or above. 0x01..0x0C are spent.
 * - test_mesh_opcodes.c fails the build if any two entries share a number.
 */

#define MESH_VND_CID 0x02E5

#ifndef ESP_BLE_MESH_MODEL_OP_3
#define ESP_BLE_MESH_MODEL_OP_3(b0, cid) ((((b0) << 16) | 0xC00000) | (cid))
#endif

/* Opcode base bytes. The wire opcode is ESP_BLE_MESH_MODEL_OP_3(b0, MESH_VND_CID). */
#define MESH_VND_OP_B0_SET_CONFIG              0x01 /* gateway -> node, sealed */
#define MESH_VND_OP_B0_STATUS                  0x02 /* node -> gateway */
#define MESH_VND_OP_B0_KEYPAD_ACT              0x03 /* node -> gateway */
#define MESH_VND_OP_B0_RELAY_CTRL              0x04 /* gateway -> node */
#define MESH_VND_OP_B0_KEYPAD_CMD              0x05 /* gateway -> node */
#define MESH_VND_OP_B0_FACE_CHALLENGE_RESPONSE 0x06 /* node -> gateway */
#define MESH_VND_OP_B0_FACE_ASSERTION          0x07 /* gateway -> node */
#define MESH_VND_OP_B0_FACE_ASSERTION_RESULT   0x08 /* node -> gateway */
#define MESH_VND_OP_B0_FACE_ENROLLMENT         0x09 /* bidirectional */
/* RESERVED, not implemented: no firmware handler is registered for 0x0A and the
 * gateway never emits it. Kept only so the number is not reused. Register a handler
 * on both nodes before sending it. */
#define MESH_VND_OP_B0_KEYPAD_ALT              0x0A /* reserved, unused */
#define MESH_VND_OP_B0_ACCESS_STATUS           0x0B /* node -> node, group 0xC001 */
#define MESH_VND_OP_B0_FACE_CHALLENGE_REQUEST  0x0C /* gateway -> node */

/* The number a future opcode must start from. Bump it when you claim one. */
#define MESH_VND_OP_B0_NEXT_FREE               0x0D

/*
 * The 3-octet vendor opcode packs b0 into the top byte alongside the fixed 0b11
 * marker: (b0 << 16) | 0xC00000. Any b0 >= 0x40 overlaps that marker and silently
 * aliases onto a *different* opcode instead of failing to build. Catch it here.
 */
#define MESH_VND_OP_B0_MAX 0x3F
_Static_assert(MESH_VND_OP_B0_NEXT_FREE <= MESH_VND_OP_B0_MAX + 1,
               "vendor opcode base byte must stay <= 0x3F or it aliases into the "
               "0xC00000 vendor-opcode marker bits");

/*
 * Payload of MESH_VND_OP_B0_STATUS when it answers a MESH_VND_OP_B0_SET_CONFIG.
 *
 * One byte. The node used to stay silent on every rejection, so a gateway that had
 * sent a malformed, stale or unauthenticated sealed blob could only sit out its own
 * timeout and report "no answer" -- indistinguishable from the node being out of
 * range. Each rejection now names its reason.
 *
 * These values are mirrored in MeshVendorCodec.java (SET_CONFIG_STATUS_*). Change
 * both together.
 */
#define MESH_VND_CFG_STATUS_OK              0x00 /* stored, node is about to reboot   */
#define MESH_VND_CFG_STATUS_BAD_VERSION     0x01 /* not the sealed marker, or too short */
#define MESH_VND_CFG_STATUS_NOT_PAIRING     0x02 /* no pairing window is open          */
#define MESH_VND_CFG_STATUS_DECRYPT_FAILED  0x03 /* key derivation or GCM tag mismatch */
#define MESH_VND_CFG_STATUS_BAD_CONTENT     0x04 /* decrypted, but fields are invalid  */
#define MESH_VND_CFG_STATUS_STORAGE_FAILED  0x05 /* NVS write failed                   */

#define MESH_VND_OP(b0) ESP_BLE_MESH_MODEL_OP_3((b0), MESH_VND_CID)

#endif /* MESH_VENDOR_OPCODES_H */
