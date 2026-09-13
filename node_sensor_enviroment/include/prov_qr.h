#ifndef PROV_QR_H
#define PROV_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROV_QR_OOB_LEN 16
#define PROV_QR_BASE32_LEN 26
#define PROV_QR_MAX_NODEID_LEN 16
/*
 * Longest string prov_qr_format() can build, and therefore the longest one
 * prov_qr_parse() must accept:
 *   "SH1:" (4) + type (3) + ":" (1) + node id (PROV_QR_MAX_NODEID_LEN)
 *   + ":" (1) + Base32 OOB (PROV_QR_BASE32_LEN) = 51
 * Keep this derived, never a literal. It was hardcoded to 49, two short of
 * what PROV_QR_MAX_NODEID_LEN promises, so a 15- or 16-character node id
 * passed is_valid_node_id() and was then rejected by the length guard in
 * prov_qr_format(). The pairing FSM got a bare false, logged nothing about
 * the length, and simply never displayed a QR -- unpairable node, no clue
 * why. The shipped ids ("NODE-ACCESS-01", "NODE-ENV-01") sat one character
 * under the cliff, so nothing ever tripped it.
 */
#define PROV_QR_MAX_LEN (4 + 3 + 1 + PROV_QR_MAX_NODEID_LEN + 1 + PROV_QR_BASE32_LEN)

typedef enum {
    PROV_NODE_TYPE_ACCESS = 0,
    PROV_NODE_TYPE_ENV = 1,
    PROV_NODE_TYPE_UNKNOWN = 255
} prov_node_type_t;

/**
 * Encode 16-byte raw OOB binary into 26-character RFC 4648 Base32 string (without padding).
 *
 * @param oob 16 bytes of random binary data
 * @param oob_len Must be PROV_QR_OOB_LEN (16)
 * @param out_base32 Destination buffer of at least 27 bytes (26 chars + null terminator)
 * @param out_size Size of destination buffer (>= 27)
 * @return true on success, false on invalid parameter
 */
bool prov_qr_base32_encode(const uint8_t *oob, size_t oob_len, char *out_base32, size_t out_size);

/**
 * Decode 26-character RFC 4648 Base32 string (uppercase, no padding) back into 16 bytes.
 *
 * @param base32 Input Base32 string (exactly 26 valid Base32 characters)
 * @param out_oob Destination buffer of at least 16 bytes
 * @param out_size Size of destination buffer (>= 16)
 * @return true on success, false on invalid character or length
 */
bool prov_qr_base32_decode(const char *base32, uint8_t *out_oob, size_t out_size);

/**
 * Format complete QR string: "SH1:<TYPE>:<NODEID>:<BASE32_OOB>"
 * Format strictly adheres to QR alphanumeric mode and total length <= 49.
 *
 * @param type PROV_NODE_TYPE_ACCESS ("ACC") or PROV_NODE_TYPE_ENV ("ENV")
 * @param node_id Uppercase alphanumeric node identifier (e.g. "NODE-ACCESS-01")
 * @param oob 16-byte random binary secret
 * @param oob_len Length of oob (must be 16)
 * @param out_qr Destination buffer
 * @param out_size Size of destination buffer (>= 50 bytes)
 * @return true on success, false if invalid parameters or output exceeds 49 chars
 */
bool prov_qr_format(prov_node_type_t type, const char *node_id,
                    const uint8_t *oob, size_t oob_len,
                    char *out_qr, size_t out_size);

/**
 * Parse complete QR string into components.
 *
 * @param qr Input QR string
 * @param out_type Pointer to store node type
 * @param out_node_id Destination buffer for node ID (at least PROV_QR_MAX_NODEID_LEN + 1)
 * @param node_id_size Size of node ID buffer
 * @param out_oob Destination buffer for 16-byte decoded OOB secret
 * @param oob_size Size of OOB buffer (>= 16)
 * @return true if valid SH1 QR format, false otherwise
 */
bool prov_qr_parse(const char *qr, prov_node_type_t *out_type,
                   char *out_node_id, size_t node_id_size,
                   uint8_t *out_oob, size_t oob_size);

#ifdef __cplusplus
}
#endif

#endif /* PROV_QR_H */
