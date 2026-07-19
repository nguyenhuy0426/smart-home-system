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
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

#define TAG "BLE_MESH_HANDLER"

#define CID_ESP 0x02E5
#define ESP_BLE_MESH_VND_MODEL_ID_SERVER 0x0001

#define ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG ESP_BLE_MESH_MODEL_OP_3(0x01, CID_ESP)
#define ESP_BLE_MESH_VND_MODEL_OP_STATUS     ESP_BLE_MESH_MODEL_OP_3(0x02, CID_ESP)
#define PROVISIONING_JOB_MAX_BYTES 512U
#define PROVISIONING_TASK_STACK 6144U
#define PROVISIONING_TASK_PRIORITY 5U

static uint8_t dev_uuid[16] = {0xdd, 0xdd};
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_is_provisioned = false;
static bool s_is_ready = false;
static bool s_btdm_memory_released;
static TaskHandle_t s_provisioning_task;
static bool s_provisioning_job_pending;
static ble_mesh_transition_callback_t s_transition_callback;
static void *s_transition_context;

typedef struct {
    uint8_t payload[PROVISIONING_JOB_MAX_BYTES];
    size_t length;
    esp_ble_mesh_model_t *model;
    esp_ble_mesh_msg_ctx_t context;
    bool precommitted_local_record;
} provisioning_job_t;

static provisioning_job_t s_provisioning_job;

static bool cleanup_host_controller_after_init_failure(void)
{
    bool clean = true;
    esp_bluedroid_status_t host = esp_bluedroid_get_status();
    if (host == ESP_BLUEDROID_STATUS_ENABLED) {
        esp_err_t error = esp_bluedroid_disable();
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "Bluedroid failure-cleanup disable failed: %s (%d)",
                     esp_err_to_name(error), (int)error);
            clean = false;
        }
        host = esp_bluedroid_get_status();
    }
    if (host == ESP_BLUEDROID_STATUS_INITIALIZED) {
        esp_err_t error = esp_bluedroid_deinit();
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "Bluedroid failure-cleanup deinit failed: %s (%d)",
                     esp_err_to_name(error), (int)error);
            clean = false;
        }
    }

    esp_bt_controller_status_t controller = esp_bt_controller_get_status();
    if (controller == ESP_BT_CONTROLLER_STATUS_ENABLED) {
        esp_err_t error = esp_bt_controller_disable();
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "BT controller failure-cleanup disable failed: %s (%d)",
                     esp_err_to_name(error), (int)error);
            clean = false;
        }
        controller = esp_bt_controller_get_status();
    }
    if (controller == ESP_BT_CONTROLLER_STATUS_INITED) {
        esp_err_t error = esp_bt_controller_deinit();
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "BT controller failure-cleanup deinit failed: %s (%d)",
                     esp_err_to_name(error), (int)error);
            clean = false;
        }
    }
    return clean;
}

static void set_mesh_state(bool ready, bool provisioned)
{
    portENTER_CRITICAL(&s_state_lock);
    s_is_ready = ready;
    s_is_provisioned = provisioned;
    portEXIT_CRITICAL(&s_state_lock);
}

static void set_mesh_ready(bool ready)
{
    portENTER_CRITICAL(&s_state_lock);
    s_is_ready = ready;
    portEXIT_CRITICAL(&s_state_lock);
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

static esp_ble_mesh_model_t root_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&config_server),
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

