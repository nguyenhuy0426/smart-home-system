#include "pin_store.h"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "psa/crypto.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <string.h>

#define TAG "PIN_STORE"

#define PIN_STORE_NAMESPACE "access_pin"

/* Bounded KDF cost. Every verification and every commit pays it once, which is
 * what makes an offline guess against a stolen flash image expensive. */
#define PIN_KDF_ITERATIONS 20000U

#define PIN_FAILURES_BEFORE_LOCK 5U
#define PIN_DOOR_LOCK_BASE_MS 60000LL
#define PIN_DOOR_LOCK_MAX_MS 900000LL
#define PIN_MASTER_LOCK_MS 300000LL

typedef struct {
    const char *salt_key;
    const char *verifier_key;
    const char *failure_key;
    const char *generation_key;
} pin_slot_keys_t;

static const pin_slot_keys_t s_slot_keys[] = {
    [PIN_SLOT_DOOR]    = {"d_salt", "d_ver", "d_fail", "d_gen"},
    [PIN_SLOT_MASTER]  = {"m_salt", "m_ver", "m_fail", "m_gen"},
    [PIN_SLOT_VISITOR] = {"v_salt", "v_ver", "d_fail", "d_gen"},
};

static bool s_ready;
static bool s_present[3];
static bool s_door_enabled = true;
static uint8_t s_failures[2];       /* [0] door, [1] master */
static uint8_t s_generation[2];
static int64_t s_locked_until_ms[2];

static void secure_clear(void *value, size_t length)
{
    volatile unsigned char *cursor = value;
    while (length-- > 0U) *cursor++ = 0U;
}

static bool constant_time_equal(const uint8_t *a, const uint8_t *b, size_t length)
{
    unsigned char difference = 0;
    for (size_t i = 0; i < length; ++i) difference |= (unsigned char)(a[i] ^ b[i]);
    return difference == 0;
}

static size_t lock_index(pin_slot_t slot)
{
    return slot == PIN_SLOT_MASTER ? 1U : 0U;
}

static int64_t lock_duration_ms(size_t index, uint8_t generation)
{
    if (index == 1U) return PIN_MASTER_LOCK_MS;
    int64_t duration = PIN_DOOR_LOCK_BASE_MS;
    for (uint8_t step = 1; step < generation && duration < PIN_DOOR_LOCK_MAX_MS;
            ++step) {
        duration *= 2;
    }
    return duration > PIN_DOOR_LOCK_MAX_MS ? PIN_DOOR_LOCK_MAX_MS : duration;
}

/*
 * PBKDF2-HMAC-SHA256 with one output block, built directly on PSA Crypto HMAC.
 * RFC 8018 section 5.2: T_1 = U_1 xor U_2 ... xor U_c, U_1 = PRF(P, S || INT(1)).
 */
static bool pbkdf2_hmac_sha256(const uint8_t *password, size_t password_length,
                               const uint8_t *salt, size_t salt_length,
                               uint32_t iterations, uint8_t *out,
                               size_t out_length)
{
    if (out_length != PIN_STORE_VERIFIER_SIZE || password == NULL || salt == NULL || iterations == 0) return false;

    psa_status_t status = psa_crypto_init();
    if (status != PSA_SUCCESS) return false;

    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key_id = 0;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attributes, password_length * 8);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));

    status = psa_import_key(&attributes, password, password_length, &key_id);
    psa_reset_key_attributes(&attributes);
    if (status != PSA_SUCCESS) return false;

    uint8_t block[PIN_STORE_VERIFIER_SIZE];
    uint8_t accumulator[PIN_STORE_VERIFIER_SIZE];
    uint8_t msg[64 + 4];
    if (salt_length > 64) {
        psa_destroy_key(key_id);
        return false;
    }
    memcpy(msg, salt, salt_length);
    msg[salt_length] = 0x00;
    msg[salt_length + 1] = 0x00;
    msg[salt_length + 2] = 0x00;
    msg[salt_length + 3] = 0x01;

    size_t out_len = 0;
    status = psa_mac_compute(key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256),
                             msg, salt_length + 4,
                             block, sizeof(block), &out_len);
    if (status != PSA_SUCCESS || out_len != sizeof(block)) {
        psa_destroy_key(key_id);
        return false;
    }
    memcpy(accumulator, block, sizeof(accumulator));

    for (uint32_t iteration = 1; iteration < iterations; ++iteration) {
        status = psa_mac_compute(key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256),
                                 block, sizeof(block),
                                 block, sizeof(block), &out_len);
        if (status != PSA_SUCCESS) {
            psa_destroy_key(key_id);
            return false;
        }
        for (size_t byte = 0; byte < sizeof(accumulator); ++byte) {
            accumulator[byte] ^= block[byte];
        }
    }

    psa_destroy_key(key_id);
    memcpy(out, accumulator, out_length);
    secure_clear(block, sizeof(block));
    secure_clear(accumulator, sizeof(accumulator));
    return true;
}

