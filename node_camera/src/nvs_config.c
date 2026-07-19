#include "nvs_config.h"

#include "provisioning_parser.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <ctype.h>
#include <string.h>

#define TAG "NVS_CONFIG"
#define CONFIG_NAMESPACE "storage"
#define NVS_KEY_BLE_BOOT "ble_boot"
#define NVS_KEY_LOCAL_COMMIT "local_commit"

int nvs_config_init(void)
{
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) {
        ESP_LOGE(TAG,
                 "NVS initialization failed without erasing the partition: %s",
                 esp_err_to_name(error));
    }
    return error == ESP_OK;
}

int nvs_config_request_ble_boot(void)
{
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return 0;
    }
    bool stored = nvs_set_u8(handle, NVS_KEY_BLE_BOOT, 1U) == ESP_OK &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return stored;
}

int nvs_config_consume_ble_boot_request(int *local_commit_requested)
{
    if (local_commit_requested != NULL) *local_commit_requested = 0;
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return 0;
    }
    uint8_t boot_value = 0U;
    uint8_t commit_value = 0U;
    esp_err_t boot_error = nvs_get_u8(handle, NVS_KEY_BLE_BOOT, &boot_value);
    esp_err_t commit_error = nvs_get_u8(handle, NVS_KEY_LOCAL_COMMIT,
                                        &commit_value);
    bool boot_requested = boot_error == ESP_OK && boot_value == 1U;
    bool commit_requested = commit_error == ESP_OK && commit_value == 1U;
    bool consumed = false;

    if (boot_requested) {
        /* Consume the paired local-commit marker in the same NVS transaction.
         * This is deliberately one-shot: a failed BLE transition reboots into
         * the normal provisioned station path instead of looping forever. */
        consumed = nvs_erase_key(handle, NVS_KEY_BLE_BOOT) == ESP_OK;
        if (consumed && commit_requested) {
            consumed = nvs_erase_key(handle, NVS_KEY_LOCAL_COMMIT) == ESP_OK;
        }
        consumed = consumed && nvs_commit(handle) == ESP_OK;
        if (consumed && local_commit_requested != NULL) {
            *local_commit_requested = commit_requested ? 1 : 0;
        }
    } else if (commit_requested) {
        /* Repair a marker stranded by older firmware which erased ble_boot
         * before it consumed local_commit. It must never affect station boot. */
        bool discarded = nvs_erase_key(handle, NVS_KEY_LOCAL_COMMIT) == ESP_OK &&
                nvs_commit(handle) == ESP_OK;
        if (discarded) {
            ESP_LOGW(TAG,
                     "Discarded stale local-commit marker without a BLE boot request");
        } else {
            ESP_LOGE(TAG, "Could not discard stale local-commit marker");
        }
    }
    nvs_close(handle);
    if (boot_error != ESP_OK && boot_error != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "BLE boot request read failed: %s",
                 esp_err_to_name(boot_error));
    }
    if (commit_error != ESP_OK && commit_error != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Local commit request read failed: %s",
                 esp_err_to_name(commit_error));
    }
    return consumed;
}

static bool get_required_string(nvs_handle_t handle, const char *key,
                                char *output, size_t capacity)
{
    size_t length = capacity;
    esp_err_t error = nvs_get_str(handle, key, output, &length);
    return error == ESP_OK && length > 1 && length <= capacity &&
            output[length - 1] == '\0';
}