static void prov_callback(esp_ble_mesh_prov_cb_event_t event,
                                 esp_ble_mesh_prov_cb_param_t *param)
{
    switch (event) {
    case ESP_BLE_MESH_PROV_REGISTER_COMP_EVT:
        if (param->prov_register_comp.err_code != ESP_OK) {
            set_mesh_ready(false);
            ESP_LOGE(TAG,
                     "BLE Mesh composition registration failed: internal_error=%d; provisioning remains unavailable",
                     param->prov_register_comp.err_code);
            break;
        }
        {
            bool restored = esp_ble_mesh_node_is_provisioned();
            set_mesh_state(restored, restored);
            if (restored) {
                ESP_LOGI(TAG, "BLE Mesh restored an already-provisioned node");
                break;
            }
        }
        {
            esp_err_t err = esp_ble_mesh_node_prov_enable(
                    ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT);
            if (err != ESP_OK) {
                set_mesh_ready(false);
                ESP_LOGE(TAG,
                         "BLE provisioning enable request failed: %s (%d)",
                         esp_err_to_name(err), (int)err);
            } else {
                ESP_LOGI(TAG,
                         "BLE Mesh composition ready; provisioning enable request queued");
            }
        }
        break;
    case ESP_BLE_MESH_NODE_PROV_ENABLE_COMP_EVT:
        if (param->node_prov_enable_comp.err_code != ESP_OK) {
            set_mesh_ready(false);
            ESP_LOGE(TAG,
                     "BLE provisioning enable completion failed: internal_error=%d",
                     param->node_prov_enable_comp.err_code);
            break;
        }
        set_mesh_ready(true);
        ESP_LOGI(TAG, "Provisioning enabled. BLE Mesh Device UUID: ");
        esp_log_buffer_hex(TAG, dev_uuid, 16);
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
        set_mesh_state(true, true);
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "Node provisioning reset");
        set_mesh_state(false, false);
        break;
#if CONFIG_BLE_MESH_DEINIT
    case ESP_BLE_MESH_DEINIT_MESH_COMP_EVT:
        set_mesh_ready(false);
        if (param->deinit_mesh_comp.err_code != ESP_OK) {
            ESP_LOGE(TAG, "BLE Mesh deinit completion failed: internal_error=%d",
                     param->deinit_mesh_comp.err_code);
        } else {
            ESP_LOGI(TAG, "BLE Mesh deinit completed; persistent Mesh data preserved");
        }
        break;
#endif
    default:
        break;
    }
}

static void provisioning_task(void *context)
{
    (void)context;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 0U) continue;
        provisioning_job_t job;
        portENTER_CRITICAL(&s_state_lock);
        job = s_provisioning_job;
        portEXIT_CRITICAL(&s_state_lock);

        if (!job.precommitted_local_record) {
            app_config_t config;
            if (!provisioning_parse_config(job.payload, job.length, &config)) {
                ESP_LOGE(TAG, "Rejected malformed provisioning message (%u bytes)",
                         (unsigned)job.length);
                memset(&job, 0, sizeof(job));
                portENTER_CRITICAL(&s_state_lock);
                memset(&s_provisioning_job, 0, sizeof(s_provisioning_job));
                s_provisioning_job_pending = false;
                portEXIT_CRITICAL(&s_state_lock);
                continue;
            }
            ESP_LOGI(TAG,
                     "Validated bounded camera configuration; sensitive fields omitted");
            if (!nvs_config_save(&config)) {
                ESP_LOGE(TAG, "Failed to save provisioning configuration to NVS");
                memset(&config, 0, sizeof(config));
                memset(&job, 0, sizeof(job));
                portENTER_CRITICAL(&s_state_lock);
                memset(&s_provisioning_job, 0, sizeof(s_provisioning_job));
                s_provisioning_job_pending = false;
                portEXIT_CRITICAL(&s_state_lock);
                continue;
            }
            memset(&config, 0, sizeof(config));
            uint8_t status = 0;
            esp_err_t error = esp_ble_mesh_server_model_send_msg(job.model,
                    &job.context, ESP_BLE_MESH_VND_MODEL_OP_STATUS,
                    sizeof(status), &status);
            if (error != ESP_OK) {
                ESP_LOGE(TAG, "Provisioning confirmation send failed: %s (%d)",
                         esp_err_to_name(error), (int)error);
            } else {
                ESP_LOGI(TAG,
                         "Provisioning record committed and confirmation queued");
            }
        } else {
            ESP_LOGI(TAG,
                     "Authorized local NVS record queued after real BLE readiness; sensitive fields omitted");
        }
        uint32_t transition_delay_ms =
                job.precommitted_local_record ? 250U : 1500U;
        memset(&job, 0, sizeof(job));
        /* This application task may delay; the BLE BTC callback never blocks. */
        vTaskDelay(pdMS_TO_TICKS(transition_delay_ms));
        bool transitioned = s_transition_callback != NULL &&
                s_transition_callback(s_transition_context);
        if (!transitioned) {
            ESP_LOGE(TAG,
                     "Same-boot BLE-to-Wi-Fi transition failed; bounded reboot selects exclusive Wi-Fi mode");
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }
        portENTER_CRITICAL(&s_state_lock);
        memset(&s_provisioning_job, 0, sizeof(s_provisioning_job));
        s_provisioning_job_pending = false;
        s_provisioning_task = NULL;
        portEXIT_CRITICAL(&s_state_lock);
        vTaskDelete(NULL);
    }
}

