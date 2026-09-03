#include <errno.h>
#include "access_status_link.h"
#include "mesh_address.h"
#include "mesh_prov_state.h"
#include "ble_mesh_handler.h"
#include "display_ssd1306.h"
#include "pairing_fsm.h"
#include "prov_seal.h"
#include "provisioning_parser.h"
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
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>

#define TAG "BLE_MESH_HANDLER"

#define CID_ESP MESH_VND_CID
#define ESP_BLE_MESH_VND_MODEL_ID_CLIENT 0x0000
#define ESP_BLE_MESH_VND_MODEL_ID_SERVER 0x0001

/* Numbers come from mesh_vendor_opcodes.h, which access_status_link.h also pulls in.
 * Defining them here a second time is what let 0x04 and 0x05 be handed out twice. */
#define ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG MESH_VND_OP(MESH_VND_OP_B0_SET_CONFIG)
#define ESP_BLE_MESH_VND_MODEL_OP_STATUS     MESH_VND_OP(MESH_VND_OP_B0_STATUS)
#define ESP_BLE_MESH_VND_MODEL_OP_RELAY_CTRL MESH_VND_OP(MESH_VND_OP_B0_RELAY_CTRL)
#define ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_CMD MESH_VND_OP(MESH_VND_OP_B0_KEYPAD_CMD)
/* MESH_VND_OP_B0_KEYPAD_ALT (0x0A) is reserved on both sides and deliberately
 * absent from vnd_op[]: an alias here without a matching op-table entry reads
 * like a handled opcode while the stack silently drops every such frame. */

static uint8_t dev_uuid[16] = {0xdd, 0xdd};
static uint8_t s_static_oob_val[PROV_SEAL_OOB_LEN];
static atomic_bool s_is_provisioned;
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
static atomic_bool s_stack_up;
static atomic_bool s_bearers_on;
static atomic_bool s_pb_adv_failed;
static atomic_uint s_requested_bearers;
static bool s_initialized;
static TaskHandle_t s_restart_task_handle;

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

/*
 * Provisioning Capabilities "OOB Type" bits (Mesh Profile Spec 3.10.1; the
 * stack's internal core/prov_common.h defines the positions as
 * PROV_STATIC_OOB_AVAILABLE = 0x00 and PROV_ONLY_OOB_AUTH_SUPPORT = 0x01,
 * but those headers are not part of the public API).
 */
#define PROV_OOB_TYPE_STATIC_AVAILABLE (BIT(0))
#define PROV_OOB_TYPE_ONLY_OOB_AUTH    (BIT(1))

static esp_ble_mesh_prov_t provision = {
    .uuid = dev_uuid,
    /*
     * Static OOB is mandatory, not optional. Without ONLY_OOB_AUTH_SUPPORT
     * the node advertises "no OOB required" in its Provisioning Capabilities
     * and the stack then accepts AUTH_METHOD_NO_OOB (AuthValue = 16 zero
     * bytes): a stock provisioner in BLE range completes pairing without
     * ever seeing the QR on the OLED, and the whole physical-presence design
     * (displayed Static OOB, prov_seal) is bypassed. Setting static_val alone
     * only makes the secret available; the oob_type bits are what force the
     * provisioner to authenticate with it.
     */
    .oob_type = PROV_OOB_TYPE_STATIC_AVAILABLE | PROV_OOB_TYPE_ONLY_OOB_AUTH,
    .static_val = s_static_oob_val,
    .static_val_len = sizeof(s_static_oob_val),
};

static bool pairing_display_qr_cb(const char *qr_text)
{
    /* Never log qr_text: it carries the Base32 Static OOB secret. Only the
     * outcome is reported, so a pairing window that silently shows nothing is
     * distinguishable from one the gateway simply has not scanned yet.
     *
     * Returning false makes pairing_fsm_start() abort the whole session: no
     * beacon is advertised with a secret the operator cannot read. */
    if (!display_ssd1306_show_qr(qr_text)) {
        ESP_LOGE(TAG, "Pairing QR could not be rendered; pairing not started "
                      "until the display recovers");
        return false;
    }
    ESP_LOGI(TAG, "Pairing QR rendered on display");
    return true;
}

