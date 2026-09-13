#include "pairing_fsm.h"
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_system.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#define TAG "PAIRING_FSM"
#else
#include <openssl/rand.h>
#endif

static pairing_state_t s_state = PAIRING_STATE_IDLE;
static uint8_t s_oob_secret[PROV_SEAL_OOB_LEN];
static int64_t s_start_time_ms = 0;
static pairing_callbacks_t s_callbacks = {0};

void pairing_fsm_init(const pairing_callbacks_t *callbacks)
{
    if (callbacks != NULL) {
        s_callbacks = *callbacks;
    } else {
        memset(&s_callbacks, 0, sizeof(s_callbacks));
    }

    /* Registering callbacks must never destroy a live pairing window. The BLE
     * Mesh handler calls this from a late task; cancelling here wiped the OOB
     * of a session that had already started and left the node advertising with
     * nothing to authenticate against. */
    if (s_state == PAIRING_STATE_ACTIVE) {
        return;
    }

    prov_seal_zeroize(s_oob_secret, sizeof(s_oob_secret));
    s_start_time_ms = 0;
    s_state = PAIRING_STATE_IDLE;
}

bool pairing_fsm_start(prov_node_type_t node_type, const char *node_id)
{
    if (node_id == NULL) {
        return false;
    }

    /* Fail closed when the handler has not registered its callbacks yet.
     * display_qr is the only channel that carries the OOB to the operator, and
     * enable_beacon is what installs it as the mesh Static OOB value. Starting
     * without them left the stack's zero-initialised static_val in place, so
     * the node advertised as provisionable with an all-zero secret while the
     * QR was silently discarded. */
    if (s_callbacks.display_qr == NULL || s_callbacks.enable_beacon == NULL) {
#ifdef ESP_PLATFORM
        ESP_LOGE(TAG, "pairing refused: display/beacon callbacks not registered");
#endif
        return false;
    }

    /* Wipe any previous secret before generating fresh one */
    prov_seal_zeroize(s_oob_secret, sizeof(s_oob_secret));

#ifdef ESP_PLATFORM
    esp_fill_random(s_oob_secret, sizeof(s_oob_secret));
    s_start_time_ms = esp_timer_get_time() / 1000;
#else
    if (RAND_bytes(s_oob_secret, sizeof(s_oob_secret)) != 1) {
        for (size_t i = 0; i < sizeof(s_oob_secret); i++) {
            s_oob_secret[i] = (uint8_t)(rand() & 0xFF);
        }
    }
    s_start_time_ms = 0;
#endif

    /* qr_buf holds the Base32 form of the Static OOB. It is wiped on every
     * exit path below, including the successful one: once the renderer has
     * copied it out, a stale copy on the task stack is just another place the
     * secret can be read from. */
    char qr_buf[PROV_QR_MAX_LEN + 1];
    if (!prov_qr_format(node_type, node_id, s_oob_secret, sizeof(s_oob_secret), qr_buf, sizeof(qr_buf))) {
        prov_seal_zeroize(s_oob_secret, sizeof(s_oob_secret));
        prov_seal_zeroize((uint8_t *)qr_buf, sizeof(qr_buf));
        return false;
    }

    s_state = PAIRING_STATE_ACTIVE;

    /*
     * Fail closed when the QR cannot be rendered. The display is the only
     * channel that carries the OOB to the operator, so enabling the beacon
     * anyway advertises the node as provisionable with a secret nobody can
     * read: the 120 s window burns down, the gateway sees a device it can
     * never authenticate against, and the operator gets no signal beyond one
     * log line. Abort instead and let the caller retry once the display is back.
     */
    if (!s_callbacks.display_qr(qr_buf)) {
        prov_seal_zeroize((uint8_t *)qr_buf, sizeof(qr_buf));
        prov_seal_zeroize(s_oob_secret, sizeof(s_oob_secret));
        s_start_time_ms = 0;
        s_state = PAIRING_STATE_IDLE;
#ifdef ESP_PLATFORM
        ESP_LOGE(TAG, "pairing aborted: QR could not be rendered, no beacon started");
#endif
        return false;
    }
    prov_seal_zeroize((uint8_t *)qr_buf, sizeof(qr_buf));

    s_callbacks.enable_beacon(s_oob_secret, sizeof(s_oob_secret), node_id);

#ifdef ESP_PLATFORM
    ESP_LOGI(TAG, "Pairing started for %s (120s window)", node_id);
#endif

    return true;
}

bool pairing_fsm_is_active(void)
{
    return s_state == PAIRING_STATE_ACTIVE;
}

bool pairing_fsm_get_oob(uint8_t *out_oob, size_t oob_size)
{
    if (s_state != PAIRING_STATE_ACTIVE || out_oob == NULL || oob_size < PROV_SEAL_OOB_LEN) {
        return false;
    }
    memcpy(out_oob, s_oob_secret, PROV_SEAL_OOB_LEN);
    return true;
}

void pairing_fsm_tick(int64_t now_ms)
{
    if (s_state != PAIRING_STATE_ACTIVE) {
        return;
    }

    if (now_ms - s_start_time_ms >= PAIRING_TIMEOUT_MS) {
#ifdef ESP_PLATFORM
        ESP_LOGW(TAG, "Pairing timeout (120s expired) -> cancelling session");
#endif
        pairing_fsm_cancel();
    }
}

void pairing_fsm_cancel(void)
{
    prov_seal_zeroize(s_oob_secret, sizeof(s_oob_secret));
    s_start_time_ms = 0;
    s_state = PAIRING_STATE_IDLE;

    if (s_callbacks.disable_beacon != NULL) {
        s_callbacks.disable_beacon();
    }

    if (s_callbacks.restore_display != NULL) {
        s_callbacks.restore_display();
    }
}

void pairing_fsm_complete(void)
{
    /* Wipe OOB immediately after provisioning configuration is accepted */
    prov_seal_zeroize(s_oob_secret, sizeof(s_oob_secret));
    s_state = PAIRING_STATE_APPLYING;

    if (s_callbacks.disable_beacon != NULL) {
        s_callbacks.disable_beacon();
    }

    if (s_callbacks.restore_display != NULL) {
        s_callbacks.restore_display();
    }
}

pairing_state_t pairing_fsm_get_state(void)
{
    return s_state;
}
