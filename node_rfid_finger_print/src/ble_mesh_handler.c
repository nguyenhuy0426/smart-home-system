#include <errno.h>
#include "access_status_link.h"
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
#include "esp_ble_mesh_local_data_operation_api.h"
#include "esp_ble_mesh_proxy_api.h"
#include "esp_gap_ble_api.h"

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
#define ESP_BLE_MESH_VND_MODEL_OP_RELAY_CTRL ESP_BLE_MESH_MODEL_OP_3(0x04, CID_ESP)
#define ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_CMD ESP_BLE_MESH_MODEL_OP_3(0x05, CID_ESP)
#define ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_ALT ESP_BLE_MESH_MODEL_OP_3(0x0A, CID_ESP)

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
            : (ESP_BLE_MESH_PROV_ADV);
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
    .beacon = ESP_BLE_MESH_BEACON_DISABLED,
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
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_STATUS, 1),
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS, ACCESS_STATUS_LINK_PAYLOAD_LEN),
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_RELAY_CTRL, 1),
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_CMD, 1),
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_ALT, 1),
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
        ESP_LOGI(TAG, "provisioning enable complete error=%d ready=%d",
                param->node_prov_enable_comp.err_code,
                atomic_load(&s_ready));
        break;
    case ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT:
        ESP_LOGI(TAG, "Node provisioning complete. Address: 0x%04x", param->node_prov_complete.addr);
        atomic_store(&s_is_provisioned, true);
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "Node provisioning reset");
        atomic_store(&s_is_provisioned, false);
        break;
    case ESP_BLE_MESH_NODE_ADD_LOCAL_APP_KEY_COMP_EVT:
        ESP_LOGI(TAG, "PROV EVT: ADD_LOCAL_APP_KEY err=%d app_idx=%d",
                 param->node_add_app_key_comp.err_code, param->node_add_app_key_comp.app_idx);
        break;
    case ESP_BLE_MESH_NODE_BIND_APP_KEY_TO_MODEL_COMP_EVT:
        ESP_LOGI(TAG, "PROV EVT: BIND_APP_KEY err=%d elem=0x%04x mod=0x%04x cid=0x%04x",
                 param->node_bind_app_key_to_model_comp.err_code,
                 param->node_bind_app_key_to_model_comp.element_addr,
                 param->node_bind_app_key_to_model_comp.model_id,
                 param->node_bind_app_key_to_model_comp.company_id);
        break;
    default:
        ESP_LOGI(TAG, "PROV EVT: event=%d", event);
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
        } else if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_RELAY_CTRL) {
            uint8_t ctrl = param->model_operation.msg[0];
            ESP_LOGI(TAG, "BLE Mesh received relay control=%u", ctrl);
            extern bool execute_virtual_command(const char *cmd);
            execute_virtual_command(ctrl == 1 ? "UNLOCK" : "LOCK");
        } else if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_CMD ||
                   param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_ALT) {
            char cmd_buf[32] = {0};
            size_t len = param->model_operation.length < 31 ? param->model_operation.length : 31;
            if (len > 0 && param->model_operation.msg != NULL) {
                memcpy(cmd_buf, param->model_operation.msg, len);
                cmd_buf[len] = '\0';
                ESP_LOGI(TAG, "BLE Mesh received keypad command='%s'", cmd_buf);
                extern bool execute_virtual_command(const char *cmd);
                execute_virtual_command(cmd_buf);
            }
        }
    }
}


extern int bt_mesh_provision(const uint8_t net_key[16], uint16_t net_idx,
                             uint8_t flags, uint32_t iv_index, uint16_t addr,
                             const uint8_t dev_key[16]);

static const uint8_t s_mesh_net_key[16] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00
};
static const uint8_t s_mesh_app_key[16] = {
    0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00, 0x11,
    0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99
};
static const uint8_t s_mesh_dev_key_rfid[16] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
    0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10
};

#define RFID_NODE_ADDR 0x0002

#include "net.h"

extern int bt_mesh_scan_enable(void);

static void auto_provision_node(void)
{
    if (!esp_ble_mesh_node_is_provisioned()) {
        ESP_LOGI(TAG, "Executing Auto Self-Mesh Link Provisioning (addr=0x%04x)...", RFID_NODE_ADDR);
        bt_mesh_atomic_set_bit(bt_mesh.flags, BLE_MESH_NODE);
        int ret = bt_mesh_provision(s_mesh_net_key, 0, 0, 0, RFID_NODE_ADDR, s_mesh_dev_key_rfid);
        if (ret != 0 && ret != -EALREADY) {
            ESP_LOGW(TAG, "bt_mesh_provision returned %d", ret);
        }
    }
    ESP_LOGI(TAG, "Ensuring AppKey & Model Binding for addr=0x%04x...", RFID_NODE_ADDR);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_err_t e1 = esp_ble_mesh_node_add_local_app_key(s_mesh_app_key, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_err_t e2 = esp_ble_mesh_node_bind_app_key_to_local_model(RFID_NODE_ADDR, CID_ESP, ESP_BLE_MESH_VND_MODEL_ID_SERVER, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    int scan_err = bt_mesh_scan_enable();
    ESP_LOGI(TAG, "RFID node add_app_key=%s bind_app_key=%s scan_enable=%d",
             esp_err_to_name(e1), esp_err_to_name(e2), scan_err);
    atomic_store(&s_is_provisioned, true);
    atomic_store(&s_ready, true);
    esp_ble_mesh_proxy_identity_enable();
    esp_ble_mesh_proxy_gatt_enable();
    ESP_LOGI(TAG, "Auto Self-Mesh Link ready (Publishing to Group 0x%04X, GATT Proxy Enabled)", ACCESS_STATUS_LINK_GROUP_ADDR);
}

bool ble_mesh_handler_init(void)
{
    esp_err_t err = ESP_OK;
    if (s_initialized) {
        if (atomic_load(&s_ready)) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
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

    esp_ble_gap_set_device_name("SmartHome-AccessNode");
    auto_provision_node();
    s_initialized = true;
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

bool ble_mesh_handler_publish_access_status(const uint8_t *payload, size_t length)
{
    if (!atomic_load(&s_is_provisioned) || payload == NULL || length == 0) {
        return false;
    }
    esp_ble_mesh_msg_ctx_t ctx = {
        .net_idx = 0,
        .app_idx = 0,
        .addr = ACCESS_STATUS_LINK_GROUP_ADDR,
        .send_ttl = 7,
        .send_rel = false,
    };
    esp_err_t err = esp_ble_mesh_server_model_send_msg(&vnd_models[0], &ctx,
            ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS, length, (uint8_t *)payload);
    ESP_LOGI(TAG, "publish_access_status: err=%s", esp_err_to_name(err));
    return (err == ESP_OK);
}