int nvs_config_load(app_config_t *config)
{
    if (config == NULL) return 0;
    memset(config, 0, sizeof(*config));
    nvs_handle_t handle;
    esp_err_t error = nvs_open(CONFIG_NAMESPACE, NVS_READONLY, &handle);
    if (error != ESP_OK) return 0;

    bool loaded = get_required_string(handle, NVS_KEY_WIFI_SSID,
                    config->wifi_ssid, sizeof(config->wifi_ssid)) &&
            get_required_string(handle, NVS_KEY_WIFI_PASS,
                    config->wifi_pass, sizeof(config->wifi_pass)) &&
            get_required_string(handle, NVS_KEY_GATEWAY_IP,
                    config->gateway_ip, sizeof(config->gateway_ip)) &&
            nvs_get_u16(handle, NVS_KEY_GATEWAY_PORT,
                    &config->gateway_port) == ESP_OK &&
            get_required_string(handle, NVS_KEY_NODE_ID,
                    config->node_id, sizeof(config->node_id)) &&
            get_required_string(handle, NVS_KEY_ROOM_ID,
                    config->room_id, sizeof(config->room_id)) &&
            nvs_get_u16(handle, NVS_KEY_SNAPSHOT_PORT,
                    &config->snapshot_port) == ESP_OK &&
            nvs_get_u16(handle, NVS_KEY_RTSP_PORT,
                    &config->rtsp_port) == ESP_OK &&
            get_required_string(handle, NVS_KEY_AUTH_KEY,
                    config->auth_key, sizeof(config->auth_key)) &&
            nvs_get_u8(handle, NVS_KEY_PROVISIONED,
                    &config->provisioned) == ESP_OK;
    nvs_close(handle);
    if (!loaded || !app_config_is_valid(config)) {
        memset(config, 0, sizeof(*config));
        return 0;
    }
    return 1;
}

static bool set_string(nvs_handle_t handle, const char *key, const char *value)
{
    return nvs_set_str(handle, key, value) == ESP_OK;
}

static bool strings_equal_bounded(const char *first, const char *second,
                                  size_t capacity)
{
    if (first == NULL || second == NULL || capacity == 0) return false;
    unsigned difference = 0;
    bool first_ended = false;
    bool second_ended = false;
    for (size_t i = 0; i < capacity; ++i) {
        unsigned char a = first_ended ? 0U : (unsigned char)first[i];
        unsigned char b = second_ended ? 0U : (unsigned char)second[i];
        difference |= a ^ b;
        if (a == 0) first_ended = true;
        if (b == 0) second_ended = true;
    }
    return difference == 0 && first_ended && second_ended;
}

static bool configs_equal(const app_config_t *first, const app_config_t *second)
{
    return first != NULL && second != NULL &&
            strings_equal_bounded(first->wifi_ssid, second->wifi_ssid,
                                  sizeof(first->wifi_ssid)) &&
            strings_equal_bounded(first->wifi_pass, second->wifi_pass,
                                  sizeof(first->wifi_pass)) &&
            strings_equal_bounded(first->gateway_ip, second->gateway_ip,
                                  sizeof(first->gateway_ip)) &&
            first->gateway_port == second->gateway_port &&
            strings_equal_bounded(first->node_id, second->node_id,
                                  sizeof(first->node_id)) &&
            strings_equal_bounded(first->room_id, second->room_id,
                                  sizeof(first->room_id)) &&
            first->snapshot_port == second->snapshot_port &&
            first->rtsp_port == second->rtsp_port &&
            strings_equal_bounded(first->auth_key, second->auth_key,
                                  sizeof(first->auth_key)) &&
            first->provisioned == second->provisioned;
}

int nvs_config_save(const app_config_t *config)
{
    if (!app_config_is_valid(config)) return 0;
    nvs_handle_t handle;
    esp_err_t error = nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle);
    if (error != ESP_OK) return 0;
    bool stored = set_string(handle, NVS_KEY_WIFI_SSID, config->wifi_ssid) &&
            set_string(handle, NVS_KEY_WIFI_PASS, config->wifi_pass) &&
            set_string(handle, NVS_KEY_GATEWAY_IP, config->gateway_ip) &&
            nvs_set_u16(handle, NVS_KEY_GATEWAY_PORT,
                    config->gateway_port) == ESP_OK &&
            set_string(handle, NVS_KEY_NODE_ID, config->node_id) &&
            set_string(handle, NVS_KEY_ROOM_ID, config->room_id) &&
            nvs_set_u16(handle, NVS_KEY_SNAPSHOT_PORT,
                    config->snapshot_port) == ESP_OK &&
            nvs_set_u16(handle, NVS_KEY_RTSP_PORT,
                    config->rtsp_port) == ESP_OK &&
            set_string(handle, NVS_KEY_AUTH_KEY, config->auth_key) &&
            nvs_set_u8(handle, NVS_KEY_PROVISIONED, 1) == ESP_OK;
    if (stored) stored = nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    app_config_t verified;
    if (stored) stored = nvs_config_load(&verified) &&
            configs_equal(config, &verified);
    if (!stored) {
        ESP_LOGE(TAG,
                 "Configuration transaction or read-back verification failed; namespace was not erased");
    }
    return stored;
}

