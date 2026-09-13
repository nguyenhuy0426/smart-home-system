#include <errno.h>
#include "access_status_link.h"
#include "mesh_address.h"
#include "mesh_prov_state.h"
#include "access_status_rx.h"
#include "ble_mesh_handler.h"
#include "display_st7789.h"
#include "pairing_fsm.h"
#include "prov_seal.h"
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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

#define TAG "BLE_MESH_HANDLER"

#define CID_ESP MESH_VND_CID
#define ESP_BLE_MESH_VND_MODEL_ID_CLIENT 0x0000
#define ESP_BLE_MESH_VND_MODEL_ID_SERVER 0x0001

/* Numbers come from mesh_vendor_opcodes.h -- see the collision note in that file. */
#define ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG MESH_VND_OP(MESH_VND_OP_B0_SET_CONFIG)
#define ESP_BLE_MESH_VND_MODEL_OP_STATUS     MESH_VND_OP(MESH_VND_OP_B0_STATUS)

static uint8_t dev_uuid[16] = {0xdd, 0xdd};
static uint8_t s_static_oob_val[PROV_SEAL_OOB_LEN];
static bool s_is_provisioned = false;
/*
 * Two independent facts, deliberately kept apart.
 *
 * s_stack_up   -- esp_ble_mesh_init() succeeded and the callbacks are registered, so
 *                 the node can send and receive. This is what ble_mesh_handler_is_ready()
 *                 reports and what the startup supervisor waits for.
 * s_bearers_on -- PB-ADV / PB-GATT are currently advertising for provisioning. This is
 *                 only ever true inside a pairing window opened by the pairing FSM,
 *                 which is the only place a real Static OOB value exists.
 *
 * They used to be one flag, and ble_mesh_handler_init() re-enabled the provisioning
 * bearers on every re-entry to try to make it true. On an unprovisioned node that made
 * the node advertise as provisionable while s_static_oob_val was still all zeroes --
 * an attacker who guessed the (constant, known) zero OOB could provision it. Bearers
 * are now enabled exclusively by pairing_enable_beacon_cb(), which always has the real
 * secret from the QR.
 */
static atomic_bool s_stack_up = ATOMIC_VAR_INIT(false);
static atomic_bool s_bearers_on = ATOMIC_VAR_INIT(false);
static atomic_bool s_pb_adv_failed = ATOMIC_VAR_INIT(false);
static atomic_uint s_requested_bearers = ATOMIC_VAR_INIT(0);
static bool s_initialized;
static TaskHandle_t s_restart_task_handle;

/*
 * Waits off the BLE Mesh stack task so the SET_CONFIG acknowledgement has time to go
 * out on the proxy link before the node reboots into its newly provisioned Wi-Fi.
 */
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
    .static_val = s_static_oob_val,
    .static_val_len = sizeof(s_static_oob_val),
};

/*
 * The AOSP gateway provisions through the Nordic Android Mesh SDK, which speaks
 * PB-GATT only: it finds a node by the Mesh Provisioning Service (0x1827)
 * service data and runs provisioning over a GATT link. A PB-ADV-only build
 * emits just the Unprovisioned Device Beacon (AD type 0x2B), which carries no
 * 16-bit service UUID, so the gateway's ScanFilter never matches and the
 * pairing window expires with the node never having been seen -- with no error
 * anywhere, because esp_ble_mesh_node_prov_enable() silently masks off bearers
 * the build does not support and still returns ESP_OK. Fail the build instead
 * of shipping a node that can never be paired.
 */
#if !defined(CONFIG_BLE_MESH_PB_GATT)
#error "CONFIG_BLE_MESH_PB_GATT=y is required: the gateway provisioner is PB-GATT only"
#endif

static esp_err_t enable_provisioning_bearers(void)
{
    esp_ble_mesh_prov_bearer_t bearers =
            atomic_load(&s_pb_adv_failed)
            ? ESP_BLE_MESH_PROV_GATT
            : (ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT);
    atomic_store(&s_requested_bearers, (unsigned)bearers);
    ESP_LOGI(TAG, "enabling provisioning bearers PB-ADV=%d PB-GATT=%d",
            (bearers & ESP_BLE_MESH_PROV_ADV) != 0,
            (bearers & ESP_BLE_MESH_PROV_GATT) != 0);
    return esp_ble_mesh_node_prov_enable(bearers);
}

static bool pairing_display_qr_cb(const char *qr_text)
{
    /* Never log qr_text: it carries the Base32 Static OOB secret. Only the
     * outcome is reported, so a pairing window that silently shows nothing is
     * distinguishable from one the gateway simply has not scanned yet.
     *
     * Returning false makes pairing_fsm_start() abort the whole session: no
     * beacon is advertised with a secret the operator cannot read. */
    if (!display_st7789_show_qr(qr_text)) {
        ESP_LOGE(TAG, "Pairing QR could not be rendered; pairing not started "
                      "until the display recovers");
        return false;
    }
    ESP_LOGI(TAG, "Pairing QR rendered on display");
    return true;
}

