#include "credential_store.h"
#include "access_authorization.h"

#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"

#include <stdio.h>
#include <string.h>

#define TAG "CREDENTIAL_STORE"
#define AUTH_NAMESPACE "access_auth"
#define KEY_HMAC_KEY "hmac_key"
#define KEY_RFID_COUNT "rfid_count"
#define KEY_FINGER_COUNT "fp_count"
#define KEY_FP_DELETE_TXN "fp_del_txn"
#define FP_DELETE_TXN_VERSION 1U
#define MAX_FINGERPRINT_PAGE_ID 0x0FFFU

typedef struct {
    uint8_t version;
    uint8_t target_index;
    uint8_t last_index;
    uint8_t reserved;
} fingerprint_delete_txn_t;

static void secure_clear(void *value, size_t length)
{
    volatile uint8_t *bytes = (volatile uint8_t *)value;
    while (length > 0) {
        *bytes++ = 0;
        length--;
    }
}

static bool key_is_nonzero(const uint8_t key[ACCESS_HMAC_KEY_SIZE])
{
    uint8_t combined = 0;
    for (size_t i = 0; i < ACCESS_HMAC_KEY_SIZE; i++) combined |= key[i];
    return combined != 0;
}

static bool valid_hash_string(const char *hash, size_t length)
{
    if (hash == NULL || length != ACCESS_HASH_STRING_SIZE ||
            memcmp(hash, "sha256:", 7) != 0 ||
            hash[ACCESS_HASH_STRING_SIZE - 1] != '\0') {
        return false;
    }
    for (size_t i = 7; i < ACCESS_HASH_STRING_SIZE - 1; i++) {
        char value = hash[i];
        if (!((value >= '0' && value <= '9') ||
                (value >= 'a' && value <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool fingerprint_page_hash(const credential_store_t *store,
                                  uint16_t page_id,
                                  char out_hash[ACCESS_HASH_STRING_SIZE])
{
    if (store == NULL || !store->ready || out_hash == NULL ||
            page_id == 0U || page_id > MAX_FINGERPRINT_PAGE_ID) {
        return false;
    }
    const uint8_t raw_page_id[2] = {
        (uint8_t)(page_id >> 8),
        (uint8_t)(page_id & 0xFFU),
    };
    return access_credential_hmac_sha256(raw_page_id, sizeof(raw_page_id),
            store->hmac_key, sizeof(store->hmac_key), out_hash,
            ACCESS_HASH_STRING_SIZE);
}

static bool indexed_key(char *out, size_t out_size, const char *prefix,
                        size_t index)
{
    if (out == NULL || out_size == 0 || prefix == NULL || index > 99U) {
        return false;
    }
    int written = snprintf(out, out_size, "%s%02u", prefix, (unsigned)index);
    return written > 0 && (size_t)written < out_size;
}


static esp_err_t complete_fingerprint_delete_transaction(
        nvs_handle_t handle, const fingerprint_delete_txn_t *transaction)
{
    if (transaction == NULL ||
            transaction->version != FP_DELETE_TXN_VERSION ||
            transaction->reserved != 0U ||
            transaction->target_index > transaction->last_index ||
            transaction->last_index >= ACCESS_MAX_FINGERPRINT_CREDENTIALS) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t persisted_count = 0;
    esp_err_t error = nvs_get_u8(handle, KEY_FINGER_COUNT, &persisted_count);
    if (error != ESP_OK) return error;

    const uint8_t old_count = (uint8_t)(transaction->last_index + 1U);
    const uint8_t new_count = transaction->last_index;
    char target_key[16];
    char last_key[16];
    if (!indexed_key(target_key, sizeof(target_key), "fp",
                transaction->target_index) ||
            !indexed_key(last_key, sizeof(last_key), "fp",
                transaction->last_index)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (persisted_count == old_count) {
        if (transaction->target_index != transaction->last_index) {
            char last_hash[ACCESS_HASH_STRING_SIZE] = {0};
            size_t length = sizeof(last_hash);
            error = nvs_get_str(handle, last_key, last_hash, &length);
            if (error == ESP_OK && !valid_hash_string(last_hash, length)) {
                error = ESP_ERR_INVALID_STATE;
            }
            if (error == ESP_OK) error = nvs_set_str(handle, target_key, last_hash);
            if (error == ESP_OK) error = nvs_commit(handle);
            secure_clear(last_hash, sizeof(last_hash));
            if (error != ESP_OK) return error;
        }
        error = nvs_set_u8(handle, KEY_FINGER_COUNT, new_count);
        if (error == ESP_OK) error = nvs_commit(handle);
        if (error != ESP_OK) return error;
    } else if (persisted_count != new_count) {
        return ESP_ERR_INVALID_STATE;
    }

    /* The count is already reduced, so the final key is outside the active
     * range. Remove both the orphan and transaction marker in one commit. */
    error = nvs_erase_key(handle, last_key);
    if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) return error;
    error = nvs_erase_key(handle, KEY_FP_DELETE_TXN);
    if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) return error;
    return nvs_commit(handle);
}

static bool recover_pending_fingerprint_delete(void)
{
    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open(AUTH_NAMESPACE, NVS_READONLY, &handle);
    if (error != ESP_OK) return error == ESP_ERR_NVS_NOT_FOUND;

    fingerprint_delete_txn_t transaction = {0};
    size_t length = sizeof(transaction);
    error = nvs_get_blob(handle, KEY_FP_DELETE_TXN, &transaction, &length);
    nvs_close(handle);
    if (error == ESP_ERR_NVS_NOT_FOUND) return true;
    if (error != ESP_OK || length != sizeof(transaction)) {
        if (error == ESP_OK) error = ESP_ERR_INVALID_SIZE;
        ESP_LOGE(TAG, "Pending fingerprint deletion marker is invalid: %s; access remains locked",
                esp_err_to_name(error));
        return false;
    }

    error = nvs_open(AUTH_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = complete_fingerprint_delete_transaction(handle, &transaction);
        nvs_close(handle);
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Pending fingerprint deletion recovery failed: %s; access remains locked",
                esp_err_to_name(error));
        return false;
    }
    ESP_LOGW(TAG, "Recovered interrupted fingerprint deletion transaction");
    return true;
}

static bool load_hashes(nvs_handle_t handle,
                        const char *key_prefix,
                        char hashes[][ACCESS_HASH_STRING_SIZE],
                        size_t count)
{
    for (size_t i = 0; i < count; i++) {
        char key[16];
        size_t length = ACCESS_HASH_STRING_SIZE;
        int written = snprintf(key, sizeof(key), "%s%02u", key_prefix, (unsigned)i);
        if (written <= 0 || (size_t)written >= sizeof(key) ||
                nvs_get_str(handle, key, hashes[i], &length) != ESP_OK ||
                !valid_hash_string(hashes[i], length)) {
            ESP_LOGE(TAG, "Invalid allowlist entry %s", key);
            return false;
        }
    }
    return true;
}

static bool credential_store_load_internal(credential_store_t *store,
                                           bool log_loaded)
{
    nvs_handle_t handle = 0;
    uint8_t rfid_count = 0;
    uint8_t fingerprint_count = 0;
    size_t key_length = ACCESS_HMAC_KEY_SIZE;

    if (store == NULL) return false;
    memset(store, 0, sizeof(*store));
    if (!recover_pending_fingerprint_delete()) return false;

    esp_err_t error = nvs_open(AUTH_NAMESPACE, NVS_READONLY, &handle);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Credential NVS namespace is missing; access remains locked");
        return false;
    }

    error = nvs_get_blob(handle, KEY_HMAC_KEY, store->hmac_key, &key_length);
    if (error != ESP_OK || key_length != ACCESS_HMAC_KEY_SIZE ||
            !key_is_nonzero(store->hmac_key) ||
            nvs_get_u8(handle, KEY_RFID_COUNT, &rfid_count) != ESP_OK ||
            nvs_get_u8(handle, KEY_FINGER_COUNT, &fingerprint_count) != ESP_OK ||
            rfid_count > ACCESS_MAX_RFID_CREDENTIALS ||
            fingerprint_count > ACCESS_MAX_FINGERPRINT_CREDENTIALS) {
        ESP_LOGE(TAG, "Credential key or allowlist metadata is invalid; access remains locked");
        nvs_close(handle);
        credential_store_clear_memory(store);
        return false;
    }

    store->rfid_count = rfid_count;
    store->fingerprint_count = fingerprint_count;
    bool loaded = load_hashes(handle, "rfid", store->rfid_hashes, store->rfid_count) &&
            load_hashes(handle, "fp", store->fingerprint_hashes, store->fingerprint_count);
    nvs_close(handle);
    if (!loaded) {
        credential_store_clear_memory(store);
        return false;
    }
    store->ready = true;
    if (log_loaded) {
        ESP_LOGI(TAG, "Loaded %u RFID and %u fingerprint allowlist entries",
                (unsigned)store->rfid_count, (unsigned)store->fingerprint_count);
    }
    return true;
}

credential_store_namespace_state_t credential_store_namespace_state(void)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open(AUTH_NAMESPACE, NVS_READONLY, &handle);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return CREDENTIAL_STORE_NAMESPACE_ABSENT;
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Credential NVS namespace inspection failed: %s",
                esp_err_to_name(error));
        return CREDENTIAL_STORE_NAMESPACE_ERROR;
    }
    nvs_close(handle);
    return CREDENTIAL_STORE_NAMESPACE_PRESENT;
}

