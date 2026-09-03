/*
 * Host tests for the BOOT-button pairing trigger and the pairing FSM.
 *
 * Covers two release-blocking defects found on real hardware:
 *   1. pairing_fsm_start() ran before pairing_fsm_init(), so both callbacks
 *      were NULL. The QR was silently discarded and the mesh Static OOB stayed
 *      at 16 zero bytes while the node advertised as provisionable.
 *   2. pairing_fsm_init() unconditionally cancelled whatever session was
 *      running, zeroizing a live OOB.
 */
#include "pairing_button.h"
#include "pairing_fsm.h"
#include "prov_qr.h"
#include "prov_seal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ---------------- callback spies ---------------- */

static int s_display_calls;
static int s_beacon_calls;
static int s_disable_calls;
static int s_restore_calls;
static char s_last_qr[PROV_QR_MAX_LEN + 1];
static uint8_t s_last_oob[PROV_SEAL_OOB_LEN];
static char s_last_node_id[PROV_QR_MAX_NODEID_LEN + 1];

static bool s_display_should_fail;

static bool spy_display_qr(const char *qr_text)
{
    s_display_calls++;
    snprintf(s_last_qr, sizeof(s_last_qr), "%s", qr_text);
    return !s_display_should_fail;
}

static void spy_enable_beacon(const uint8_t *oob, size_t oob_len, const char *node_id)
{
    s_beacon_calls++;
    assert(oob_len == PROV_SEAL_OOB_LEN);
    memcpy(s_last_oob, oob, PROV_SEAL_OOB_LEN);
    snprintf(s_last_node_id, sizeof(s_last_node_id), "%s", node_id);
}

static void spy_disable_beacon(void) { s_disable_calls++; }
static void spy_restore_display(void) { s_restore_calls++; }

static const pairing_callbacks_t k_spy_callbacks = {
    .display_qr = spy_display_qr,
    .restore_display = spy_restore_display,
    .enable_beacon = spy_enable_beacon,
    .disable_beacon = spy_disable_beacon,
};

static void reset_spies(void)
{
    s_display_should_fail = false;
    s_display_calls = 0;
    s_beacon_calls = 0;
    s_disable_calls = 0;
    s_restore_calls = 0;
    memset(s_last_qr, 0, sizeof(s_last_qr));
    memset(s_last_oob, 0, sizeof(s_last_oob));
    memset(s_last_node_id, 0, sizeof(s_last_node_id));
}

static bool all_zero(const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (buf[i] != 0) return false;
    }
    return true;
}

/* ================= pairing_button ================= */

static void test_button_does_not_fire_before_hold_threshold(void)
{
    pairing_button_t button;
    pairing_button_init(&button);

    assert(!pairing_button_poll(&button, false, 0));   /* released: arms */
    assert(!pairing_button_poll(&button, true, 1000));
    for (int64_t t = 1000; t < 1000 + PAIRING_BUTTON_HOLD_MS; t += 100) {
        assert(!pairing_button_poll(&button, true, t));
    }
    printf("  [ok] no fire before %d ms of hold\n", PAIRING_BUTTON_HOLD_MS);
}

static void test_button_fires_once_at_hold_threshold(void)
{
    pairing_button_t button;
    pairing_button_init(&button);

    assert(!pairing_button_poll(&button, false, 0));
    assert(!pairing_button_poll(&button, true, 1000));
    assert(pairing_button_poll(&button, true, 1000 + PAIRING_BUTTON_HOLD_MS));
    printf("  [ok] fires exactly at the %d ms threshold\n", PAIRING_BUTTON_HOLD_MS);
}

