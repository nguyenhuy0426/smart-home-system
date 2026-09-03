#include "prov_seal.h"
#include <string.h>

#ifdef ESP_PLATFORM
#include "mbedtls/md.h"
#include "mbedtls/gcm.h"
#include "mbedtls/platform_util.h"

void prov_seal_zeroize(void *buf, size_t len)
{
    if (buf != NULL && len > 0) {
        mbedtls_platform_zeroize(buf, len);
    }
}

bool prov_seal_derive_key(const uint8_t *oob, size_t oob_len,
                          const uint8_t *node_uuid, size_t uuid_len,
                          uint8_t *out_key, size_t key_len)
{
    if (oob == NULL || oob_len != PROV_SEAL_OOB_LEN ||
        node_uuid == NULL || uuid_len != PROV_SEAL_UUID_LEN ||
        out_key == NULL || key_len < PROV_SEAL_KEY_LEN) {
        return false;
    }

    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (md == NULL) {
        return false;
    }

    /* RFC 5869 HKDF-Extract: PRK = HMAC-SHA256(Key = salt (uuid), Data = IKM (oob)) */
    uint8_t prk[32];
    int ret = mbedtls_md_hmac(md, node_uuid, uuid_len, oob, oob_len, prk);
    if (ret != 0) {
        mbedtls_platform_zeroize(prk, sizeof(prk));
        return false;
    }

    /* RFC 5869 HKDF-Expand (L=32): T(1) = HMAC-SHA256(Key = PRK, Data = info || 0x01) */
    const char *info = PROV_SEAL_HKDF_INFO;
    size_t info_len = strlen(info);
    uint8_t expand_input[64];
    if (info_len + 1 > sizeof(expand_input)) {
        mbedtls_platform_zeroize(prk, sizeof(prk));
        return false;
    }
    memcpy(expand_input, info, info_len);
    expand_input[info_len] = 0x01;

    ret = mbedtls_md_hmac(md, prk, sizeof(prk), expand_input, info_len + 1, out_key);
    mbedtls_platform_zeroize(prk, sizeof(prk));
    mbedtls_platform_zeroize(expand_input, sizeof(expand_input));

    return ret == 0;
}


bool prov_seal_create(const uint8_t *key,
                      const uint8_t *nonce,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t *plaintext, size_t plaintext_len,
                      uint8_t *out_sealed, size_t out_sealed_size,
                      size_t *out_len)
{
    if (key == NULL || nonce == NULL || plaintext == NULL ||
        out_sealed == NULL || out_len == NULL) {
        return false;
    }

    size_t total_len = PROV_SEAL_OVERHEAD + plaintext_len;
    if (out_sealed_size < total_len) {
        return false;
    }

    out_sealed[0] = PROV_SEAL_VERSION;
    memcpy(out_sealed + 1, nonce, PROV_SEAL_NONCE_LEN);

    uint8_t *ciphertext = out_sealed + 1 + PROV_SEAL_NONCE_LEN;
    uint8_t *tag = ciphertext + plaintext_len;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);

    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (ret != 0) {
        mbedtls_gcm_free(&gcm);
        return false;
    }

    ret = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT,
                                    plaintext_len,
                                    nonce, PROV_SEAL_NONCE_LEN,
                                    aad, aad_len,
                                    plaintext, ciphertext,
                                    PROV_SEAL_TAG_LEN, tag);
    mbedtls_gcm_free(&gcm);

    if (ret != 0) {
        prov_seal_zeroize(out_sealed, out_sealed_size);
        return false;
    }

    *out_len = total_len;
    return true;
}

bool prov_seal_open(const uint8_t *key,
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *sealed, size_t sealed_len,
                    uint8_t *out_plaintext, size_t out_size,
                    size_t *out_len)
{
    if (key == NULL || sealed == NULL || out_plaintext == NULL || out_len == NULL) {
        return false;
    }

    if (sealed_len < PROV_SEAL_OVERHEAD) {
        return false;
    }

    if (sealed[0] != PROV_SEAL_VERSION) {
        return false;
    }

    size_t ciphertext_len = sealed_len - PROV_SEAL_OVERHEAD;
    if (out_size < ciphertext_len) {
        return false;
    }

    const uint8_t *nonce = sealed + 1;
    const uint8_t *ciphertext = sealed + 1 + PROV_SEAL_NONCE_LEN;
    const uint8_t *tag = ciphertext + ciphertext_len;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);

    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (ret != 0) {
        mbedtls_gcm_free(&gcm);
        return false;
    }

    ret = mbedtls_gcm_auth_decrypt(&gcm,
                                   ciphertext_len,
                                   nonce, PROV_SEAL_NONCE_LEN,
                                   aad, aad_len,
                                   tag, PROV_SEAL_TAG_LEN,
                                   ciphertext, out_plaintext);
    mbedtls_gcm_free(&gcm);

    if (ret != 0) {
        prov_seal_zeroize(out_plaintext, out_size);
        return false;
    }

    *out_len = ciphertext_len;
    return true;
}

#else /* Host build with OpenSSL */

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

void prov_seal_zeroize(void *buf, size_t len)
{
    if (buf != NULL && len > 0) {
        OPENSSL_cleanse(buf, len);
    }
}

