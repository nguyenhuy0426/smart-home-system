#include "ble_mesh_handler.h"
#include "nvs_config.h"
#include "esp_log.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_ble_mesh_common_api.h"
#include "esp_ble_mesh_provisioning_api.h"
#include "esp_ble_mesh_networking_api.h"
#include "esp_ble_mesh_config_model_api.h"
#include "esp_ble_mesh_defs.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>

#define TAG "BLE_MESH_HANDLER"

#define CID_ESP 0x02E5
#define ESP_BLE_MESH_VND_MODEL_ID_CLIENT 0x0000
#define ESP_BLE_MESH_VND_MODEL_ID_SERVER 0x0001

#define ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG ESP_BLE_MESH_MODEL_OP_3(0x01, CID_ESP)
#define ESP_BLE_MESH_VND_MODEL_OP_STATUS     ESP_BLE_MESH_MODEL_OP_3(0x02, CID_ESP)

static uint8_t dev_uuid[16] = {0xdd, 0xdd};
static atomic_bool s_is_provisioned;
static atomic_bool s_ready;
static atomic_bool s_pb_adv_failed;
static atomic_uint s_requested_bearers;
static bool s_initialized;
static TaskHandle_t s_restart_task_handle;

static esp_err_t enable_provisioning_bearers(void)
{
    esp_ble_mesh_prov_bearer_t bearers = atomic_load(&s_pb_adv_failed)
            ? ESP_BLE_MESH_PROV_GATT
            : (ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT);
    atomic_store(&s_requested_bearers, (unsigned)bearers);
    ESP_LOGI(TAG, "enabling provisioning bearers PB-ADV=%d PB-GATT=%d",
            (bearers & ESP_BLE_MESH_PROV_ADV) != 0,
            (bearers & ESP_BLE_MESH_PROV_GATT) != 0);
    return esp_ble_mesh_node_prov_enable(bearers);
}

static void provisioned_restart_task(void *context)
{
    (void)context;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        ESP_LOGI(TAG, "provisioning response sent; controlled restart in 1500 ms");
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
    }
}

static esp_ble_mesh_cfg_srv_t config_server = {
    .relay = ESP_BLE_MESH_RELAY_DISABLED,
    .beacon = ESP_BLE_MESH_BEACON_ENABLED,
    .friend_state = ESP_BLE_MESH_FRIEND_NOT_SUPPORTED,
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_ENABLED,
    .default_ttl = 7,
    .net_transmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .relay_retransmit = ESP_BLE_MESH_TRANSMIT(2, 20),
};

static esp_ble_mesh_client_t config_client;
static esp_ble_mesh_model_t root_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&config_server),
    ESP_BLE_MESH_MODEL_CFG_CLI(&config_client),
};

static esp_ble_mesh_model_pub_t vnd_pub;
static esp_ble_mesh_model_op_t vnd_op[] = {
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG, 1),
    ESP_BLE_MESH_MODEL_OP_END,
};

static esp_ble_mesh_model_t vnd_models[] = {
    ESP_BLE_MESH_VENDOR_MODEL(CID_ESP, ESP_BLE_MESH_VND_MODEL_ID_SERVER, vnd_op, &vnd_pub, NULL),
};

static esp_ble_mesh_elem_t elements[] = {
    ESP_BLE_MESH_ELEMENT(0, root_models, vnd_models),
};

static esp_ble_mesh_comp_t composition = {
    .cid = CID_ESP,
    .elements = elements,
    .element_count = ARRAY_SIZE(elements),
};

static esp_ble_mesh_prov_t provision = {
    .uuid = dev_uuid,
};

static bool parse_bounded_field(const uint8_t **cursor,
                                size_t *remaining,
                                char *destination,
                                size_t destination_size,
                                bool allow_empty)
{
    if (cursor == NULL || *cursor == NULL || remaining == NULL ||
            destination == NULL || destination_size == 0) return false;
    const uint8_t *terminator = memchr(*cursor, '\0', *remaining);
    if (terminator == NULL) return false;
    size_t length = (size_t)(terminator - *cursor);
    if ((!allow_empty && length == 0) || length >= destination_size) return false;
    memcpy(destination, *cursor, length);
    destination[length] = '\0';
    size_t consumed = length + 1;
    *cursor += consumed;
    *remaining -= consumed;
    return true;
}