int nvs_config_reset(void)
{
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return 0;
    bool reset = nvs_erase_all(handle) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return reset;
}

static bool load_wifi_pair(const char *ssid_key, const char *password_key,
                           wifi_credentials_t *credentials)
{
    if (credentials == NULL) return false;
    memset(credentials, 0, sizeof(*credentials));
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return false;
    bool loaded = get_required_string(handle, ssid_key, credentials->ssid,
                                      sizeof(credentials->ssid)) &&
            get_required_string(handle, password_key, credentials->password,
                                sizeof(credentials->password));
    nvs_close(handle);
    if (!loaded || !wifi_credentials_are_valid(credentials)) {
        memset(credentials, 0, sizeof(*credentials));
        return false;
    }
    return true;
}

int nvs_config_load_wifi_credentials(wifi_credentials_t *credentials)
{
    return load_wifi_pair(NVS_KEY_WIFI_SSID, NVS_KEY_WIFI_PASS, credentials);
}

int nvs_config_load_auth_key(char *auth_key, size_t capacity)
{
    if (auth_key == NULL || capacity < sizeof(((app_config_t *)0)->auth_key))
        return 0;
    auth_key[0] = '\0';
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return 0;
    bool loaded = get_required_string(handle, NVS_KEY_AUTH_KEY, auth_key,
                                      capacity);
    nvs_close(handle);
    if (!loaded || !app_auth_key_is_valid(auth_key)) {
        memset(auth_key, 0, capacity);
        return 0;
    }
    return 1;
}

static bool optional_u8(nvs_handle_t handle, const char *key, uint8_t *value)
{
    esp_err_t error = nvs_get_u8(handle, key, value);
    return error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND;
}

static bool optional_u32(nvs_handle_t handle, const char *key, uint32_t *value,
                         bool *present)
{
    esp_err_t error = nvs_get_u32(handle, key, value);
    if (present != NULL) *present = error == ESP_OK;
    return error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND;
}

static bool optional_u64(nvs_handle_t handle, const char *key, uint64_t *value,
                         bool *present)
{
    esp_err_t error = nvs_get_u64(handle, key, value);
    if (present != NULL) *present = error == ESP_OK;
    return error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND;
}

