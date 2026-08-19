#include <errno.h>
#include "access_status_link.h"
#include "access_status_rx.h"
#include "ble_mesh_handler.h"
#include "nvs_config.h"
#include "provisioning_parser.h"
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
#include <stdatomic.h>
#include <string.h>

#define TAG "BLE_MESH_HANDLER"

#define CID_ESP 0x02E5
#define ESP_BLE_MESH_VND_MODEL_ID_CLIENT 0x0000
#define ESP_BLE_MESH_VND_MODEL_ID_SERVER 0x0001

#define ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG ESP_BLE_MESH_MODEL_OP_3(0x01, CID_ESP)
#define ESP_BLE_MESH_VND_MODEL_OP_STATUS     ESP_BLE_MESH_MODEL_OP_3(0x02, CID_ESP)

static uint8_t dev_uuid[16] = {0xdd, 0xdd};
static bool s_is_provisioned = false;
static atomic_bool s_mesh_ready = ATOMIC_VAR_INIT(false);
static atomic_bool s_pb_adv_failed = ATOMIC_VAR_INIT(false);
static atomic_uint s_requested_bearers = ATOMIC_VAR_INIT(0);
static bool s_initialized;

static esp_ble_mesh_cfg_srv_t config_server = {
    .relay = ESP_BLE_MESH_RELAY_DISABLED,
    .beacon = ESP_BLE_MESH_BEACON_DISABLED,
    .friend_state = ESP_BLE_MESH_FRIEND_NOT_SUPPORTED,
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_ENABLED,
    .default_ttl = 7,
    .net_transmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .relay_retransmit = ESP_BLE_MESH_TRANSMIT(2, 20),
};

static esp_ble_mesh_model_t root_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&config_server),
};

static esp_ble_mesh_model_pub_t vnd_pub;
static esp_ble_mesh_model_op_t vnd_op[] = {
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG, 1),
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_STATUS, 1),
    ESP_BLE_MESH_MODEL_OP(ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS, ACCESS_STATUS_LINK_PAYLOAD_LEN),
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

static esp_err_t enable_provisioning_bearers(void)
{
    esp_ble_mesh_prov_bearer_t bearers =
            atomic_load(&s_pb_adv_failed)
            ? ESP_BLE_MESH_PROV_GATT
            : (ESP_BLE_MESH_PROV_ADV);
    atomic_store(&s_requested_bearers, (unsigned)bearers);
    ESP_LOGI(TAG, "enabling provisioning bearers PB-ADV=%d PB-GATT=%d",
            (bearers & ESP_BLE_MESH_PROV_ADV) != 0,
            (bearers & ESP_BLE_MESH_PROV_GATT) != 0);
    return esp_ble_mesh_node_prov_enable(bearers);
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
        atomic_store_explicit(&s_mesh_ready,
                param->node_prov_enable_comp.err_code == 0,
                memory_order_release);
        ESP_LOGI(TAG, "provisioning enable complete error=%d ready=%d",
                param->node_prov_enable_comp.err_code,
                atomic_load_explicit(&s_mesh_ready, memory_order_acquire));
        break;
    case ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT:
        ESP_LOGI(TAG, "Node provisioning complete. Address: 0x%04x", param->node_prov_complete.addr);
        s_is_provisioned = true;
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "Node provisioning reset");
        s_is_provisioned = false;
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
    case ESP_BLE_MESH_MODEL_SUBSCRIBE_GROUP_ADDR_COMP_EVT:
        ESP_LOGI(TAG, "PROV EVT: SUB_GROUP err=%d elem=0x%04x mod=0x%04x group=0x%04x",
                 param->model_sub_group_addr_comp.err_code,
                 param->model_sub_group_addr_comp.element_addr,
                 param->model_sub_group_addr_comp.model_id,
                 param->model_sub_group_addr_comp.group_addr);
        break;
    default:
        ESP_LOGI(TAG, "PROV EVT: event=%d", event);
        break;
    }
}

