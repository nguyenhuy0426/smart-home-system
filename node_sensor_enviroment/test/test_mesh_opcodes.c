/*
 * Guards the BLE Mesh vendor opcode number space (mesh_vendor_opcodes.h).
 *
 * 0x04 was handed to both ACCESS_STATUS and RELAY_CTRL, and 0x05 to both KEYPAD_CMD
 * and FACE_CHALLENGE_REQUEST. Both pairs sat in the node's vnd_op[] table, so the
 * mesh stack matched whichever entry came first and applied the wrong min_len and
 * the wrong handler. These tests fail if any two opcodes collapse together again.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access_status_link.h"
#include "mesh_vendor_opcodes.h"

typedef struct {
    const char *name;
    unsigned base;
} opcode_entry_t;

static const opcode_entry_t k_registry[] = {
    {"SET_CONFIG",              MESH_VND_OP_B0_SET_CONFIG},
    {"STATUS",                  MESH_VND_OP_B0_STATUS},
    {"KEYPAD_ACT",              MESH_VND_OP_B0_KEYPAD_ACT},
    {"RELAY_CTRL",              MESH_VND_OP_B0_RELAY_CTRL},
    {"KEYPAD_CMD",              MESH_VND_OP_B0_KEYPAD_CMD},
    {"FACE_CHALLENGE_RESPONSE", MESH_VND_OP_B0_FACE_CHALLENGE_RESPONSE},
    {"FACE_ASSERTION",          MESH_VND_OP_B0_FACE_ASSERTION},
    {"FACE_ASSERTION_RESULT",   MESH_VND_OP_B0_FACE_ASSERTION_RESULT},
    {"FACE_ENROLLMENT",         MESH_VND_OP_B0_FACE_ENROLLMENT},
    {"KEYPAD_ALT",              MESH_VND_OP_B0_KEYPAD_ALT},
    {"ACCESS_STATUS",           MESH_VND_OP_B0_ACCESS_STATUS},
    {"FACE_CHALLENGE_REQUEST",  MESH_VND_OP_B0_FACE_CHALLENGE_REQUEST},
};

#define REGISTRY_LEN (sizeof(k_registry) / sizeof(k_registry[0]))

static void test_every_opcode_is_unique(void)
{
    for (size_t i = 0; i < REGISTRY_LEN; i++) {
        for (size_t j = i + 1; j < REGISTRY_LEN; j++) {
            if (k_registry[i].base == k_registry[j].base) {
                /* stderr, unbuffered: a buffered stdout line is lost when
                 * assert() aborts, which hides the pair that actually clashed. */
                fprintf(stderr, "opcode 0x%02X is claimed by both %s and %s\n",
                        k_registry[i].base, k_registry[i].name, k_registry[j].name);
                assert(0 && "duplicate vendor opcode");
            }
        }
    }
}

/* The two pairs that actually collided, named explicitly so the regression is
 * obvious in the failure output rather than buried in the loop above. */
static void test_previously_colliding_pairs_stay_apart(void)
{
    assert(MESH_VND_OP_B0_ACCESS_STATUS != MESH_VND_OP_B0_RELAY_CTRL);
    assert(MESH_VND_OP_B0_FACE_CHALLENGE_REQUEST != MESH_VND_OP_B0_KEYPAD_CMD);

    /* The full 3-octet wire opcodes must differ too, not just the base bytes. */
    assert(MESH_VND_OP(MESH_VND_OP_B0_ACCESS_STATUS)
           != MESH_VND_OP(MESH_VND_OP_B0_RELAY_CTRL));
    assert(MESH_VND_OP(MESH_VND_OP_B0_FACE_CHALLENGE_REQUEST)
           != MESH_VND_OP(MESH_VND_OP_B0_KEYPAD_CMD));
}

static void test_reassigned_opcodes_use_reserved_high_range(void)
{
    /* PROMPT_QR_WIFI_PROVISIONING.md PHASE 3: new opcodes start at 0x0B. */
    assert(MESH_VND_OP_B0_ACCESS_STATUS >= 0x0B);
    assert(MESH_VND_OP_B0_FACE_CHALLENGE_REQUEST >= 0x0B);
}

static void test_next_free_is_past_every_claimed_number(void)
{
    for (size_t i = 0; i < REGISTRY_LEN; i++) {
        assert(k_registry[i].base < MESH_VND_OP_B0_NEXT_FREE);
    }
}

/* access_status_link.h must resolve through the registry, not a stale literal. */
static void test_access_status_link_tracks_the_registry(void)
{
    assert(ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS
           == MESH_VND_OP(MESH_VND_OP_B0_ACCESS_STATUS));
    assert(ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_ACT
           == MESH_VND_OP(MESH_VND_OP_B0_KEYPAD_ACT));
    assert(ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS != MESH_VND_OP(0x04));
}

/* The gateway's MeshVendorCodec.java carries the same numbers. If either side is
 * edited alone the two stop agreeing and every message of that type is dropped. */
static void test_wire_opcode_encoding_matches_the_gateway(void)
{
    assert(MESH_VND_CID == 0x02E5);
    assert(MESH_VND_OP(MESH_VND_OP_B0_ACCESS_STATUS) == ((0x0Bu << 16) | 0xC00000u | 0x02E5u));
    assert(MESH_VND_OP(MESH_VND_OP_B0_FACE_CHALLENGE_REQUEST)
           == ((0x0Cu << 16) | 0xC00000u | 0x02E5u));
}

int main(void)
{
    test_every_opcode_is_unique();
    test_previously_colliding_pairs_stay_apart();
    test_reassigned_opcodes_use_reserved_high_range();
    test_next_free_is_past_every_claimed_number();
    test_access_status_link_tracks_the_registry();
    test_wire_opcode_encoding_matches_the_gateway();
    printf("mesh_opcode_tests: all passed (%zu opcodes checked)\n", REGISTRY_LEN);
    return 0;
}