static bool read_blob(nvs_handle_t handle, const char *key, void *out,
                      size_t expected_length)
{
    size_t length = expected_length;
    return nvs_get_blob(handle, key, out, &length) == ESP_OK &&
           length == expected_length;
}

static bool slot_present(nvs_handle_t handle, pin_slot_t slot)
{
    uint8_t salt[PIN_STORE_SALT_SIZE];
    uint8_t verifier[PIN_STORE_VERIFIER_SIZE];
    bool present = read_blob(handle, s_slot_keys[slot].salt_key, salt, sizeof(salt)) &&
            read_blob(handle, s_slot_keys[slot].verifier_key, verifier,
                      sizeof(verifier));
    secure_clear(salt, sizeof(salt));
    secure_clear(verifier, sizeof(verifier));
    return present;
}

bool pin_store_init(void)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open(PIN_STORE_NAMESPACE, NVS_READWRITE, &handle);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "PIN verifier namespace unavailable: %s; keypad PIN entry denied",
                esp_err_to_name(error));
        s_ready = false;
        return false;
    }

    for (size_t slot = 0; slot < 3; ++slot) {
        s_present[slot] = slot_present(handle, (pin_slot_t)slot);
    }

    uint8_t door_enabled = 1;
    if (nvs_get_u8(handle, "d_en", &door_enabled) != ESP_OK) door_enabled = 1;
    s_door_enabled = door_enabled != 0;

    for (size_t index = 0; index < 2; ++index) {
        pin_slot_t slot = index == 1U ? PIN_SLOT_MASTER : PIN_SLOT_DOOR;
        uint8_t failures = 0;
        uint8_t generation = 0;
        if (nvs_get_u8(handle, s_slot_keys[slot].failure_key, &failures) != ESP_OK) {
            failures = 0;
        }
        if (nvs_get_u8(handle, s_slot_keys[slot].generation_key, &generation) != ESP_OK) {
            generation = 0;
        }
        s_failures[index] = failures;
        s_generation[index] = generation;
        /* A reboot does not clear a penalty: the current cooldown restarts. */
        s_locked_until_ms[index] = generation > 0
                ? (esp_timer_get_time() / 1000) + lock_duration_ms(index, generation)
                : 0;
    }
    nvs_close(handle);

    s_ready = true;

    /* No default PINs are ever bootstrapped. A factory node ships with no
     * verifier in any slot, so every PIN entry is denied (verify_slots returns
     * PIN_VERIFY_ABSENT) until the operator creates a master PIN via the
     * keypad's first-run *004# flow (pin_policy.c skips the master prompt
     * while no master verifier exists). The previous defaults -- master
     * "123456" and door "1234" -- were public knowledge shipped in this
     * firmware and remained valid until an operator happened to change them;
     * that is the definition of a backdoor, not a bootstrap. */
    ESP_LOGI(TAG, "PIN verifiers ready master=%d door=%d(enabled=%d) visitor=%d kdf_iterations=%u "
            "(no default PINs bootstrapped; absent slots deny)",
            s_present[PIN_SLOT_MASTER], s_present[PIN_SLOT_DOOR], s_door_enabled,
            s_present[PIN_SLOT_VISITOR], (unsigned)PIN_KDF_ITERATIONS);
    return true;
}

bool pin_store_is_ready(void) { return s_ready; }
bool pin_store_has_master(void) { return s_ready && s_present[PIN_SLOT_MASTER]; }
bool pin_store_has_door(void) { return s_ready && s_present[PIN_SLOT_DOOR]; }
bool pin_store_has_visitor(void) { return s_ready && s_present[PIN_SLOT_VISITOR]; }
bool pin_store_door_enabled(void) { return s_door_enabled; }