static void test_button_stays_latched_while_held(void)
{
    pairing_button_t button;
    pairing_button_init(&button);

    assert(!pairing_button_poll(&button, false, 0));
    assert(!pairing_button_poll(&button, true, 1000));
    assert(pairing_button_poll(&button, true, 1000 + PAIRING_BUTTON_HOLD_MS));
    for (int64_t t = 1000 + PAIRING_BUTTON_HOLD_MS + 100; t < 60000; t += 100) {
        assert(!pairing_button_poll(&button, true, t));
    }
    printf("  [ok] one shot per hold, no repeat while still held\n");
}

static void test_button_rearms_after_release(void)
{
    pairing_button_t button;
    pairing_button_init(&button);

    assert(!pairing_button_poll(&button, false, 0));
    assert(!pairing_button_poll(&button, true, 1000));
    assert(pairing_button_poll(&button, true, 1000 + PAIRING_BUTTON_HOLD_MS));
    assert(!pairing_button_poll(&button, false, 20000));
    assert(!pairing_button_poll(&button, true, 21000));
    assert(pairing_button_poll(&button, true, 21000 + PAIRING_BUTTON_HOLD_MS));
    printf("  [ok] re-arms after release and fires again\n");
}

static void test_button_held_at_boot_never_fires_until_released(void)
{
    pairing_button_t button;
    pairing_button_init(&button);

    /* BOOT already held down when the task starts sampling. */
    for (int64_t t = 0; t < 60000; t += 100) {
        assert(!pairing_button_poll(&button, true, t));
    }
    /* Only after a release does the next hold count. */
    assert(!pairing_button_poll(&button, false, 60000));
    assert(!pairing_button_poll(&button, true, 61000));
    assert(pairing_button_poll(&button, true, 61000 + PAIRING_BUTTON_HOLD_MS));
    printf("  [ok] stuck/boot-held button cannot open a pairing window\n");
}

/* ================= pairing_fsm ================= */

static void test_start_refuses_when_no_callbacks_registered(void)
{
    reset_spies();
    pairing_fsm_init(NULL);

    /* Without enable_beacon the mesh stack keeps its zero-initialised Static
     * OOB, so the node would advertise as provisionable with an all-zero
     * secret. Fail closed instead. */
    assert(!pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));
    assert(pairing_fsm_get_state() == PAIRING_STATE_IDLE);
    assert(!pairing_fsm_is_active());
    printf("  [ok] start fails closed with no callbacks (no zero-OOB beacon)\n");
}

static void test_start_aborts_when_the_qr_cannot_be_rendered(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);
    s_display_should_fail = true;

    /* Observed on hardware: with the OLED unplugged the node logged "QR could
     * not be rendered" and then advertised anyway for the full 120 s window
     * with an OOB no operator could ever read. */
    assert(!pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));
    assert(s_display_calls == 1);
    assert(s_beacon_calls == 0);
    assert(!pairing_fsm_is_active());
    assert(pairing_fsm_get_state() == PAIRING_STATE_IDLE);

    uint8_t out[PROV_SEAL_OOB_LEN];
    assert(!pairing_fsm_get_oob(out, sizeof(out)));
    printf("  [ok] start aborts and wipes the OOB when the QR cannot be shown\n");
}

static void test_start_invokes_display_and_beacon_with_random_oob(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);

    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));
    assert(pairing_fsm_is_active());
    assert(s_display_calls == 1);
    assert(s_beacon_calls == 1);
    assert(!all_zero(s_last_oob, sizeof(s_last_oob)));
    static const char k_expected_prefix[] = "SH1:ACC:NODE-ACCESS-01:";
    assert(strncmp(s_last_qr, k_expected_prefix, strlen(k_expected_prefix)) == 0);
    assert(strcmp(s_last_node_id, "NODE-ACCESS-01") == 0);

    uint8_t live[PROV_SEAL_OOB_LEN];
    assert(pairing_fsm_get_oob(live, sizeof(live)));
    assert(memcmp(live, s_last_oob, sizeof(live)) == 0);
    pairing_fsm_cancel();
    printf("  [ok] start renders QR and installs a random OOB in the beacon\n");
}