static void pairing_restore_display_cb(void)
{
    display_ssd1306_clear();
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
        atomic_store(&s_bearers_on, enabled);
        ESP_LOGI(TAG, "provisioning enable complete error=%d ready=%d",
                param->node_prov_enable_comp.err_code,
                atomic_load(&s_bearers_on));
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
            atomic_store(&s_is_provisioned, false);
            atomic_store(&s_bearers_on, false);
            /* Drop the stack's record too, otherwise it persists to NVS and blocks
             * every later provisioning attempt. */
            esp_ble_mesh_node_local_reset();
            break;
        }
        ESP_LOGI(TAG, "Node provisioning complete. Address: 0x%04x", param->node_prov_complete.addr);
        atomic_store(&s_is_provisioned, true);
        atomic_store(&s_bearers_on, true);
        esp_ble_mesh_proxy_identity_enable();
        esp_ble_mesh_proxy_gatt_enable();
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "Node provisioning reset");
        atomic_store(&s_is_provisioned, false);
        atomic_store(&s_bearers_on, false);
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
        if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG) {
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

                if (s_restart_task_handle != NULL) {
                    xTaskNotifyGive(s_restart_task_handle);
                } else {
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    esp_restart();
                }
            } else {
                ESP_LOGE(TAG, "Failed to save configuration to NVS.");
                send_config_status(param, MESH_VND_CFG_STATUS_STORAGE_FAILED);
            }
        } else if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_RELAY_CTRL) {
            /* The access layer enforces the 1-byte min_len declared in vnd_op[],
             * but this branch must not depend on that: a future opcode-table edit
             * or a stack that delivers an empty payload would otherwise dereference
             * a NULL msg and panic the node -- a remote reset of the door. */
            if (param->model_operation.msg == NULL || param->model_operation.length < 1) {
                ESP_LOGW(TAG, "Dropped RELAY_CTRL with empty payload");
                return;
            }
            uint8_t ctrl = param->model_operation.msg[0];
            ESP_LOGI(TAG, "BLE Mesh received relay control=%u", ctrl);
            extern bool execute_virtual_command(const char *cmd);
            execute_virtual_command(ctrl == 1 ? "UNLOCK" : "LOCK");
        } else if (param->model_operation.opcode == ESP_BLE_MESH_VND_MODEL_OP_KEYPAD_CMD) {
            char cmd_buf[32] = {0};
            size_t len = param->model_operation.length < 31 ? param->model_operation.length : 31;
            if (len > 0 && param->model_operation.msg != NULL) {
                memcpy(cmd_buf, param->model_operation.msg, len);
                cmd_buf[len] = '\0';
                /* Never log cmd_buf: KEYPAD_CMD carries the same frames the
                 * physical keypad produces, so a master/door PIN ("*12345678#")
                 * would land verbatim in the serial console and in any log the
                 * gateway collects. Only the shape is reported. */
                ESP_LOGI(TAG, "BLE Mesh received keypad command len=%u shape=%s",
                        (unsigned)len, cmd_buf[0] == '*' ? "keypad-frame" : "control");
                extern bool execute_virtual_command(const char *cmd);
                execute_virtual_command(cmd_buf);
            }
        }
    }
}

bool ble_mesh_handler_init(bool app_config_present)
{
    esp_err_t err = ESP_OK;
    if (s_initialized) {
        /* Idempotent. Never enable provisioning bearers from here: see the note on
         * s_stack_up above. */
        return atomic_load(&s_stack_up);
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
        ESP_LOGE(TAG, "could not create provisioning restart worker");
        return false;
    }

    esp_bt_controller_status_t controller_status = esp_bt_controller_get_status();
    if (controller_status == ESP_BT_CONTROLLER_STATUS_IDLE) {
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
        atomic_store(&s_is_provisioned, false);
        atomic_store(&s_bearers_on, false);
        esp_err_t reset_err = esp_ble_mesh_node_local_reset();
        if (reset_err != ESP_OK) {
            ESP_LOGE(TAG, "mesh local reset failed: %s", esp_err_to_name(reset_err));
        }
        break;
    }
    case MESH_PROV_ACTION_KEEP:
        ESP_LOGI(TAG, "Node already provisioned in BLE Mesh");
        atomic_store(&s_is_provisioned, true);
        atomic_store(&s_bearers_on, true);
        esp_ble_mesh_proxy_identity_enable();
        esp_ble_mesh_proxy_gatt_enable();
        break;
    case MESH_PROV_ACTION_IDLE:
        ESP_LOGI(TAG, "Node unprovisioned. Awaiting pairing trigger.");
        atomic_store(&s_is_provisioned, false);
        atomic_store(&s_bearers_on, false);
        break;
    }

    atomic_store(&s_stack_up, true);
    s_initialized = true;
    return true;
}

bool ble_mesh_handler_is_provisioned(void)
{
    return atomic_load(&s_is_provisioned);
}

bool ble_mesh_handler_is_ready(void)
{
    return atomic_load(&s_stack_up);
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