bool credential_store_bootstrap(credential_store_t *store)
{
    if (store == NULL) return false;
    credential_store_clear_memory(store);

    credential_store_namespace_state_t state = credential_store_namespace_state();
    if (state != CREDENTIAL_STORE_NAMESPACE_ABSENT) {
        ESP_LOGE(TAG, "Credential store bootstrap refused: access_auth already exists or cannot be inspected");
        return false;
    }

    uint8_t generated_key[ACCESS_HMAC_KEY_SIZE] = {0};
    for (unsigned attempt = 0; attempt < 4 && !key_is_nonzero(generated_key);
            attempt++) {
        esp_fill_random(generated_key, sizeof(generated_key));
    }
    if (!key_is_nonzero(generated_key)) {
        ESP_LOGE(TAG, "Credential store bootstrap failed: cryptographic random generation returned an invalid key");
        secure_clear(generated_key, sizeof(generated_key));
        return false;
    }

    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open(AUTH_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, KEY_HMAC_KEY, generated_key,
                sizeof(generated_key));
    }
    if (error == ESP_OK) error = nvs_set_u8(handle, KEY_RFID_COUNT, 0);
    if (error == ESP_OK) error = nvs_set_u8(handle, KEY_FINGER_COUNT, 0);
    if (error == ESP_OK) error = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    secure_clear(generated_key, sizeof(generated_key));

    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Credential store bootstrap failed while writing access_auth: %s",
                esp_err_to_name(error));
        return false;
    }
    if (!credential_store_load_internal(store, false) ||
            store->rfid_count != 0 || store->fingerprint_count != 0) {
        ESP_LOGE(TAG, "Credential store bootstrap reload failed; access remains locked");
        credential_store_clear_memory(store);
        return false;
    }

    ESP_LOGI(TAG, "Credential store initialized: RFID=0 fingerprint=0");
    return true;
}