static void pairing_restore_display_cb(void)
{
    /* Sensor pipeline will redraw standard display on next telemetry tick */
}

static void pairing_enable_beacon_cb(const uint8_t *oob, size_t oob_len, const char *node_id)
{
    if (node_id != NULL && node_id[0] != '\0') {
        /* Advertised as the unprovisioned device name so the gateway can match the
         * NODEID it decoded from the QR. Not a secret: the QR already shows it. */
        esp_ble_mesh_set_unprovisioned_device_name(node_id);
    }
    if (oob != NULL && oob_len >= sizeof(s_static_oob_val)) {
        memcpy(s_static_oob_val, oob, sizeof(s_static_oob_val));
        provision.static_val = s_static_oob_val;
        provision.static_val_len = sizeof(s_static_oob_val);
    }
    enable_provisioning_bearers();
    esp_ble_mesh_proxy_gatt_enable();
}

static void pairing_disable_beacon_cb(void)
{
    prov_seal_zeroize(s_static_oob_val, sizeof(s_static_oob_val));
    esp_ble_mesh_node_prov_disable(ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT);
}

static void prov_callback(esp_ble_mesh_prov_cb_event_t event,
                          esp_ble_mesh_prov_cb_param_t *param)
{
    switch (event) {
    case ESP_BLE_MESH_NODE_PROV_ENABLE_COMP_EVT: {
        /* -EALREADY means the bearers are enabled already, which is the state we
         * wanted. Counting it as a failure permanently latched s_pb_adv_failed and
         * downgraded the node to PB-GATT only for the rest of its uptime. */
        bool enabled = param->node_prov_enable_comp.err_code == 0
                || param->node_prov_enable_comp.err_code == -EALREADY;
        if (!enabled && (atomic_load(&s_requested_bearers) & ESP_BLE_MESH_PROV_ADV) != 0) {
            atomic_store(&s_pb_adv_failed, true);
            ESP_LOGW(TAG, "PB-ADV enable failed; next retry will use PB-GATT only");
        }
        atomic_store_explicit(&s_bearers_on, enabled, memory_order_release);
        ESP_LOGI(TAG, "provisioning enable complete error=%d ready=%d",
                param->node_prov_enable_comp.err_code,
                atomic_load_explicit(&s_bearers_on, memory_order_acquire));
        break;
    }
    case ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT:
        /* An address outside the unicast range (in practice 0x0000, "unassigned")
         * means provisioning did not really give us a usable identity. Publishing
         * from it still returns ESP_OK locally, but every peer drops the frame as
         * an invalid source, so the node looks healthy while being mute. Refuse to
         * come up provisioned instead of failing silently. */
        if (!mesh_addr_is_valid_unicast(param->node_prov_complete.addr)) {
            ESP_LOGE(TAG, "Provisioning reported address 0x%04x, which is not a valid "
                          "unicast address; discarding it and staying unprovisioned",
                     param->node_prov_complete.addr);
            s_is_provisioned = false;
            atomic_store_explicit(&s_bearers_on, false, memory_order_release);
            /* Drop the stack's record too, otherwise it persists to NVS and blocks
             * every later provisioning attempt. */
            esp_ble_mesh_node_local_reset();
            break;
        }
        ESP_LOGI(TAG, "Node provisioning complete. Address: 0x%04x", param->node_prov_complete.addr);
        s_is_provisioned = true;
        atomic_store_explicit(&s_bearers_on, true, memory_order_release);
        esp_ble_mesh_proxy_identity_enable();
        esp_ble_mesh_proxy_gatt_enable();
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "Node provisioning reset");
        s_is_provisioned = false;
        atomic_store_explicit(&s_bearers_on, false, memory_order_release);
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

/*
 * Answers a SET_CONFIG with a one-byte reason code.
 *
 * The reply must go out before pairing_fsm_complete()/esp_restart(): completing the
 * session tears the pairing window down, and the restart obviously ends the link.
 */
static void send_config_status(esp_ble_mesh_model_cb_param_t *param, uint8_t code)
{
    esp_err_t err = esp_ble_mesh_server_model_send_msg(param->model_operation.model,
                                                       param->model_operation.ctx,
                                                       ESP_BLE_MESH_VND_MODEL_OP_STATUS,
                                                       sizeof(code), &code);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not send SET_CONFIG status 0x%02x: %s", code, esp_err_to_name(err));
    }
}