static void vnd_model_callback(esp_ble_mesh_model_cb_event_t event,
                                      esp_ble_mesh_model_cb_param_t *param)
{
    if (event != ESP_BLE_MESH_MODEL_OPERATION_EVT || param == NULL ||
            param->model_operation.opcode != ESP_BLE_MESH_VND_MODEL_OP_SET_CONFIG) {
        return;
    }
    size_t length = param->model_operation.length;
    if (length == 0U || length > sizeof(s_provisioning_job.payload) ||
            param->model_operation.msg == NULL ||
            param->model_operation.model == NULL ||
            param->model_operation.ctx == NULL || s_provisioning_task == NULL) {
        ESP_LOGE(TAG, "Rejected invalid provisioning callback payload length=%u",
                 (unsigned)length);
        return;
    }
    portENTER_CRITICAL(&s_state_lock);
    bool busy = s_provisioning_job_pending;
    if (!busy) {
        memcpy(s_provisioning_job.payload, param->model_operation.msg, length);
        s_provisioning_job.length = length;
        s_provisioning_job.model = param->model_operation.model;
        s_provisioning_job.context = *param->model_operation.ctx;
        s_provisioning_job.precommitted_local_record = false;
        s_provisioning_job_pending = true;
    }
    portEXIT_CRITICAL(&s_state_lock);
    if (busy) {
        ESP_LOGW(TAG, "Provisioning worker busy; bounded duplicate dropped");
        return;
    }
    xTaskNotifyGive(s_provisioning_task);
}

bool ble_mesh_handler_init(void)
{
    esp_err_t err;
    set_mesh_state(false, false);

    portENTER_CRITICAL(&s_state_lock);
    bool memory_released = s_btdm_memory_released;
    portEXIT_CRITICAL(&s_state_lock);
    if (memory_released) {
        ESP_LOGE(TAG,
                 "BLE initialization rejected: BTDM memory was irreversibly released for this boot");
        return false;
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    err = esp_bt_controller_init(&bt_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BT controller init failed: %s", esp_err_to_name(err));
        return false;
    }

    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BT controller enable failed: %s", esp_err_to_name(err));
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }

    err = esp_bluedroid_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err));
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }

    err = esp_bluedroid_enable();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err));
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }

    // Set device MAC address as UUID suffix to ensure uniqueness
    const uint8_t *mac = esp_bt_dev_get_address();
    if (mac) {
        memcpy(dev_uuid + 10, mac, 6);
    }

    err = esp_ble_mesh_register_prov_callback(prov_callback);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Provisioning callback registration failed: %s (%d)",
                 esp_err_to_name(err), (int)err);
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }
    err = esp_ble_mesh_register_custom_model_callback(vnd_model_callback);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Custom model callback registration failed: %s (%d)",
                 esp_err_to_name(err), (int)err);
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }
    if (s_provisioning_task == NULL && xTaskCreate(provisioning_task,
            "ble_config_worker", PROVISIONING_TASK_STACK, NULL,
            PROVISIONING_TASK_PRIORITY, &s_provisioning_task) != pdPASS) {
        s_provisioning_task = NULL;
        ESP_LOGE(TAG, "Could not create bounded BLE configuration worker");
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }

    err = esp_ble_mesh_init(&provision, &composition);
    if (err != ESP_OK) {
        vTaskDelete(s_provisioning_task);
        s_provisioning_task = NULL;
        ESP_LOGE(TAG, "BLE Mesh init failed: %s", esp_err_to_name(err));
        (void)cleanup_host_controller_after_init_failure();
        return false;
    }

    ESP_LOGI(TAG,
             "BLE Mesh initialization request accepted; awaiting composition completion before provisioning enable");
    return true;
}