static void vnd_model_callback(esp_ble_mesh_model_cb_event_t event,
                                      esp_ble_mesh_model_cb_param_t *param)
{
    ESP_LOGI(TAG, "vnd_model_cb: event=%d opcode=0x%06x len=%u",
             event, (unsigned)param->model_operation.opcode, (unsigned)param->model_operation.length);
    if (event == ESP_BLE_MESH_MODEL_OPERATION_EVT) {
        if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS) {
            access_status_snapshot_t snapshot;
            if (access_status_link_decode_payload(param->model_operation.msg,
                    param->model_operation.length, &snapshot)) {
                int8_t rssi = param->model_operation.ctx ? param->model_operation.ctx->recv_rssi : 0;
                ESP_LOGI(TAG, "Decoded Access Status: seq=%u rfid=%d fpr=%d kpad=%d digits=%d rssi=%d",
                         snapshot.sequence, snapshot.rfid_state, snapshot.fingerprint_state,
                         snapshot.keypad_state, snapshot.keypad_digits, rssi);
                access_status_rx_feed(&snapshot, rssi);
            } else {
                ESP_LOGW(TAG, "Failed to decode access status payload (len=%u)", (unsigned)param->model_operation.length);
            }
        } else if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG) {
            ESP_LOGI(TAG, "Received custom configuration from Gateway.");
            
            app_config_t config;
            if (!provisioning_parse_config(param->model_operation.msg,
                    param->model_operation.length, &config)) {
                ESP_LOGE(TAG, "Rejected malformed provisioning message (%u bytes)",
                        (unsigned)param->model_operation.length);
                return;
            }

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

                // Delay to allow response packet to go out, then reboot to join WiFi
                vTaskDelay(pdMS_TO_TICKS(1500));
                esp_restart();
            } else {
                ESP_LOGE(TAG, "Failed to save configuration to NVS.");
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
static const uint8_t s_mesh_dev_key_sensor[16] = {
    0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
    0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20
};

#define SENSOR_NODE_ADDR 0x0003

#include "net.h"

extern int bt_mesh_scan_enable(void);

extern int bt_mesh_scan_enable(void);
extern void bt_mesh_rpl_reset(bool erase);

static void auto_provision_sensor_node(void)
{
    if (!esp_ble_mesh_node_is_provisioned()) {
        ESP_LOGI(TAG, "Executing Auto Self-Mesh Link Provisioning (addr=0x%04x)...", SENSOR_NODE_ADDR);
        bt_mesh_atomic_set_bit(bt_mesh.flags, BLE_MESH_NODE);
        int ret = bt_mesh_provision(s_mesh_net_key, 0, 0, 0, SENSOR_NODE_ADDR, s_mesh_dev_key_sensor);
        if (ret != 0 && ret != -EALREADY) {
            ESP_LOGW(TAG, "bt_mesh_provision returned %d", ret);
        }
    }
    ESP_LOGI(TAG, "Ensuring AppKey, Model Binding & Group Subscription for addr=0x%04x...", SENSOR_NODE_ADDR);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_err_t e1 = esp_ble_mesh_node_add_local_app_key(s_mesh_app_key, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_err_t e2 = esp_ble_mesh_node_bind_app_key_to_local_model(SENSOR_NODE_ADDR, CID_ESP, ESP_BLE_MESH_VND_MODEL_ID_SERVER, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_err_t e3 = esp_ble_mesh_model_subscribe_group_addr(SENSOR_NODE_ADDR, CID_ESP, ESP_BLE_MESH_VND_MODEL_ID_SERVER, ACCESS_STATUS_LINK_GROUP_ADDR);
    vTaskDelay(pdMS_TO_TICKS(150));
    bt_mesh_rpl_reset(true);
    int scan_err = bt_mesh_scan_enable();
    esp_ble_gap_set_device_name("SmartHome-EnvNode");
    esp_err_t ep1 = esp_ble_mesh_proxy_identity_enable();
    esp_err_t ep2 = esp_ble_mesh_proxy_gatt_enable();
    ESP_LOGI(TAG, "Sensor node add_app_key=%s bind_app_key=%s sub_group=%s scan_enable=%d proxy_id=%s proxy_gatt=%s",
             esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3), scan_err,
             esp_err_to_name(ep1), esp_err_to_name(ep2));
    s_is_provisioned = true;
    atomic_store_explicit(&s_mesh_ready, true, memory_order_release);
    ESP_LOGI(TAG, "Auto Self-Mesh Link ready (Subscribed to Group 0x%04X, Scanning ON, Proxy GATT ON)", ACCESS_STATUS_LINK_GROUP_ADDR);
}

void ble_mesh_handler_init(void)
{
    if (s_initialized) {
        if (atomic_load_explicit(&s_mesh_ready, memory_order_acquire)) return;
        if (enable_provisioning_bearers() != ESP_OK) {
            ESP_LOGW(TAG, "provisioning retry request was rejected");
        }
        return;
    }

    esp_err_t err;
    atomic_store_explicit(&s_mesh_ready, false, memory_order_release);

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    err = esp_bt_controller_init(&bt_cfg);
    if (err) {
        ESP_LOGE(TAG, "BT controller init failed: %s", esp_err_to_name(err));
        return;
    }

    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err) {
        ESP_LOGE(TAG, "BT controller enable failed: %s", esp_err_to_name(err));
        return;
    }

    err = esp_bluedroid_init();
    if (err) {
        ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err));
        return;
    }

    err = esp_bluedroid_enable();
    if (err) {
        ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err));
        return;
    }

    // Set device MAC address as UUID suffix to ensure uniqueness
    const uint8_t *mac = esp_bt_dev_get_address();
    if (mac) {
        memcpy(dev_uuid + 10, mac, 6);
    }

    esp_ble_mesh_register_prov_callback(prov_callback);
    esp_ble_mesh_register_custom_model_callback(vnd_model_callback);

    err = esp_ble_mesh_init(&provision, &composition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BLE Mesh init failed: %s", esp_err_to_name(err));
        return;
    }

    auto_provision_sensor_node();
    s_initialized = true;
}

bool ble_mesh_handler_is_provisioned(void)
{
    return s_is_provisioned;
}

bool ble_mesh_handler_is_ready(void)
{
    return atomic_load_explicit(&s_mesh_ready, memory_order_acquire);
}

void ble_mesh_handler_rpl_reset(void)
{
    bt_mesh_rpl_reset(true);
}