static void vnd_model_callback(esp_ble_mesh_model_cb_event_t event,
                               esp_ble_mesh_model_cb_param_t *param)
{
    if (event == ESP_BLE_MESH_MODEL_OPERATION_EVT) {
        if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_ACCESS_STATUS) {
            access_status_snapshot_t snapshot;
            if (access_status_link_decode_payload(param->model_operation.msg,
                    param->model_operation.length, &snapshot)) {
                int8_t rssi = param->model_operation.ctx ? param->model_operation.ctx->recv_rssi : 0;
                access_status_rx_feed(&snapshot, rssi);
            } else {
                ESP_LOGW(TAG, "Failed to decode access status payload (len=%u)", (unsigned)param->model_operation.length);
            }
        } else if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG) {
            ESP_LOGI(TAG, "Received OP_SET_CONFIG packet (%u bytes)", (unsigned)param->model_operation.length);
            
            const uint8_t *msg = param->model_operation.msg;
            size_t length = param->model_operation.length;

            if (msg == NULL || length < 1) {
                ESP_LOGE(TAG, "Empty OP_SET_CONFIG packet");
                send_config_status(param, MESH_VND_CFG_STATUS_BAD_VERSION);
                return;
            }

            if (msg[0] == 0x01) {
                ESP_LOGE(TAG, "Rejected deprecated unsealed plaintext config payload (v0.01)");
                send_config_status(param, MESH_VND_CFG_STATUS_BAD_VERSION);
                return;
            }

            if (msg[0] != PROV_SEAL_VERSION || length < PROV_SEAL_OVERHEAD) {
                ESP_LOGE(TAG, "Invalid sealed configuration version (0x%02x) or length (%u)", msg[0], (unsigned)length);
                send_config_status(param, MESH_VND_CFG_STATUS_BAD_VERSION);
                return;
            }

            uint8_t oob[PROV_SEAL_OOB_LEN];
            if (!pairing_fsm_get_oob(oob, sizeof(oob))) {
                ESP_LOGE(TAG, "OP_SET_CONFIG rejected: not in active pairing session");
                send_config_status(param, MESH_VND_CFG_STATUS_NOT_PAIRING);
                return;
            }

            uint8_t seal_key[PROV_SEAL_KEY_LEN];
            if (!prov_seal_derive_key(oob, sizeof(oob), dev_uuid, sizeof(dev_uuid), seal_key, sizeof(seal_key))) {
                prov_seal_zeroize(oob, sizeof(oob));
                ESP_LOGE(TAG, "Failed to derive seal key from OOB secret");
                send_config_status(param, MESH_VND_CFG_STATUS_DECRYPT_FAILED);
                return;
            }
            prov_seal_zeroize(oob, sizeof(oob));

            uint8_t plaintext_buf[256];
            size_t pt_len = 0;
            bool unsealed = prov_seal_open(seal_key, dev_uuid, sizeof(dev_uuid), msg, length,
                                           plaintext_buf, sizeof(plaintext_buf), &pt_len);
            prov_seal_zeroize(seal_key, sizeof(seal_key));

            if (!unsealed) {
                ESP_LOGE(TAG, "Failed to authenticate/decrypt sealed configuration (GCM tag mismatch)");
                send_config_status(param, MESH_VND_CFG_STATUS_DECRYPT_FAILED);
                return;
            }

            app_config_t config;
            if (!provisioning_parse_config(plaintext_buf, pt_len, &config)) {
                prov_seal_zeroize(plaintext_buf, sizeof(plaintext_buf));
                ESP_LOGE(TAG, "Rejected malformed provisioning configuration content");
                send_config_status(param, MESH_VND_CFG_STATUS_BAD_CONTENT);
                return;
            }
            prov_seal_zeroize(plaintext_buf, sizeof(plaintext_buf));

            config.provisioned = 1;

            ESP_LOGI(TAG, "Parsed valid sealed config -> Node ID: %s, Room: %s", config.node_id, config.room_id);

            if (nvs_config_save(&config)) {
                ESP_LOGI(TAG, "Config saved. Pairing completed successfully. Responding to Gateway...");

                /* Acknowledge first: pairing_fsm_complete() closes the pairing window
                 * and the restart that follows ends the proxy link. */
                send_config_status(param, MESH_VND_CFG_STATUS_OK);
                pairing_fsm_complete();

                /* The reboot delay must NOT run here. This callback executes on the
                 * BLE Mesh stack task; sleeping 1500 ms on it stalls the very task that
                 * has to transmit the STATUS reply we just queued, so the gateway saw
                 * nothing and timed out. Hand the delay to a dedicated worker. */
                if (s_restart_task_handle != NULL) {
                    xTaskNotifyGive(s_restart_task_handle);
                } else {
                    ESP_LOGW(TAG, "restart worker missing; rebooting from stack task");
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    esp_restart();
                }
            } else {
                ESP_LOGE(TAG, "Failed to save configuration to NVS.");
                send_config_status(param, MESH_VND_CFG_STATUS_STORAGE_FAILED);
            }
        }
    }
}