static bool persist_rate_limit(pin_slot_t slot, size_t index)
{
    nvs_handle_t handle;
    if (nvs_open(PIN_STORE_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_u8(handle, s_slot_keys[slot].failure_key, s_failures[index]) == ESP_OK &&
            nvs_set_u8(handle, s_slot_keys[slot].generation_key, s_generation[index]) == ESP_OK &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

static void register_failure(pin_slot_t slot, int64_t now_ms)
{
    size_t index = lock_index(slot);
    pin_slot_t counter_slot = index == 1U ? PIN_SLOT_MASTER : PIN_SLOT_DOOR;
    if (s_failures[index] < 0xFFU) s_failures[index]++;
    if (s_failures[index] >= PIN_FAILURES_BEFORE_LOCK) {
        s_failures[index] = 0;
        if (s_generation[index] < 0xFFU) s_generation[index]++;
        int64_t duration = lock_duration_ms(index, s_generation[index]);
        s_locked_until_ms[index] = now_ms + duration;
        ESP_LOGW(TAG, "%s PIN entry locked for %lld ms after %u wrong entries (generation=%u)",
                index == 1U ? "master" : "door", (long long)duration,
                (unsigned)PIN_FAILURES_BEFORE_LOCK, (unsigned)s_generation[index]);
    }
    if (!persist_rate_limit(counter_slot, index)) {
        ESP_LOGW(TAG, "rate-limit state not persisted; in-memory lockout still applies");
    }
}

static void clear_failures(size_t index)
{
    pin_slot_t counter_slot = index == 1U ? PIN_SLOT_MASTER : PIN_SLOT_DOOR;
    if (s_failures[index] == 0 && s_generation[index] == 0 &&
            s_locked_until_ms[index] == 0) {
        return;
    }
    s_failures[index] = 0;
    s_generation[index] = 0;
    s_locked_until_ms[index] = 0;
    (void)persist_rate_limit(counter_slot, index);
}

static bool slot_matches(nvs_handle_t handle, pin_slot_t slot, const char *pin,
                         size_t length, bool *out_error)
{
    uint8_t salt[PIN_STORE_SALT_SIZE];
    uint8_t stored[PIN_STORE_VERIFIER_SIZE];
    uint8_t derived[PIN_STORE_VERIFIER_SIZE];
    bool matched = false;
    *out_error = false;

    if (!read_blob(handle, s_slot_keys[slot].salt_key, salt, sizeof(salt)) ||
            !read_blob(handle, s_slot_keys[slot].verifier_key, stored, sizeof(stored))) {
        /* A record that exists but cannot be read is a corrupt record: deny,
         * never auto-reset. */
        *out_error = true;
        goto cleanup;
    }
    if (!pbkdf2_hmac_sha256((const uint8_t *)pin, length, salt, sizeof(salt),
            PIN_KDF_ITERATIONS, derived, sizeof(derived))) {
        *out_error = true;
        goto cleanup;
    }
    matched = constant_time_equal(derived, stored, sizeof(derived));

cleanup:
    secure_clear(salt, sizeof(salt));
    secure_clear(stored, sizeof(stored));
    secure_clear(derived, sizeof(derived));
    return matched;
}

static pin_verify_result_t verify_slots(const pin_slot_t *slots, size_t slot_count,
                                        const char *pin, size_t length,
                                        int64_t now_ms, size_t *out_matched_slot)
{
    if (!s_ready) return PIN_VERIFY_ERROR;
    if (pin == NULL || length < PIN_STORE_MIN_DIGITS ||
            length > PIN_STORE_MAX_DIGITS) {
        return PIN_VERIFY_REJECTED;
    }

    size_t index = lock_index(slots[0]);
    if (s_locked_until_ms[index] > now_ms) return PIN_VERIFY_LOCKED;

    bool any_present = false;
    for (size_t i = 0; i < slot_count; ++i) {
        if (s_present[slots[i]]) any_present = true;
    }
    if (!any_present) return PIN_VERIFY_ABSENT;

    nvs_handle_t handle;
    if (nvs_open(PIN_STORE_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return PIN_VERIFY_ERROR;
    }

    int64_t started_us = esp_timer_get_time();
    bool error = false;
    bool matched = false;
    for (size_t i = 0; i < slot_count && !matched; ++i) {
        if (!s_present[slots[i]]) continue;
        bool slot_error = false;
        if (slot_matches(handle, slots[i], pin, length, &slot_error)) {
            matched = true;
            if (out_matched_slot != NULL) *out_matched_slot = slots[i];
        }
        if (slot_error) error = true;
    }
    nvs_close(handle);
    ESP_LOGD(TAG, "PIN verification took %lld ms",
            (long long)((esp_timer_get_time() - started_us) / 1000));

    if (matched) {
        clear_failures(index);
        return PIN_VERIFY_OK;
    }
    if (error) {
        ESP_LOGE(TAG, "PIN verifier record unreadable; entry denied and record left untouched");
        return PIN_VERIFY_ERROR;
    }
    register_failure(slots[0], now_ms);
    return PIN_VERIFY_REJECTED;
}

pin_verify_result_t pin_store_verify_door(const char *pin, size_t length,
                                          bool *out_visitor_used, int64_t now_ms)
{
    if (out_visitor_used != NULL) *out_visitor_used = false;

    pin_slot_t slots[2];
    size_t slot_count = 0;
    if (s_door_enabled) slots[slot_count++] = PIN_SLOT_DOOR;
    slots[slot_count++] = PIN_SLOT_VISITOR;

    size_t matched_slot = PIN_SLOT_DOOR;
    pin_verify_result_t result = verify_slots(slots, slot_count, pin, length,
            now_ms, &matched_slot);
    if (result != PIN_VERIFY_OK) return result;

    if (matched_slot == PIN_SLOT_VISITOR) {
        if (out_visitor_used != NULL) *out_visitor_used = true;
        /* Single use: the verifier is erased before the caller unlocks, so a
         * reset between grant and erase can never leave it usable twice. */
        if (!pin_store_clear(PIN_SLOT_VISITOR)) {
            ESP_LOGE(TAG, "visitor PIN could not be erased after use; denying to keep it single-use");
            return PIN_VERIFY_ERROR;
        }
        ESP_LOGI(TAG, "visitor PIN accepted and erased after single use");
    }
    return PIN_VERIFY_OK;
}

pin_verify_result_t pin_store_verify_master(const char *pin, size_t length,
                                            int64_t now_ms)
{
    const pin_slot_t slots[1] = {PIN_SLOT_MASTER};
    return verify_slots(slots, 1, pin, length, now_ms, NULL);
}

bool pin_store_set(pin_slot_t slot, const char *pin, size_t length)
{
    if (!s_ready || pin == NULL || length < PIN_STORE_MIN_DIGITS ||
            length > PIN_STORE_MAX_DIGITS) {
        return false;
    }

    uint8_t salt[PIN_STORE_SALT_SIZE];
    uint8_t verifier[PIN_STORE_VERIFIER_SIZE];
    esp_fill_random(salt, sizeof(salt));

    int64_t started_us = esp_timer_get_time();
    bool derived = pbkdf2_hmac_sha256((const uint8_t *)pin, length, salt,
            sizeof(salt), PIN_KDF_ITERATIONS, verifier, sizeof(verifier));
    int64_t elapsed_ms = (esp_timer_get_time() - started_us) / 1000;
    if (!derived) {
        secure_clear(salt, sizeof(salt));
        secure_clear(verifier, sizeof(verifier));
        ESP_LOGE(TAG, "PIN derivation failed; verifier unchanged");
        return false;
    }

    nvs_handle_t handle;
    bool ok = false;
    if (nvs_open(PIN_STORE_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        /* Salt first, then verifier, then commit: a power loss can only leave
         * a half-written record, which reads back as corrupt and denies. */
        ok = nvs_set_blob(handle, s_slot_keys[slot].salt_key, salt, sizeof(salt)) == ESP_OK &&
                nvs_set_blob(handle, s_slot_keys[slot].verifier_key, verifier,
                        sizeof(verifier)) == ESP_OK &&
                nvs_commit(handle) == ESP_OK;
        nvs_close(handle);
    }
    secure_clear(salt, sizeof(salt));
    secure_clear(verifier, sizeof(verifier));

    if (!ok) {
        ESP_LOGE(TAG, "PIN verifier write failed; previous verifier unchanged");
        return false;
    }
    s_present[slot] = true;
    clear_failures(lock_index(slot));
    ESP_LOGI(TAG, "PIN verifier updated slot=%d kdf_ms=%lld", (int)slot,
            (long long)elapsed_ms);
    return true;
}

bool pin_store_clear(pin_slot_t slot)
{
    if (!s_ready) return false;
    nvs_handle_t handle;
    if (nvs_open(PIN_STORE_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t salt_error = nvs_erase_key(handle, s_slot_keys[slot].salt_key);
    esp_err_t verifier_error = nvs_erase_key(handle, s_slot_keys[slot].verifier_key);
    bool ok = (salt_error == ESP_OK || salt_error == ESP_ERR_NVS_NOT_FOUND) &&
            (verifier_error == ESP_OK || verifier_error == ESP_ERR_NVS_NOT_FOUND) &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (ok) s_present[slot] = false;
    return ok;
}

bool pin_store_set_door_enabled(bool enabled)
{
    if (!s_ready) return false;
    nvs_handle_t handle;
    if (nvs_open(PIN_STORE_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_u8(handle, "d_en", enabled ? 1 : 0) == ESP_OK &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (ok) s_door_enabled = enabled;
    return ok;
}

void pin_store_get_status(pin_store_status_t *out_status, int64_t now_ms)
{
    if (out_status == NULL) return;
    memset(out_status, 0, sizeof(*out_status));
    out_status->ready = s_ready;
    out_status->master_present = s_present[PIN_SLOT_MASTER];
    out_status->door_present = s_present[PIN_SLOT_DOOR];
    out_status->door_enabled = s_door_enabled;
    out_status->visitor_present = s_present[PIN_SLOT_VISITOR];
    out_status->door_failures = s_failures[0];
    out_status->master_failures = s_failures[1];
    out_status->door_lock_remaining_ms = s_locked_until_ms[0] > now_ms
            ? s_locked_until_ms[0] - now_ms : 0;
    out_status->master_lock_remaining_ms = s_locked_until_ms[1] > now_ms
            ? s_locked_until_ms[1] - now_ms : 0;
}