static void test_init_does_not_cancel_an_active_session(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);
    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));

    uint8_t before[PROV_SEAL_OOB_LEN];
    assert(pairing_fsm_get_oob(before, sizeof(before)));

    /* A later subsystem registering its callbacks must not destroy a live
     * pairing window. */
    pairing_fsm_init(&k_spy_callbacks);

    uint8_t after[PROV_SEAL_OOB_LEN];
    assert(pairing_fsm_is_active());
    assert(pairing_fsm_get_oob(after, sizeof(after)));
    assert(memcmp(before, after, sizeof(before)) == 0);
    pairing_fsm_cancel();
    printf("  [ok] init keeps a live session and its OOB intact\n");
}

static void test_restart_replaces_the_previous_oob(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);

    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));
    uint8_t first[PROV_SEAL_OOB_LEN];
    assert(pairing_fsm_get_oob(first, sizeof(first)));

    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));
    uint8_t second[PROV_SEAL_OOB_LEN];
    assert(pairing_fsm_get_oob(second, sizeof(second)));

    assert(memcmp(first, second, sizeof(first)) != 0);
    pairing_fsm_cancel();
    printf("  [ok] restarting pairing wipes the old OOB and mints a new one\n");
}

static void test_tick_expires_the_session_at_the_120s_deadline(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);
    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));

    pairing_fsm_tick(PAIRING_TIMEOUT_MS - 1);
    assert(pairing_fsm_is_active());

    pairing_fsm_tick(PAIRING_TIMEOUT_MS);
    assert(!pairing_fsm_is_active());
    assert(pairing_fsm_get_state() == PAIRING_STATE_IDLE);

    uint8_t out[PROV_SEAL_OOB_LEN];
    assert(!pairing_fsm_get_oob(out, sizeof(out)));
    assert(s_disable_calls >= 1);
    assert(s_restore_calls >= 1);
    printf("  [ok] session expires exactly at %d ms and wipes the OOB\n",
            PAIRING_TIMEOUT_MS);
}

static void test_cancel_wipes_oob_and_stops_the_beacon(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);
    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));

    pairing_fsm_cancel();

    uint8_t out[PROV_SEAL_OOB_LEN];
    assert(!pairing_fsm_get_oob(out, sizeof(out)));
    assert(pairing_fsm_get_state() == PAIRING_STATE_IDLE);
    assert(s_disable_calls == 1);
    assert(s_restore_calls == 1);
    printf("  [ok] cancel wipes the OOB and tears the beacon down\n");
}

static void test_complete_wipes_oob_before_applying_config(void)
{
    reset_spies();
    pairing_fsm_init(&k_spy_callbacks);
    assert(pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01"));

    pairing_fsm_complete();

    uint8_t out[PROV_SEAL_OOB_LEN];
    assert(pairing_fsm_get_state() == PAIRING_STATE_APPLYING);
    assert(!pairing_fsm_get_oob(out, sizeof(out)));
    printf("  [ok] complete wipes the OOB and leaves ACTIVE state\n");
}

int main(void)
{
    printf("pairing_button:\n");
    test_button_does_not_fire_before_hold_threshold();
    test_button_fires_once_at_hold_threshold();
    test_button_stays_latched_while_held();
    test_button_rearms_after_release();
    test_button_held_at_boot_never_fires_until_released();

    printf("pairing_fsm:\n");
    test_start_refuses_when_no_callbacks_registered();
    test_start_aborts_when_the_qr_cannot_be_rendered();
    test_start_invokes_display_and_beacon_with_random_oob();
    test_init_does_not_cancel_an_active_session();
    test_restart_replaces_the_previous_oob();
    test_tick_expires_the_session_at_the_120s_deadline();
    test_cancel_wipes_oob_and_stops_the_beacon();
    test_complete_wipes_oob_before_applying_config();

    printf("ALL PAIRING FLOW TESTS PASSED\n");
    return 0;
}
