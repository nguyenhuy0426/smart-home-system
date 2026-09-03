#ifndef ACCESS_STATUS_LINK_H
#define ACCESS_STATUS_LINK_H

/*
 * Node-to-node access status link over BLE Mesh Vendor Model.
 *
 * ARCHITECTURE
 * ------------
 * Transport: Bluetooth Mesh Vendor Model (CID 0x02E5, Model ID 0x0001)
 * Group Address: 0xC001
 * Opcode: ESP_BLE_MESH_MODEL_OP_3(0x0B, 0x02E5)
 *   (was 0x04, which collided with RELAY_CTRL -- see mesh_vendor_opcodes.h)
 *
 * The RFID/Access node publishes status snapshots to group 0xC001.
 * The Sensor node subscribes to group 0xC001 and receives vendor model messages.
 *
 * UNSEGMENTED PAYLOAD FORMAT (8 bytes)
 * -------------------------------------
 * In BLE Mesh Access Layer, a 3-octet Vendor Opcode + 8-octet payload + 4-octet MIC
 * = 15 octets exactly, fitting within a single unsegmented BLE Mesh Lower Transport PDU.
 * This guarantees instantaneous, non-fragmented transmission with 0 SAR overhead.
 *
 *   +0  magic (ACCESS_STATUS_LINK_MAGIC = 0xA5)
 *   +1  seq (bits 0..3) | (flags & 0x0F) << 4
 *   +2  rfid_state (bits 0..1) | (fpr_state << 2) | (kpad_state << 4)
 *   +3  keypad digit COUNT currently entered (0..12, never raw digits)
 *   +4  last event kind     (access_status_event_kind_t)
 *   +5  last event result   (access_status_result_t)
 *   +6  uptime seconds, saturating at 255 (never wrapping)
 *   +7  CRC-8 over bytes +0..+6, poly 0x07, init 0x00
 *
 * PRIVACY: byte +3 carries only how many digits are currently buffered. Digit
 * values are never transmitted, never logged, and never rendered remotely.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ACCESS_STATUS_LINK_COMPANY_ID   0x02E5
#define ACCESS_STATUS_LINK_GROUP_ADDR   0xC001
#define ACCESS_STATUS_LINK_MAGIC        0xA5
#define ACCESS_STATUS_LINK_VERSION      2

#define ACCESS_STATUS_LINK_PAYLOAD_LEN  8

/* Byte +6 is a single octet. Uptime saturates here instead of wrapping every
 * 256 s, so a long-running node is never rendered as freshly booted. */
#define ACCESS_STATUS_LINK_UPTIME_MAX_S 255U

/* Opcode numbers live in one registry so they cannot drift apart again. */
#include "mesh_vendor_opcodes.h"

#define ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS  MESH_VND_OP(MESH_VND_OP_B0_ACCESS_STATUS)
#define ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_ACT     MESH_VND_OP(MESH_VND_OP_B0_KEYPAD_ACT)

typedef enum {
    ACCESS_STATUS_MODULE_OFFLINE = 0,
    ACCESS_STATUS_MODULE_READY = 1,
    ACCESS_STATUS_MODULE_ACTIVE = 2,
    ACCESS_STATUS_MODULE_ERROR = 3,
} access_status_module_state_t;

typedef enum {
    ACCESS_STATUS_EVENT_NONE = 0,
    ACCESS_STATUS_EVENT_RFID = 1,
    ACCESS_STATUS_EVENT_FINGERPRINT = 2,
    ACCESS_STATUS_EVENT_KEYPAD = 3,
    ACCESS_STATUS_EVENT_ENROLL = 4,
} access_status_event_kind_t;

typedef enum {
    ACCESS_STATUS_RESULT_NONE = 0,
    ACCESS_STATUS_RESULT_GRANTED = 1,
    ACCESS_STATUS_RESULT_DENIED = 2,
    ACCESS_STATUS_RESULT_SENSOR_ERROR = 3,
    ACCESS_STATUS_RESULT_ENROLLED = 4,
    ACCESS_STATUS_RESULT_ALREADY_ENROLLED = 5,
    ACCESS_STATUS_RESULT_LOCKED = 6,
} access_status_result_t;

#define ACCESS_STATUS_FLAG_WIFI         0x01
#define ACCESS_STATUS_FLAG_PROVISIONED  0x02
#define ACCESS_STATUS_FLAG_ENROLL_OPEN  0x04
#define ACCESS_STATUS_FLAG_BLE_READY    0x08

typedef struct {
    uint8_t sequence;
    uint8_t rfid_state;
    uint8_t fingerprint_state;
    uint8_t keypad_state;
    uint8_t keypad_digits;
    uint8_t last_event_kind;
    uint8_t last_event_result;
    uint16_t uptime_s;
    uint8_t flags;
} access_status_snapshot_t;

/* CRC-8/ATM (poly 0x07, init 0x00, no reflection, no final XOR). */
static inline uint8_t access_status_link_crc8(const uint8_t *data, size_t length)
{
    uint8_t crc = 0x00;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

/* Encodes snapshot into 8-byte unsegmented payload. Returns 8 or 0 on error. */
static inline size_t access_status_link_encode_payload(const access_status_snapshot_t *snapshot,
                                                       uint8_t *out,
                                                       size_t out_size)
{
    if (snapshot == NULL || out == NULL || out_size < ACCESS_STATUS_LINK_PAYLOAD_LEN) {
        return 0;
    }
    out[0] = ACCESS_STATUS_LINK_MAGIC;
    out[1] = (uint8_t)((snapshot->sequence & 0x0F) | ((snapshot->flags & 0x0F) << 4));
    out[2] = (uint8_t)((snapshot->rfid_state & 0x03) |
                       ((snapshot->fingerprint_state & 0x03) << 2) |
                       ((snapshot->keypad_state & 0x03) << 4));
    out[3] = snapshot->keypad_digits;
    out[4] = snapshot->last_event_kind;
    out[5] = snapshot->last_event_result;
    out[6] = snapshot->uptime_s > ACCESS_STATUS_LINK_UPTIME_MAX_S
            ? (uint8_t)ACCESS_STATUS_LINK_UPTIME_MAX_S
            : (uint8_t)snapshot->uptime_s;
    out[7] = access_status_link_crc8(out, ACCESS_STATUS_LINK_PAYLOAD_LEN - 1);
    return ACCESS_STATUS_LINK_PAYLOAD_LEN;
}

/* Decodes 8-byte payload into snapshot. Returns true on success. */
static inline bool access_status_link_decode_payload(const uint8_t *data,
                                                     size_t length,
                                                     access_status_snapshot_t *out)
{
    if (data == NULL || out == NULL || length < ACCESS_STATUS_LINK_PAYLOAD_LEN) {
        return false;
    }
    if (data[0] != ACCESS_STATUS_LINK_MAGIC) {
        return false;
    }
    if (data[7] != access_status_link_crc8(data, ACCESS_STATUS_LINK_PAYLOAD_LEN - 1)) {
        return false;
    }
    out->sequence = (uint8_t)(data[1] & 0x0F);
    out->flags = (uint8_t)((data[1] >> 4) & 0x0F);
    out->rfid_state = (uint8_t)(data[2] & 0x03);
    out->fingerprint_state = (uint8_t)((data[2] >> 2) & 0x03);
    out->keypad_state = (uint8_t)((data[2] >> 4) & 0x03);
    out->keypad_digits = data[3];
    out->last_event_kind = data[4];
    out->last_event_result = data[5];
    out->uptime_s = data[6];
    return true;
}

#endif /* ACCESS_STATUS_LINK_H */