bool ble_mesh_handler_shutdown(bool release_memory)
{
#if !CONFIG_BLE_MESH_DEINIT
    (void)release_memory;
    ESP_LOGE(TAG, "BLE Mesh shutdown unavailable: CONFIG_BLE_MESH_DEINIT=0");
    return false;
#else
    esp_ble_mesh_deinit_param_t mesh_param = {.erase_flash = false};
    esp_err_t error = esp_ble_mesh_deinit(&mesh_param);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "BLE Mesh deinit failed: %s (%d)",
                 esp_err_to_name(error), (int)error);
        return false;
    }
    set_mesh_ready(false);

    error = esp_bluedroid_disable();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Bluedroid disable failed: %s (%d)",
                 esp_err_to_name(error), (int)error);
        return false;
    }
    error = esp_bluedroid_deinit();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Bluedroid deinit failed: %s (%d)",
                 esp_err_to_name(error), (int)error);
        return false;
    }
    error = esp_bt_controller_disable();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "BT controller disable failed: %s (%d)",
                 esp_err_to_name(error), (int)error);
        return false;
    }
    error = esp_bt_controller_deinit();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "BT controller deinit failed: %s (%d)",
                 esp_err_to_name(error), (int)error);
        return false;
    }
    if (release_memory && !ble_mesh_handler_release_unused_memory()) return false;
    TaskHandle_t worker = NULL;
    portENTER_CRITICAL(&s_state_lock);
    if (s_provisioning_task != xTaskGetCurrentTaskHandle()) {
        worker = s_provisioning_task;
        s_provisioning_task = NULL;
        s_provisioning_job_pending = false;
        memset(&s_provisioning_job, 0, sizeof(s_provisioning_job));
    }
    portEXIT_CRITICAL(&s_state_lock);
    if (worker != NULL) vTaskDelete(worker);
    ESP_LOGI(TAG, "BLE lifecycle shutdown complete release_memory=%d", release_memory);
    return true;
#endif
}

bool ble_mesh_handler_release_unused_memory(void)
{
    portENTER_CRITICAL(&s_state_lock);
    bool already_released = s_btdm_memory_released;
    portEXIT_CRITICAL(&s_state_lock);
    if (already_released) return true;

    esp_bt_controller_status_t controller = esp_bt_controller_get_status();
    esp_bluedroid_status_t host = esp_bluedroid_get_status();
    if (controller != ESP_BT_CONTROLLER_STATUS_IDLE ||
            host != ESP_BLUEDROID_STATUS_UNINITIALIZED) {
        ESP_LOGE(TAG,
                 "BTDM release rejected: controller_status=%d bluedroid_status=%d; both must be inactive",
                 (int)controller, (int)host);
        return false;
    }

    esp_err_t error = esp_bt_mem_release(ESP_BT_MODE_BTDM);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Irreversible Bluetooth memory release failed: %s (%d)",
                 esp_err_to_name(error), (int)error);
        return false;
    }
    portENTER_CRITICAL(&s_state_lock);
    s_btdm_memory_released = true;
    portEXIT_CRITICAL(&s_state_lock);
    ESP_LOGW(TAG,
             "Bluetooth host/controller memory released; BLE cannot restart until reboot");
    return true;
}

bool ble_mesh_handler_memory_released(void)
{
    portENTER_CRITICAL(&s_state_lock);
    bool released = s_btdm_memory_released;
    portEXIT_CRITICAL(&s_state_lock);
    return released;
}

void ble_mesh_handler_set_transition_callback(
        ble_mesh_transition_callback_t callback, void *context)
{
    portENTER_CRITICAL(&s_state_lock);
    s_transition_callback = callback;
    s_transition_context = context;
    portEXIT_CRITICAL(&s_state_lock);
}

bool ble_mesh_handler_request_committed_transition(void)
{
    TaskHandle_t task;
    portENTER_CRITICAL(&s_state_lock);
    bool accepted = s_provisioning_task != NULL && s_is_ready &&
            !s_provisioning_job_pending;
    task = s_provisioning_task;
    if (accepted) {
        memset(&s_provisioning_job, 0, sizeof(s_provisioning_job));
        s_provisioning_job.precommitted_local_record = true;
        s_provisioning_job_pending = true;
    }
    portEXIT_CRITICAL(&s_state_lock);
    if (!accepted) return false;
    xTaskNotifyGive(task);
    return true;
}

bool ble_mesh_handler_is_provisioned(void)
{
    bool provisioned;
    ble_mesh_handler_get_state(NULL, &provisioned);
    return provisioned;
}

bool ble_mesh_handler_is_ready(void)
{
    bool ready;
    ble_mesh_handler_get_state(&ready, NULL);
    return ready;
}

void ble_mesh_handler_get_state(bool *ready, bool *provisioned)
{
    portENTER_CRITICAL(&s_state_lock);
    if (ready != NULL) *ready = s_is_ready;
    if (provisioned != NULL) *provisioned = s_is_provisioned;
    portEXIT_CRITICAL(&s_state_lock);
}
