#include "access_control_pipeline.h"
#include "nvs_config.h"

#include <stdio.h>
#include <string.h>

/* Local replica of pin_store.c's secure_clear: the volatile write keeps the
 * compiler from eliding the wipe on any return path. app_config_t carries
 * auth_key[65] and wifi_pass[64] straight out of NVS, so a stack instance
 * must be zeroized before leaving scope (audit finding 3). */
static void secure_clear(void *value, size_t length)
{
    volatile unsigned char *cursor = value;
    while (length-- > 0U) *cursor++ = 0U;
}

int access_control_pipeline_build_event(const access_control_attempt_t *attempt,
                                        char *out_json,
                                        size_t out_json_size)
{
    if (attempt == NULL || out_json == NULL || out_json_size == 0 ||
            (attempt->result == ACCESS_RESULT_GRANTED &&
                    (attempt->hashed_credential_id == NULL || !attempt->unlock_commanded))) {
        return 0;
    }
    if (attempt->hashed_credential_id != NULL &&
            (strlen(attempt->hashed_credential_id) != 71 ||
                    strncmp(attempt->hashed_credential_id, "sha256:", 7) != 0)) {
        return 0;
    }

    app_config_t config;
    if (!nvs_config_load(&config) || config.node_id[0] == '\0') {
        strncpy(config.node_id, "node_access_01", sizeof(config.node_id) - 1);
        strncpy(config.room_id, "entrance", sizeof(config.room_id) - 1);
    }

    const char *kind = attempt->credential_kind == ACCESS_CREDENTIAL_FINGERPRINT
            ? "fingerprint" : "rfid";
    const char *result = attempt->result == ACCESS_RESULT_GRANTED
            ? "granted" : (attempt->result == ACCESS_RESULT_SENSOR_ERROR
                    ? "sensor_error" : "denied");
    const char *commanded_state = attempt->unlock_commanded ? "unlock_pulse" : "locked";
    char hash_json[96];
    if (attempt->hashed_credential_id == NULL) {
        snprintf(hash_json, sizeof(hash_json), "null");
    } else {
        snprintf(hash_json, sizeof(hash_json), "\"%s\"", attempt->hashed_credential_id);
    }

    int written = snprintf(out_json, out_json_size,
            "{"
            "\"eventId\":\"%s_%08lu\","
            "\"nodeId\":\"%s\","
            "\"roomId\":\"%s\","
            "\"eventType\":\"access.attempt\","
            "\"observedAtEpochMs\":%lld,"
            "\"observedAtUptimeMs\":%lld,"
            "\"result\":\"%s\","
            "\"credential\":{\"kind\":\"%s\",\"hashedEnrollmentId\":%s,"
            "\"rawTemplateStored\":false,\"rawUidStored\":false},"
            "\"confidence\":%d,"
            "\"actuator\":{\"kind\":\"door_lock_relay\",\"commandedState\":\"%s\"}"
            "}",
            config.node_id,
            attempt->sequence,
            config.node_id,
            config.room_id,
            attempt->observed_at_epoch_ms,
            attempt->observed_at_uptime_ms,
            result,
            kind,
            hash_json,
            attempt->confidence,
            commanded_state);
    /* Wipe before every return past the declaration: the struct holds the
     * NVS auth_key and Wi-Fi passphrase. Early returns above precede the
     * declaration and touch no secrets. */
    secure_clear(&config, sizeof(config));
    return written > 0 && (size_t)written < out_json_size;
}
