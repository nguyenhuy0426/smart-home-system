#ifndef PROV_SEAL_H
#define PROV_SEAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROV_SEAL_VERSION 0x02
#define PROV_SEAL_KEY_LEN 32
#define PROV_SEAL_NONCE_LEN 12
#define PROV_SEAL_TAG_LEN 16
#define PROV_SEAL_OOB_LEN 16
#define PROV_SEAL_UUID_LEN 16
#define PROV_SEAL_OVERHEAD (1 + PROV_SEAL_NONCE_LEN + PROV_SEAL_TAG_LEN) /* 29 bytes */

#define PROV_SEAL_HKDF_INFO "smarthome-wifi-seal-v1"

/**
 * Derive 32-byte AES-256-GCM seal key from OOB secret using HKDF-SHA256 (RFC 5869).
 *
 * K_seal = HKDF-SHA256(IKM = oob, salt = node_uuid, info = "smarthome-wifi-seal-v1", L = 32)
 *
 * @param oob 16-byte raw OOB secret from QR code
 * @param oob_len Must be 16
 * @param node_uuid 16-byte BLE Mesh device UUID
 * @param uuid_len Must be 16
 * @param out_key Destination buffer for 32-byte derived key
 * @param key_len Must be at least 32
 * @return true on success, false on invalid parameter or crypto error
 */
bool prov_seal_derive_key(const uint8_t *oob, size_t oob_len,
                          const uint8_t *node_uuid, size_t uuid_len,
                          uint8_t *out_key, size_t key_len);

/**
 * Encrypt and authenticate plaintext payload into sealed format:
 * [1B version=0x02] [12B nonce] [ciphertext] [16B tag]
 *
 * @param key 32-byte AES-256 seal key
 * @param nonce 12-byte initialization vector (must be unique per message)
 * @param aad Additional authenticated data (e.g. node_uuid || session_id)
 * @param aad_len Length of AAD in bytes
 * @param plaintext Plaintext buffer to seal
 * @param plaintext_len Length of plaintext in bytes
 * @param out_sealed Destination buffer (must be at least plaintext_len + 29 bytes)
 * @param out_sealed_size Capacity of destination buffer
 * @param out_len Pointer to receive total sealed length
 * @return true on success, false on invalid parameter or crypto error
 */
bool prov_seal_create(const uint8_t *key,
                      const uint8_t *nonce,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t *plaintext, size_t plaintext_len,
                      uint8_t *out_sealed, size_t out_sealed_size,
                      size_t *out_len);

/**
 * Authenticate and decrypt sealed payload.
 *
 * Checks version byte == 0x02, extracts nonce and tag, verifies GCM authentication tag.
 * If authentication fails, output buffer is zeroized.
 *
 * @param key 32-byte AES-256 seal key
 * @param aad Additional authenticated data matching the seal operation
 * @param aad_len Length of AAD in bytes
 * @param sealed Sealed packet buffer [0x02][nonce 12B][ciphertext][tag 16B]
 * @param sealed_len Total length of sealed packet
 * @param out_plaintext Destination buffer for decrypted plaintext
 * @param out_size Capacity of destination buffer
 * @param out_len Pointer to receive decrypted plaintext length
 * @return true on valid payload and successful tag verification, false otherwise
 */
bool prov_seal_open(const uint8_t *key,
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *sealed, size_t sealed_len,
                    uint8_t *out_plaintext, size_t out_size,
                    size_t *out_len);

/**
 * Zeroize memory buffer securely (prevent compiler optimization removal).
 */
void prov_seal_zeroize(void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* PROV_SEAL_H */