int nvs_config_load_storage_policies(sd_sink_policy_t *sd_policy,
                                     web_upload_policy_t *web_policy)
{
    if (sd_policy == NULL || web_policy == NULL) return 0;
    memset(sd_policy, 0, sizeof(*sd_policy));
    memset(web_policy, 0, sizeof(*web_policy));

    nvs_handle_t handle;
    esp_err_t open_error = nvs_open(CONFIG_NAMESPACE, NVS_READONLY, &handle);
    if (open_error == ESP_ERR_NVS_NOT_FOUND) return 1;
    if (open_error != ESP_OK) return 0;

    uint8_t sd_enabled = 0U;
    uint8_t web_enabled = 0U;
    bool loaded = optional_u8(handle, NVS_KEY_SD_ENABLED, &sd_enabled) &&
            optional_u8(handle, NVS_KEY_WEB_ENABLED, &web_enabled) &&
            sd_enabled <= 1U && web_enabled <= 1U;
    sd_policy->enabled = sd_enabled == 1U;
    web_policy->enabled = web_enabled == 1U;

    if (loaded && sd_policy->enabled) {
        uint8_t policy = 0U;
        uint8_t auto_format = 0U;
        uint8_t format_failure_limit = STORAGE_DEFAULT_FORMAT_FAILURE_LIMIT;
        uint32_t minimum_free_mib = STORAGE_DEFAULT_MIN_FREE_MIB;
        uint32_t retention_mib = 0U;
        bool retention_mib_present = false;
        bool legacy_retention_present = false;
        loaded = nvs_get_u8(handle, NVS_KEY_SD_POLICY, &policy) == ESP_OK &&
                nvs_get_u32(handle, NVS_KEY_SD_INTERVAL,
                            &sd_policy->interval_ms) == ESP_OK &&
                optional_u64(handle, NVS_KEY_SD_MAX_BYTES,
                             &sd_policy->maximum_storage_bytes,
                             &legacy_retention_present) &&
                optional_u32(handle, NVS_KEY_SD_MIN_FREE_MIB,
                             &minimum_free_mib, NULL) &&
                optional_u32(handle, NVS_KEY_SD_RETENTION_MIB,
                             &retention_mib, &retention_mib_present) &&
                optional_u8(handle, NVS_KEY_SD_AUTO_FORMAT, &auto_format) &&
                optional_u8(handle, NVS_KEY_SD_FORMAT_FAILURE_LIMIT,
                            &format_failure_limit) &&
                auto_format <= 1U;
        sd_policy->policy = (storage_recording_policy_t)policy;
        if (retention_mib_present) {
            sd_policy->maximum_storage_bytes =
                    (uint64_t)retention_mib * STORAGE_MIB_BYTES;
        }
        loaded = loaded && (retention_mib_present || legacy_retention_present);
        sd_policy->minimum_free_bytes =
                (uint64_t)minimum_free_mib * STORAGE_MIB_BYTES;
        sd_policy->auto_format_on_full = auto_format == 1U;
        sd_policy->format_failure_limit = format_failure_limit;
    }

    if (loaded && web_policy->enabled) {
        uint8_t authentication = 0U;
        uint32_t request_max = 0U;
        uint32_t response_max = 0U;
        loaded = get_required_string(handle, NVS_KEY_WEB_URL,
                         web_policy->server_url,
                         sizeof(web_policy->server_url)) &&
                nvs_get_u8(handle, NVS_KEY_WEB_AUTH,
                           &authentication) == ESP_OK &&
                get_required_string(handle, NVS_KEY_WEB_AUTH_REF,
                         web_policy->auth_reference,
                         sizeof(web_policy->auth_reference)) &&
                nvs_get_u32(handle, NVS_KEY_WEB_TIMEOUT,
                            &web_policy->timeout_ms) == ESP_OK &&
                nvs_get_u32(handle, NVS_KEY_WEB_INTERVAL,
                            &web_policy->interval_ms) == ESP_OK &&
                nvs_get_u32(handle, NVS_KEY_WEB_REQ_MAX,
                            &request_max) == ESP_OK &&
                nvs_get_u32(handle, NVS_KEY_WEB_RESP_MAX,
                            &response_max) == ESP_OK;
        web_policy->authentication = (storage_upload_auth_t)authentication;
        web_policy->maximum_request_bytes = request_max;
        web_policy->maximum_response_bytes = response_max;
    }
    nvs_close(handle);

    if (!loaded || !sd_sink_policy_is_valid(sd_policy) ||
            !web_upload_policy_is_valid(web_policy)) {
        memset(sd_policy, 0, sizeof(*sd_policy));
        memset(web_policy, 0, sizeof(*web_policy));
        ESP_LOGE(TAG, "Optional storage policy is invalid; all sinks disabled");
        return 0;
    }
    return 1;
}

static bool wifi_pairs_equal(const wifi_credentials_t *first,
                             const wifi_credentials_t *second)
{
    return first != NULL && second != NULL &&
            strings_equal_bounded(first->ssid, second->ssid,
                                  sizeof(first->ssid)) &&
            strings_equal_bounded(first->password, second->password,
                                  sizeof(first->password));
}