static bool is_identifier(const char *value)
{
    if (value == NULL || value[0] == '\0') return false;
    for (size_t i = 0; value[i] != '\0'; i++) {
        char c = value[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

static void prov_callback(esp_ble_mesh_prov_cb_event_t event,
                                 esp_ble_mesh_prov_cb_param_t *param)
{
    switch (event) {
    case ESP_BLE_MESH_NODE_PROV_ENABLE_COMP_EVT:
        if (param->node_prov_enable_comp.err_code != 0 &&
                (atomic_load(&s_requested_bearers) & ESP_BLE_MESH_PROV_ADV) != 0) {
            atomic_store(&s_pb_adv_failed, true);
            ESP_LOGW(TAG, "PB-ADV enable failed; next bounded retry will use PB-GATT only");
        }
        atomic_store(&s_ready, param->node_prov_enable_comp.err_code == 0);
        ESP_LOGI(TAG, "provisioning enable complete error=%d ready=%d bearers=0x%x",
                param->node_prov_enable_comp.err_code, atomic_load(&s_ready),
                atomic_load(&s_requested_bearers));
        break;
    case ESP_BLE_MESH_NODE_PROV_LINK_OPEN_EVT:
        ESP_LOGI(TAG, "Provisioning link opened via %s",
                 param->node_prov_link_open.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        break;
    case ESP_BLE_MESH_NODE_PROV_LINK_CLOSE_EVT:
        ESP_LOGI(TAG, "Provisioning link closed");
        break;
    case ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT:
        ESP_LOGI(TAG, "Node provisioning complete. Address: 0x%04x", param->node_prov_complete.addr);
        atomic_store(&s_is_provisioned, true);
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "Node provisioning reset");
        atomic_store(&s_is_provisioned, false);
        atomic_store(&s_ready, false);
        break;
    default:
        break;
    }
}

static void vnd_model_callback(esp_ble_mesh_model_cb_event_t event,
                                      esp_ble_mesh_model_cb_param_t *param)
{
    if (event == ESP_BLE_MESH_MODEL_OPERATION_EVT) {
        if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG) {
            ESP_LOGI(TAG, "Received custom configuration from Gateway.");
            
            // Format: SSID\0PASSWORD\0GATEWAY_IP\0NODE_ID\0ROOM_ID\0AUTH_KEY\0
            const uint8_t *cursor = param->model_operation.msg;
            size_t remaining = param->model_operation.length;

            if (cursor == NULL || remaining < 5) {
                ESP_LOGE(TAG, "Invalid configuration packet length: %u", (unsigned)remaining);
                return;
            }

            app_config_t config;
            memset(&config, 0, sizeof(config));

            bool parsed = parse_bounded_field(&cursor, &remaining,
                    config.wifi_ssid, sizeof(config.wifi_ssid), false) &&
                    parse_bounded_field(&cursor, &remaining,
                            config.wifi_pass, sizeof(config.wifi_pass), true) &&
                    parse_bounded_field(&cursor, &remaining,
                            config.gateway_ip, sizeof(config.gateway_ip), false) &&
                    parse_bounded_field(&cursor, &remaining,
                            config.node_id, sizeof(config.node_id), false) &&
                    parse_bounded_field(&cursor, &remaining,
                            config.room_id, sizeof(config.room_id), false) &&
                    parse_bounded_field(&cursor, &remaining,
                            config.auth_key, sizeof(config.auth_key), false);
            struct in_addr gateway_address;
            if (!parsed || remaining != 0 ||
                    inet_aton(config.gateway_ip, &gateway_address) == 0 ||
                    !is_identifier(config.node_id) || !is_identifier(config.room_id) ||
                    strlen(config.auth_key) < 32) {
                ESP_LOGE(TAG, "Rejected malformed provisioning configuration");
                return;
            }

            config.provisioned = 1;

            ESP_LOGI(TAG, "Parsed config -> SSID: %s, Gateway IP: %s, Node ID: %s, Room: %s",
                     config.wifi_ssid, config.gateway_ip, config.node_id, config.room_id);

            // Save to NVS
            if (nvs_config_save(&config)) {
                ESP_LOGI(TAG, "Config saved. Sending confirmation response...");
                
                // Respond to Gateway
                uint8_t status = 0; // SUCCESS
                esp_ble_mesh_server_model_send_msg(param->model_operation.model,
                                                   param->model_operation.ctx,
                                                   ESP_BLE_MESH_VND_MODEL_OP_STATUS,
                                                   sizeof(status), &status);

                if (s_restart_task_handle != NULL) {
                    xTaskNotifyGive(s_restart_task_handle);
                } else {
                    ESP_LOGE(TAG, "restart worker unavailable; configuration saved for next boot");
                }
            } else {
                ESP_LOGE(TAG, "Failed to save configuration to NVS.");
            }
        }
    }
}

bool ble_mesh_handler_init(void)
{
    esp_err_t err = ESP_OK;
    if (s_initialized) {
        if (atomic_load(&s_ready)) return true;
        err = enable_provisioning_bearers();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "provisioning re-enable failed: %s", esp_err_to_name(err));
            return false;
        }
        return true;
    }

    if (s_restart_task_handle == NULL &&
            xTaskCreate(provisioned_restart_task, "prov_restart", 3072, NULL, 3,
                    &s_restart_task_handle) != pdPASS) {
        ESP_LOGE(TAG, "could not create provisioning restart worker");
        return false;
    }

    esp_bt_controller_status_t controller_status = esp_bt_controller_get_status();
    if (controller_status == ESP_BT_CONTROLLER_STATUS_IDLE) {
        /* Match the BLE-only initialization sequence in the ESP-IDF 5.3.2
         * bundled Mesh examples.  S3 does not need the Classic BT memory and
         * releasing it before controller init also avoids retaining an
         * unnecessary controller mode allocation. */
        err = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "Classic BT memory release failed: %s", esp_err_to_name(err));
            return false;
        }
        esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
        err = esp_bt_controller_init(&bt_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "BT controller init failed: %s", esp_err_to_name(err));
            return false;
        }
        controller_status = esp_bt_controller_get_status();
    }
    if (controller_status == ESP_BT_CONTROLLER_STATUS_INITED) {
        err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "BT controller enable failed: %s", esp_err_to_name(err));
            return false;
        }
    }

    esp_bluedroid_status_t bluedroid_status = esp_bluedroid_get_status();
    if (bluedroid_status == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
        err = esp_bluedroid_init();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err));
            return false;
        }
        bluedroid_status = esp_bluedroid_get_status();
    }
    if (bluedroid_status == ESP_BLUEDROID_STATUS_INITIALIZED) {
        err = esp_bluedroid_enable();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err));
            return false;
        }
    }

    // Set device MAC address as UUID suffix to ensure uniqueness
    const uint8_t *mac = esp_bt_dev_get_address();
    if (mac) {
        memcpy(dev_uuid + 10, mac, 6);
    }

    err = esp_ble_mesh_register_prov_callback(prov_callback);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "provisioning callback registration failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_ble_mesh_register_custom_model_callback(vnd_model_callback);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "vendor callback registration failed: %s", esp_err_to_name(err));
        return false;
    }

    err = esp_ble_mesh_init(&provision, &composition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BLE Mesh init failed: %s", esp_err_to_name(err));
        return false;
    }

    /* Mesh settings live in ESP-BLE-MESH's own NVS records, independently of
     * the application's network configuration namespace.  On a warm firmware
     * update esp_ble_mesh_init() can therefore restore a provisioned node and
     * resume scanning before this handler runs.  Do not try to enable the
     * unprovisioned bearers in that state: the controller correctly rejects a
     * second LE Set Scan Parameters command while scanning is active. */
    bool restored_provisioned = esp_ble_mesh_node_is_provisioned();
    atomic_store(&s_is_provisioned, restored_provisioned);
    if (restored_provisioned) {
        atomic_store(&s_ready, true);
        s_initialized = true;
        ESP_LOGI(TAG, "BLE Mesh restored provisioned node; provisioning bearers not re-enabled");
        return true;
    }

    err = enable_provisioning_bearers();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "provisioning enable failed: %s", esp_err_to_name(err));
        return false;
    }
    s_initialized = true;
    ESP_LOGI(TAG, "BLE Mesh initialized asynchronously on controller/Bluedroid core 0");
    return true;
}

bool ble_mesh_handler_is_provisioned(void)
{
    return atomic_load(&s_is_provisioned);
}

bool ble_mesh_handler_is_ready(void)
{
    return atomic_load(&s_ready);
}