void ble_mesh_handler_init(bool app_config_present)
{
    if (s_initialized) {
        /* Idempotent. Never enable provisioning bearers from here: see the note on
         * s_stack_up above. */
        return;
    }

    /* Initialize pairing callbacks */
    pairing_callbacks_t cbs = {
        .display_qr = pairing_display_qr_cb,
        .restore_display = pairing_restore_display_cb,
        .enable_beacon = pairing_enable_beacon_cb,
        .disable_beacon = pairing_disable_beacon_cb,
    };
    pairing_fsm_init(&cbs);

    if (s_restart_task_handle == NULL &&
            xTaskCreate(provisioned_restart_task, "prov_restart", 3072, NULL, 3,
                    &s_restart_task_handle) != pdPASS) {
        /* Not fatal: the SET_CONFIG handler falls back to rebooting inline, which only
         * costs the acknowledgement. Mesh itself must still come up. */
        ESP_LOGE(TAG, "could not create provisioning restart worker");
        s_restart_task_handle = NULL;
    }

    esp_err_t err;
    atomic_store_explicit(&s_bearers_on, false, memory_order_release);

    /*
     * Every step below is guarded by the controller / Bluedroid status instead of being
     * called unconditionally. esp_bt_controller_init() and esp_bluedroid_init() return
     * ESP_ERR_INVALID_STATE when the stage is already done, so a retry after a partial
     * failure used to abort here and leave the node without BLE Mesh entirely.
     */
    esp_bt_controller_status_t controller_status = esp_bt_controller_get_status();
    if (controller_status == ESP_BT_CONTROLLER_STATUS_IDLE) {
        esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
        err = esp_bt_controller_init(&bt_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "BT controller init failed: %s", esp_err_to_name(err));
            return;
        }
        controller_status = esp_bt_controller_get_status();
    }
    if (controller_status == ESP_BT_CONTROLLER_STATUS_INITED) {
        err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "BT controller enable failed: %s", esp_err_to_name(err));
            return;
        }
    }

    esp_bluedroid_status_t bluedroid_status = esp_bluedroid_get_status();
    if (bluedroid_status == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
        err = esp_bluedroid_init();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err));
            return;
        }
        bluedroid_status = esp_bluedroid_get_status();
    }
    if (bluedroid_status == ESP_BLUEDROID_STATUS_INITIALIZED) {
        err = esp_bluedroid_enable();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err));
            return;
        }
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

    esp_ble_gap_set_device_name("SmartHome-EnvNode");

    /* The mesh stack and the application each keep a separate record of "this
     * node is commissioned", in separate NVS namespaces, written and cleared by
     * different code paths. Reconcile them before anything else runs; the rule
     * and the hardware failure behind it are in mesh_prov_state.h. */
    const uint16_t stack_addr = esp_ble_mesh_get_primary_element_address();
    switch (mesh_prov_decide(esp_ble_mesh_node_is_provisioned(),
                             mesh_addr_is_valid_unicast(stack_addr),
                             app_config_present)) {
    case MESH_PROV_ACTION_RESET: {
        ESP_LOGW(TAG, "Stored mesh provisioning is stale (address 0x%04x, app config %s); "
                      "resetting it so the node advertises for pairing again",
                 stack_addr, app_config_present ? "present" : "absent");
        s_is_provisioned = false;
        atomic_store_explicit(&s_bearers_on, false, memory_order_release);
        esp_err_t reset_err = esp_ble_mesh_node_local_reset();
        if (reset_err != ESP_OK) {
            ESP_LOGE(TAG, "mesh local reset failed: %s", esp_err_to_name(reset_err));
        }
        break;
    }
    case MESH_PROV_ACTION_KEEP:
        ESP_LOGI(TAG, "Node already provisioned in BLE Mesh");
        s_is_provisioned = true;
        atomic_store_explicit(&s_bearers_on, true, memory_order_release);
        esp_ble_mesh_proxy_identity_enable();
        esp_ble_mesh_proxy_gatt_enable();
        break;
    case MESH_PROV_ACTION_IDLE:
        ESP_LOGI(TAG, "Node unprovisioned. Awaiting pairing trigger.");
        s_is_provisioned = false;
        atomic_store_explicit(&s_bearers_on, false, memory_order_release);
        break;
    }

    atomic_store_explicit(&s_stack_up, true, memory_order_release);
    s_initialized = true;
}

bool ble_mesh_handler_is_provisioned(void)
{
    return s_is_provisioned;
}

bool ble_mesh_handler_is_ready(void)
{
    return atomic_load_explicit(&s_stack_up, memory_order_acquire);
}

void ble_mesh_handler_rpl_reset(void)
{
    /* Handled automatically by BLE Mesh stack */
}