bool credential_store_load(credential_store_t *store)
{
    return credential_store_load_internal(store, true);
}

bool credential_store_enroll_rfid(credential_store_t *store,
                                  const uint8_t *uid,
                                  size_t uid_len,
                                  char *out_hash,
                                  size_t out_hash_size,
                                  bool *out_already_enrolled)
{
    if (out_already_enrolled != NULL) *out_already_enrolled = false;
    if (store == NULL || !store->ready || uid == NULL || uid_len == 0 || uid_len > 10 ||
            out_hash == NULL || out_hash_size < ACCESS_HASH_STRING_SIZE ||
            !access_credential_hmac_sha256(uid, uid_len, store->hmac_key,
                    sizeof(store->hmac_key), out_hash, out_hash_size)) {
        return false;
    }
    if (access_authorization_hash_matches(
            out_hash, store->rfid_hashes, store->rfid_count)) {
        if (out_already_enrolled != NULL) *out_already_enrolled = true;
        return true;
    }
    if (store->rfid_count >= ACCESS_MAX_RFID_CREDENTIALS) {
        ESP_LOGE(TAG, "RFID allowlist is full (%u entries)",
                (unsigned)ACCESS_MAX_RFID_CREDENTIALS);
        return false;
    }

    nvs_handle_t handle;
    if (nvs_open(AUTH_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGE(TAG, "Credential NVS namespace could not be opened for enrollment");
        return false;
    }
    char key[16];
    int written = snprintf(key, sizeof(key), "rfid%02u", (unsigned)store->rfid_count);
    /*
     * The hash entry is committed before the count: a power loss in between
     * leaves the count at its old value, so the half-written entry is simply
     * ignored (and overwritten) on the next enrollment.
     */
    bool saved = written > 0 && (size_t)written < sizeof(key) &&
            nvs_set_str(handle, key, out_hash) == ESP_OK &&
            nvs_commit(handle) == ESP_OK &&
            nvs_set_u8(handle, KEY_RFID_COUNT,
                    (uint8_t)(store->rfid_count + 1)) == ESP_OK &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (!saved) {
        ESP_LOGE(TAG, "RFID enrollment could not be persisted");
        return false;
    }
    memcpy(store->rfid_hashes[store->rfid_count], out_hash, ACCESS_HASH_STRING_SIZE);
    store->rfid_count++;
    ESP_LOGI(TAG, "Enrolled RFID credential %u of %u",
            (unsigned)store->rfid_count, (unsigned)ACCESS_MAX_RFID_CREDENTIALS);
    return true;
}

bool credential_store_authorize_rfid(const credential_store_t *store,
                                     const uint8_t *uid,
                                     size_t uid_len,
                                     char *out_hash,
                                     size_t out_hash_size)
{
    if (store == NULL || !store->ready || uid == NULL || uid_len == 0 || uid_len > 10 ||
            !access_credential_hmac_sha256(uid, uid_len, store->hmac_key,
                    sizeof(store->hmac_key), out_hash, out_hash_size)) {
        return false;
    }
    return access_authorization_hash_matches(
            out_hash, store->rfid_hashes, store->rfid_count);
}

bool credential_store_authorize_fingerprint(const credential_store_t *store,
                                            uint16_t page_id,
                                            char *out_hash,
                                            size_t out_hash_size)
{
    if (out_hash == NULL || out_hash_size < ACCESS_HASH_STRING_SIZE ||
            !fingerprint_page_hash(store, page_id, out_hash)) {
        return false;
    }
    return access_authorization_hash_matches(
            out_hash, store->fingerprint_hashes, store->fingerprint_count);
}

bool credential_store_enroll_fingerprint(credential_store_t *store,
                                         uint16_t page_id,
                                         bool *out_already_enrolled)
{
    if (out_already_enrolled != NULL) *out_already_enrolled = false;

    char hash[ACCESS_HASH_STRING_SIZE] = {0};
    if (!fingerprint_page_hash(store, page_id, hash)) return false;
    if (access_authorization_hash_matches(hash, store->fingerprint_hashes,
            store->fingerprint_count)) {
        if (out_already_enrolled != NULL) *out_already_enrolled = true;
        secure_clear(hash, sizeof(hash));
        return true;
    }
    if (store->fingerprint_count >= ACCESS_MAX_FINGERPRINT_CREDENTIALS) {
        ESP_LOGE(TAG, "Fingerprint allowlist is full (%u entries)",
                (unsigned)ACCESS_MAX_FINGERPRINT_CREDENTIALS);
        secure_clear(hash, sizeof(hash));
        return false;
    }

    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open(AUTH_NAMESPACE, NVS_READWRITE, &handle);
    char key[16];
    bool key_ok = indexed_key(key, sizeof(key), "fp", store->fingerprint_count);
    if (error == ESP_OK && key_ok) error = nvs_set_str(handle, key, hash);
    if (error == ESP_OK) error = nvs_commit(handle);
    if (error == ESP_OK) {
        error = nvs_set_u8(handle, KEY_FINGER_COUNT,
                (uint8_t)(store->fingerprint_count + 1U));
    }
    if (error == ESP_OK) error = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    if (!key_ok || error != ESP_OK) {
        ESP_LOGE(TAG, "Fingerprint enrollment persistence failed: %s",
                key_ok ? esp_err_to_name(error) : "invalid NVS key");
        secure_clear(hash, sizeof(hash));
        return false;
    }

    memcpy(store->fingerprint_hashes[store->fingerprint_count], hash,
            ACCESS_HASH_STRING_SIZE);
    store->fingerprint_count++;
    secure_clear(hash, sizeof(hash));
    ESP_LOGI(TAG, "Enrolled fingerprint credential %u of %u page_id=redacted",
            (unsigned)store->fingerprint_count,
            (unsigned)ACCESS_MAX_FINGERPRINT_CREDENTIALS);
    return true;
}

bool credential_store_delete_fingerprint(credential_store_t *store,
                                         uint16_t page_id)
{
    char target_hash[ACCESS_HASH_STRING_SIZE] = {0};
    if (!fingerprint_page_hash(store, page_id, target_hash)) return false;

    size_t target_index = store->fingerprint_count;
    for (size_t i = 0; i < store->fingerprint_count; i++) {
        if (strcmp(target_hash, store->fingerprint_hashes[i]) == 0) {
            target_index = i;
            break;
        }
    }
    secure_clear(target_hash, sizeof(target_hash));
    if (target_index == store->fingerprint_count) return true;

    const size_t last_index = store->fingerprint_count - 1U;
    fingerprint_delete_txn_t transaction = {
        .version = FP_DELETE_TXN_VERSION,
        .target_index = (uint8_t)target_index,
        .last_index = (uint8_t)last_index,
        .reserved = 0U,
    };

    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open(AUTH_NAMESPACE, NVS_READWRITE, &handle);
    bool transaction_committed = false;
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, KEY_FP_DELETE_TXN, &transaction,
                sizeof(transaction));
    }
    if (error == ESP_OK) error = nvs_commit(handle);
    if (error == ESP_OK) {
        transaction_committed = true;
        error = complete_fingerprint_delete_transaction(handle, &transaction);
    }
    if (handle != 0) nvs_close(handle);

    if (error != ESP_OK) {
        if (transaction_committed) {
            /* A durable transaction marker now exists. Stop authorization in
             * this runtime; the next load will either finish it or remain
             * locked. This prevents a power-loss duplicate from weakening a
             * later delete of the moved credential. */
            store->ready = false;
        }
        ESP_LOGE(TAG, "Fingerprint deletion persistence failed: %s; store_ready=%d",
                esp_err_to_name(error), store->ready);
        return false;
    }

    if (target_index != last_index) {
        memcpy(store->fingerprint_hashes[target_index],
                store->fingerprint_hashes[last_index], ACCESS_HASH_STRING_SIZE);
    }
    secure_clear(store->fingerprint_hashes[last_index],
            ACCESS_HASH_STRING_SIZE);
    store->fingerprint_count = last_index;
    ESP_LOGI(TAG, "Deleted fingerprint credential; remaining=%u page_id=redacted",
            (unsigned)store->fingerprint_count);
    return true;
}

void credential_store_clear_memory(credential_store_t *store)
{
    if (store == NULL) return;
    volatile uint8_t *memory = (volatile uint8_t *)store;
    for (size_t i = 0; i < sizeof(*store); i++) memory[i] = 0;
}
