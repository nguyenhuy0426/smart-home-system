#ifndef NVS_CONFIG_H
#define NVS_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#include "storage_sink_policy.h"

/*
 * TODO_USER_CONFIG: all keys below must be provisioned into the NVS
 * namespace "storage" before the node will start (fail closed otherwise).
 * CSV template and flashing commands: smart_home/CONFIG_REQUIRED.md §4.3.
 */
#define NVS_KEY_WIFI_SSID      "wifi_ssid"
#define NVS_KEY_WIFI_PASS      "wifi_pass"
#define NVS_KEY_GATEWAY_IP     "gateway_ip"
#define NVS_KEY_GATEWAY_PORT   "gateway_port"
#define NVS_KEY_NODE_ID        "node_id"
#define NVS_KEY_ROOM_ID        "room_id"
#define NVS_KEY_SNAPSHOT_PORT  "snapshot_port"
#define NVS_KEY_RTSP_PORT      "rtsp_port"
#define NVS_KEY_AUTH_KEY       "auth_key"
#define NVS_KEY_PROVISIONED    "provisioned"
#define NVS_KEY_WIFI_NEW_SSID  "wifi_new_ssid"
#define NVS_KEY_WIFI_NEW_PASS  "wifi_new_pass"
#define NVS_KEY_SD_ENABLED     "sd_enabled"
#define NVS_KEY_SD_POLICY      "sd_policy"
#define NVS_KEY_SD_INTERVAL    "sd_interval"
#define NVS_KEY_SD_MAX_BYTES   "sd_max_bytes"
/* NVS keys are limited to 15 characters. These compact keys implement the
 * public settings sd_min_free_mib, sd_retention_mib,
 * sd_auto_format_on_full, and sd_format_failure_limit. */
#define NVS_KEY_SD_MIN_FREE_MIB "sd_min_free"
#define NVS_KEY_SD_RETENTION_MIB "sd_ret_mib"
#define NVS_KEY_SD_AUTO_FORMAT "sd_auto_fmt"
#define NVS_KEY_SD_FORMAT_FAILURE_LIMIT "sd_fmt_fail"
#define NVS_KEY_WEB_ENABLED    "web_enabled"
#define NVS_KEY_WEB_URL        "web_url"
#define NVS_KEY_WEB_AUTH       "web_auth"
#define NVS_KEY_WEB_AUTH_REF   "web_auth_ref"
#define NVS_KEY_WEB_TIMEOUT    "web_timeout"
#define NVS_KEY_WEB_INTERVAL   "web_interval"
#define NVS_KEY_WEB_REQ_MAX    "web_req_max"
#define NVS_KEY_WEB_RESP_MAX   "web_resp_max"

#define WIFI_SSID_MAX_BYTES     32U
#define WIFI_PASSWORD_MIN_BYTES 8U
#define WIFI_PASSWORD_MAX_BYTES 63U

typedef struct {
    char ssid[WIFI_SSID_MAX_BYTES + 1U];
    char password[WIFI_PASSWORD_MAX_BYTES + 2U];
} wifi_credentials_t;

typedef struct {
    char wifi_ssid[33];
    char wifi_pass[65];
    char gateway_ip[16];
    uint16_t gateway_port;
    char node_id[64];
    char room_id[64];
    uint16_t snapshot_port;
    uint16_t rtsp_port;
    char auth_key[65];
    uint8_t provisioned;
} app_config_t;

int nvs_config_init(void);
int nvs_config_load(app_config_t *config);
int nvs_config_save(const app_config_t *config);
int nvs_config_reset(void);
int nvs_config_load_wifi_credentials(wifi_credentials_t *credentials);
int nvs_config_load_auth_key(char *auth_key, size_t capacity);
int nvs_config_stage_wifi_credentials(const wifi_credentials_t *credentials);
int nvs_config_commit_staged_wifi_credentials(void);
int nvs_config_discard_staged_wifi_credentials(void);
int nvs_config_request_ble_boot(void);
int nvs_config_consume_ble_boot_request(int *local_commit_requested);
int nvs_config_load_storage_policies(sd_sink_policy_t *sd_policy,
                                     web_upload_policy_t *web_policy);

#endif /* NVS_CONFIG_H */