bool prov_seal_derive_key(const uint8_t *oob, size_t oob_len,
                          const uint8_t *node_uuid, size_t uuid_len,
                          uint8_t *out_key, size_t key_len)
{
    if (oob == NULL || oob_len != PROV_SEAL_OOB_LEN ||
        node_uuid == NULL || uuid_len != PROV_SEAL_UUID_LEN ||
        out_key == NULL || key_len < PROV_SEAL_KEY_LEN) {
        return false;
    }

    /* RFC 5869 HKDF-SHA256:
     * Step 1: PRK = HMAC-SHA256(salt = node_uuid, IKM = oob)
     */
    uint8_t prk[32];
    unsigned int prk_len = 0;
    if (HMAC(EVP_sha256(), node_uuid, (int)uuid_len, oob, (int)oob_len, prk, &prk_len) == NULL || prk_len != 32) {
        prov_seal_zeroize(prk, sizeof(prk));
        return false;
    }

    /* Step 2: HKDF-Expand with L = 32:
     * T(1) = HMAC-SHA256(PRK, info || 0x01)
     */
    const char *info = PROV_SEAL_HKDF_INFO;
    size_t info_len = strlen(info);
    uint8_t info_with_counter[64];
    if (info_len + 1 > sizeof(info_with_counter)) {
        prov_seal_zeroize(prk, sizeof(prk));
        return false;
    }

    memcpy(info_with_counter, info, info_len);
    info_with_counter[info_len] = 0x01;

    unsigned int okm_len = 0;
    if (HMAC(EVP_sha256(), prk, (int)prk_len, info_with_counter, (int)(info_len + 1), out_key, &okm_len) == NULL || okm_len != PROV_SEAL_KEY_LEN) {
        prov_seal_zeroize(prk, sizeof(prk));
        prov_seal_zeroize(out_key, key_len);
        return false;
    }

    prov_seal_zeroize(prk, sizeof(prk));
    prov_seal_zeroize(info_with_counter, sizeof(info_with_counter));
    return true;
}

bool prov_seal_create(const uint8_t *key,
                      const uint8_t *nonce,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t *plaintext, size_t plaintext_len,
                      uint8_t *out_sealed, size_t out_sealed_size,
                      size_t *out_len)
{
    if (key == NULL || nonce == NULL || plaintext == NULL ||
        out_sealed == NULL || out_len == NULL) {
        return false;
    }

    size_t total_len = PROV_SEAL_OVERHEAD + plaintext_len;
    if (out_sealed_size < total_len) {
        return false;
    }

    out_sealed[0] = PROV_SEAL_VERSION;
    memcpy(out_sealed + 1, nonce, PROV_SEAL_NONCE_LEN);

    uint8_t *ciphertext = out_sealed + 1 + PROV_SEAL_NONCE_LEN;
    uint8_t *tag = ciphertext + plaintext_len;

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (ctx == NULL) {
        return false;
    }

    int len = 0;
    bool ok = false;

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, PROV_SEAL_NONCE_LEN, NULL) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, nonce) == 1) {

        if (aad != NULL && aad_len > 0) {
            if (EVP_EncryptUpdate(ctx, NULL, &len, aad, (int)aad_len) != 1) {
                goto cleanup;
            }
        }

        if (plaintext_len > 0) {
            if (EVP_EncryptUpdate(ctx, ciphertext, &len, plaintext, (int)plaintext_len) != 1) {
                goto cleanup;
            }
        }

        if (EVP_EncryptFinal_ex(ctx, ciphertext + len, &len) == 1 &&
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, PROV_SEAL_TAG_LEN, tag) == 1) {
            *out_len = total_len;
            ok = true;
        }
    }

cleanup:
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) {
        prov_seal_zeroize(out_sealed, out_sealed_size);
    }
    return ok;
}

bool prov_seal_open(const uint8_t *key,
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *sealed, size_t sealed_len,
                    uint8_t *out_plaintext, size_t out_size,
                    size_t *out_len)
{
    if (key == NULL || sealed == NULL || out_plaintext == NULL || out_len == NULL) {
        return false;
    }

    if (sealed_len < PROV_SEAL_OVERHEAD) {
        return false;
    }

    if (sealed[0] != PROV_SEAL_VERSION) {
        return false;
    }

    size_t ciphertext_len = sealed_len - PROV_SEAL_OVERHEAD;
    if (out_size < ciphertext_len) {
        return false;
    }

    const uint8_t *nonce = sealed + 1;
    const uint8_t *ciphertext = sealed + 1 + PROV_SEAL_NONCE_LEN;
    const uint8_t *tag = ciphertext + ciphertext_len;

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (ctx == NULL) {
        return false;
    }

    int len = 0;
    bool ok = false;

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, PROV_SEAL_NONCE_LEN, NULL) == 1 &&
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, nonce) == 1) {

        if (aad != NULL && aad_len > 0) {
            if (EVP_DecryptUpdate(ctx, NULL, &len, aad, (int)aad_len) != 1) {
                goto cleanup;
            }
        }

        if (ciphertext_len > 0) {
            if (EVP_DecryptUpdate(ctx, out_plaintext, &len, ciphertext, (int)ciphertext_len) != 1) {
                goto cleanup;
            }
        }

        /* Set expected tag */
        if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, PROV_SEAL_TAG_LEN, (void *)tag) == 1) {
            /* EVP_DecryptFinal_ex return 1 on tag match, <= 0 on tag mismatch */
            if (EVP_DecryptFinal_ex(ctx, out_plaintext + len, &len) > 0) {
                *out_len = ciphertext_len;
                ok = true;
            }
        }
    }

cleanup:
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) {
        prov_seal_zeroize(out_plaintext, out_size);
    }
    return ok;
}

#endif