static bool erase_if_present(nvs_handle_t handle, const char *key)
{
    esp_err_t error = nvs_erase_key(handle, key);
    return error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND;
}

int nvs_config_stage_wifi_credentials(const wifi_credentials_t *credentials)
{
    if (!wifi_credentials_are_valid(credentials)) return 0;
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return 0;
    bool stored = set_string(handle, NVS_KEY_WIFI_NEW_SSID,
                             credentials->ssid) &&
            set_string(handle, NVS_KEY_WIFI_NEW_PASS, credentials->password) &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);

    wifi_credentials_t verified;
    if (stored) stored = load_wifi_pair(NVS_KEY_WIFI_NEW_SSID,
            NVS_KEY_WIFI_NEW_PASS, &verified) &&
            wifi_pairs_equal(credentials, &verified);
    memset(&verified, 0, sizeof(verified));
    if (!stored) {
        (void)nvs_config_discard_staged_wifi_credentials();
        ESP_LOGE(TAG, "Wi-Fi staging transaction or read-back verification failed");
    }
    return stored;
}

int nvs_config_discard_staged_wifi_credentials(void)
{
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return 0;
    bool discarded = erase_if_present(handle, NVS_KEY_WIFI_NEW_SSID) &&
            erase_if_present(handle, NVS_KEY_WIFI_NEW_PASS) &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (!discarded) ESP_LOGE(TAG, "Could not discard staged Wi-Fi fields");
    return discarded;
}

static bool restore_active_wifi(const wifi_credentials_t *previous,
                                bool had_previous)
{
    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool restored;
    if (had_previous) {
        restored = set_string(handle, NVS_KEY_WIFI_SSID, previous->ssid) &&
                set_string(handle, NVS_KEY_WIFI_PASS, previous->password);
    } else {
        restored = erase_if_present(handle, NVS_KEY_WIFI_SSID) &&
                erase_if_present(handle, NVS_KEY_WIFI_PASS);
    }
    restored = restored && erase_if_present(handle, NVS_KEY_WIFI_NEW_SSID) &&
            erase_if_present(handle, NVS_KEY_WIFI_NEW_PASS) &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return restored;
}

int nvs_config_commit_staged_wifi_credentials(void)
{
    wifi_credentials_t staged;
    if (!load_wifi_pair(NVS_KEY_WIFI_NEW_SSID, NVS_KEY_WIFI_NEW_PASS,
                        &staged)) return 0;
    wifi_credentials_t previous;
    bool had_previous = nvs_config_load_wifi_credentials(&previous);

    nvs_handle_t handle;
    if (nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        memset(&staged, 0, sizeof(staged));
        memset(&previous, 0, sizeof(previous));
        return 0;
    }
    bool stored = set_string(handle, NVS_KEY_WIFI_SSID, staged.ssid) &&
            set_string(handle, NVS_KEY_WIFI_PASS, staged.password) &&
            erase_if_present(handle, NVS_KEY_WIFI_NEW_SSID) &&
            erase_if_present(handle, NVS_KEY_WIFI_NEW_PASS) &&
            nvs_commit(handle) == ESP_OK;
    nvs_close(handle);

    wifi_credentials_t verified;
    if (stored) stored = nvs_config_load_wifi_credentials(&verified) &&
            wifi_pairs_equal(&staged, &verified);
    memset(&verified, 0, sizeof(verified));
    if (!stored) {
        bool rollback = restore_active_wifi(&previous, had_previous);
        wifi_credentials_t rollback_check;
        bool rollback_verified = rollback && (had_previous ?
                (nvs_config_load_wifi_credentials(&rollback_check) &&
                 wifi_pairs_equal(&previous, &rollback_check)) :
                !nvs_config_load_wifi_credentials(&rollback_check));
        memset(&rollback_check, 0, sizeof(rollback_check));
        ESP_LOGE(TAG,
                 "Active Wi-Fi commit verification failed; previous fields rollback_verified=%d",
                 rollback_verified);
    }
    memset(&staged, 0, sizeof(staged));
    memset(&previous, 0, sizeof(previous));
    return stored;
}
