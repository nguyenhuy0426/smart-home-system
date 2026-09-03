#include "fingerprint_button.h"
#include "fingerprint_maintenance.h"
#include "tzm1026_enroll.h"
#include "tzm1026_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* GPIO5 fingerprint enrollment button FSM                             */
/* ------------------------------------------------------------------ */

static void test_button_fires_once_after_debounced_hold(void)
{
    fingerprint_button_t button;
    fingerprint_button_init(&button);

    /* Seed released: the FSM arms immediately. */
    assert(!fingerprint_button_poll(&button, 0, 0));
    /* Press edge at t=10ms. */
    assert(!fingerprint_button_poll(&button, 1, 10000));
    /* Still inside the 50ms press debounce. */
    assert(!fingerprint_button_poll(&button, 1, 40000));
    /* Debounce complete; hold measured from the surviving press edge. */
    assert(!fingerprint_button_poll(&button, 1, 70000));
    /* One tick before the 3000ms hold elapses. */
    assert(!fingerprint_button_poll(&button, 1, 3009999));
    /* Exactly one request per completed hold. */
    assert(fingerprint_button_poll(&button, 1, 3010000));
    /* Latched while held: no repeat fire. */
    assert(!fingerprint_button_poll(&button, 1, 4000000));
    assert(!fingerprint_button_poll(&button, 1, 9000000));
}

static void test_button_press_glitch_never_fires(void)
{
    fingerprint_button_t button;
    fingerprint_button_init(&button);
    assert(!fingerprint_button_poll(&button, 0, 0));
    /* 30ms spike is shorter than the 50ms press debounce. */
    assert(!fingerprint_button_poll(&button, 1, 10000));
    assert(!fingerprint_button_poll(&button, 0, 40000));
    assert(!fingerprint_button_poll(&button, 0, 5000000));
    assert(!fingerprint_button_poll(&button, 0, 10000000));
}

static void test_button_release_glitch_does_not_reset_hold(void)
{
    fingerprint_button_t button;
    fingerprint_button_init(&button);
    assert(!fingerprint_button_poll(&button, 0, 0));
    assert(!fingerprint_button_poll(&button, 1, 100000));
    assert(!fingerprint_button_poll(&button, 1, 160000));
    /* 50ms release glitch is shorter than the 75ms release debounce. */
    assert(!fingerprint_button_poll(&button, 0, 1000000));
    assert(!fingerprint_button_poll(&button, 0, 1040000));
    assert(!fingerprint_button_poll(&button, 1, 1050000));
    /* Hold still measured from the original debounced press at 100ms. */
    assert(!fingerprint_button_poll(&button, 1, 3099999));
    assert(fingerprint_button_poll(&button, 1, 3100000));
}

static void test_button_rearms_only_after_debounced_release(void)
{
    fingerprint_button_t button;
    fingerprint_button_init(&button);
    assert(!fingerprint_button_poll(&button, 0, 0));
    assert(!fingerprint_button_poll(&button, 1, 100000));
    assert(!fingerprint_button_poll(&button, 1, 200000));
    assert(fingerprint_button_poll(&button, 1, 3100000));

    /* Release at 4000ms; 50ms later the 75ms debounce is not done. */
    assert(!fingerprint_button_poll(&button, 0, 4000000));
    assert(!fingerprint_button_poll(&button, 0, 4050000));
    /* A press before the release debounce completes keeps the latch. */
    assert(!fingerprint_button_poll(&button, 1, 4060000));
    assert(!fingerprint_button_poll(&button, 1, 8000000));

    /* Full debounced release rearms. */
    assert(!fingerprint_button_poll(&button, 0, 9000000));
    assert(!fingerprint_button_poll(&button, 0, 9080000));
    /* Second hold fires again exactly once. */
    assert(!fingerprint_button_poll(&button, 1, 9100000));
    assert(!fingerprint_button_poll(&button, 1, 9200000));
    assert(!fingerprint_button_poll(&button, 1, 12099999));
    assert(fingerprint_button_poll(&button, 1, 12100000));
    assert(!fingerprint_button_poll(&button, 1, 20000000));
}

static void test_button_held_at_boot_never_fires_until_released(void)
{
    fingerprint_button_t button;
    fingerprint_button_init(&button);
    /* Seed pressed: must not arm. */
    assert(!fingerprint_button_poll(&button, 1, 0));
    assert(!fingerprint_button_poll(&button, 1, 5000000));
    assert(!fingerprint_button_poll(&button, 1, 60000000));

    /* Debounced release arms the FSM. */
    assert(!fingerprint_button_poll(&button, 0, 61000000));
    assert(!fingerprint_button_poll(&button, 0, 61080000));
    assert(!fingerprint_button_poll(&button, 1, 62000000));
    assert(!fingerprint_button_poll(&button, 1, 62060000));
    assert(fingerprint_button_poll(&button, 1, 65000000));
}

/* ------------------------------------------------------------------ */
/* 3C3R enrollment runner                                              */
/* ------------------------------------------------------------------ */

#define FAKE_MAX_EVENTS 16U

typedef struct {
    fp_maintenance_ui_t screens[FAKE_MAX_EVENTS];
    size_t screen_count;
    bool touch_expected_present[FAKE_MAX_EVENTS];
    bool touch_results[FAKE_MAX_EVENTS];
    size_t touch_calls;
    uint8_t sent_frames[3][TZM1026_SFM_FRAME_SIZE];
    size_t sent_count;
    tzm1026_enroll_io_status_t transact_status[3];
    tzm1026_ack_t transact_ack[3];
} fake_io_t;

static void fake_io_show(void *ctx, fp_maintenance_ui_t state)
{
    fake_io_t *io = ctx;
    assert(io->screen_count < FAKE_MAX_EVENTS);
    io->screens[io->screen_count++] = state;
}

static bool fake_io_wait_touch(void *ctx, bool want_present)
{
    fake_io_t *io = ctx;
    assert(io->touch_calls < FAKE_MAX_EVENTS);
    assert(io->touch_expected_present[io->touch_calls] == want_present);
    return io->touch_results[io->touch_calls++];
}

static tzm1026_enroll_io_status_t fake_io_transact(
        void *ctx, const uint8_t frame[TZM1026_SFM_FRAME_SIZE],
        tzm1026_ack_t *out_ack)
{
    fake_io_t *io = ctx;
    assert(io->sent_count < 3U);
    memcpy(io->sent_frames[io->sent_count], frame, TZM1026_SFM_FRAME_SIZE);
    *out_ack = io->transact_ack[io->sent_count];
    return io->transact_status[io->sent_count++];
}

static tzm1026_enroll_io_t make_io(fake_io_t *fake)
{
    tzm1026_enroll_io_t io = {
        .ctx = fake,
        .show = fake_io_show,
        .wait_touch = fake_io_wait_touch,
        .transact = fake_io_transact,
    };
    return io;
}

static tzm1026_ack_t make_ack(uint8_t command, uint8_t q1, uint8_t q2,
                              uint8_t q3)
{
    tzm1026_ack_t ack = {
        .command = command,
        .q1 = q1,
        .q2 = q2,
        .q3 = q3,
        .reserved = 0x00,
    };
    return ack;
}

static fake_io_t make_happy_io(uint16_t user_id)
{
    fake_io_t fake;
    memset(&fake, 0, sizeof(fake));
    const bool expected[5] = {true, false, true, false, true};
    for (size_t index = 0; index < 5U; index++) {
        fake.touch_expected_present[index] = expected[index];
        fake.touch_results[index] = true;
    }
    fake.transact_status[0] = TZM1026_ENROLL_IO_OK;
    fake.transact_status[1] = TZM1026_ENROLL_IO_OK;
    fake.transact_status[2] = TZM1026_ENROLL_IO_OK;
    fake.transact_ack[0] = make_ack(TZM1026_CMD_ENROLL_STAGE1, 0, 0, 0);
    fake.transact_ack[1] = make_ack(TZM1026_CMD_ENROLL_STAGE2, 0, 0, 0);
    fake.transact_ack[2] = make_ack(TZM1026_CMD_ENROLL_STAGE3,
            (uint8_t)(user_id >> 8), (uint8_t)(user_id & 0xFFU), 0);
    return fake;
}

static void test_enroll_runner_success_sequence(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    tzm1026_enroll_io_t io = make_io(&fake);

    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_SUCCESS);
    assert(fake.sent_count == 3U);
    assert(fake.touch_calls == 5U);

    /* Exact documented frames per stage. */
    const uint8_t stage1[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x01, 0x00, 0x23, 0x01, 0x00, 0x23, 0xF5,
    };
    const uint8_t stage2[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0xF5,
    };
    const uint8_t stage3[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x03, 0x00, 0x00, 0x00, 0x00, 0x03, 0xF5,
    };
    assert(memcmp(fake.sent_frames[0], stage1, sizeof(stage1)) == 0);
    assert(memcmp(fake.sent_frames[1], stage2, sizeof(stage2)) == 0);
    assert(memcmp(fake.sent_frames[2], stage3, sizeof(stage3)) == 0);

    /* PLACE 1 -> REMOVE -> PLACE 2 -> REMOVE -> PLACE 3. */
    assert(fake.screen_count == 5U);
    assert(fake.screens[0] == FP_MAINTENANCE_UI_PLACE_1);
    assert(fake.screens[1] == FP_MAINTENANCE_UI_REMOVE);
    assert(fake.screens[2] == FP_MAINTENANCE_UI_PLACE_2);
    assert(fake.screens[3] == FP_MAINTENANCE_UI_REMOVE);
    assert(fake.screens[4] == FP_MAINTENANCE_UI_PLACE_3);
}

static void test_enroll_runner_touch_timeout_sends_nothing(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    fake.touch_results[0] = false;
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_TOUCH_TIMEOUT);
    assert(fake.sent_count == 0U);
}

static void test_enroll_runner_release_timeout_stops_sequence(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    /* Finger never removed after stage 1. */
    fake.touch_results[1] = false;
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_TOUCH_TIMEOUT);
    assert(fake.sent_count == 1U);
}

static void test_enroll_runner_duplicate_stops_at_failing_stage(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    fake.transact_ack[1] = make_ack(TZM1026_CMD_ENROLL_STAGE2, 0, 0, 0x06);
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_DUPLICATE);
    assert(fake.sent_count == 2U);
}

static void test_enroll_runner_comm_timeout_maps(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    fake.transact_status[2] = TZM1026_ENROLL_IO_TIMEOUT;
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_COMM_TIMEOUT);

    fake = make_happy_io(0x0023U);
    fake.transact_status[0] = TZM1026_ENROLL_IO_ERROR;
    io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_COMM_ERROR);
}

static void test_enroll_runner_stage3_id_mismatch_fails_closed(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    fake.transact_ack[2] = make_ack(TZM1026_CMD_ENROLL_STAGE3, 0x00, 0x24, 0);
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_UNDEFINED);
}

static void test_enroll_runner_undefined_status_fails_closed(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    fake.transact_ack[0] = make_ack(TZM1026_CMD_ENROLL_STAGE1, 0, 0, 0x83);
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0x0023U) == TZM1026_OP_UNDEFINED);
    assert(fake.sent_count == 1U);
}

static void test_enroll_runner_rejects_invalid_user_id(void)
{
    fake_io_t fake = make_happy_io(0x0023U);
    tzm1026_enroll_io_t io = make_io(&fake);
    assert(tzm1026_enroll_3c3r_run(&io, 0U) == TZM1026_OP_UNDEFINED);
    assert(tzm1026_enroll_3c3r_run(&io, TZM1026_MAX_USER_ID + 1U) ==
            TZM1026_OP_UNDEFINED);
    assert(tzm1026_enroll_3c3r_run(NULL, 0x0023U) == TZM1026_OP_UNDEFINED);
    assert(fake.sent_count == 0U);
    assert(fake.touch_calls == 0U);
}

/* ------------------------------------------------------------------ */
/* Maintenance engine: gate, NVS synchronization, rollback             */
/* ------------------------------------------------------------------ */

typedef struct {
    int relay_off_calls;
    bool ready;
    bool resync_ok;
    bool count_ok;
    uint16_t counts[2];
    int count_calls;
    bool unused_ok;
    uint16_t unused_id;
    tzm1026_op_status_t enroll_status;
    uint16_t enrolled_id;
    int enroll_calls;
    bool module_delete_ok;
    uint16_t module_deleted_id;
    int module_delete_calls;
    bool store_enroll_ok;
    int store_enroll_calls;
    bool store_delete_ok;
    int store_delete_calls;
    bool id_mark_ok;
    int id_mark_calls;
    uint16_t id_marked_id;
    bool id_release_ok;
    int id_release_calls;
    uint16_t id_released_id;
    fp_maintenance_ui_t screens[FAKE_MAX_EVENTS];
    size_t screen_count;
} fake_ops_ctx_t;

static void ops_relay_force_off(void *ctx)
{
    ((fake_ops_ctx_t *)ctx)->relay_off_calls++;
}

static bool ops_module_ready(void *ctx)
{
    return ((fake_ops_ctx_t *)ctx)->ready;
}

static bool ops_resync(void *ctx)
{
    return ((fake_ops_ctx_t *)ctx)->resync_ok;
}

static bool ops_get_user_count(void *ctx, uint16_t *out_count)
{
    fake_ops_ctx_t *fake = ctx;
    if (!fake->count_ok) return false;
    assert(fake->count_calls < 2);
    *out_count = fake->counts[fake->count_calls++];
    return true;
}

static bool ops_get_unused_user_id(void *ctx, uint16_t *out_user_id)
{
    fake_ops_ctx_t *fake = ctx;
    if (!fake->unused_ok) return false;
    *out_user_id = fake->unused_id;
    return true;
}

static tzm1026_op_status_t ops_enroll_3c3r(void *ctx, uint16_t user_id)
{
    fake_ops_ctx_t *fake = ctx;
    fake->enroll_calls++;
    fake->enrolled_id = user_id;
    return fake->enroll_status;
}

static bool ops_delete_module_user(void *ctx, uint16_t user_id)
{
    fake_ops_ctx_t *fake = ctx;
    fake->module_delete_calls++;
    fake->module_deleted_id = user_id;
    return fake->module_delete_ok;
}

static bool ops_store_enroll(void *ctx, uint16_t user_id,
                             bool *out_already_enrolled)
{
    fake_ops_ctx_t *fake = ctx;
    (void)user_id;
    fake->store_enroll_calls++;
    *out_already_enrolled = false;
    return fake->store_enroll_ok;
}

static bool ops_store_delete(void *ctx, uint16_t user_id)
{
    fake_ops_ctx_t *fake = ctx;
    (void)user_id;
    fake->store_delete_calls++;
    return fake->store_delete_ok;
}

static bool ops_id_mark(void *ctx, uint16_t user_id)
{
    fake_ops_ctx_t *fake = ctx;
    fake->id_mark_calls++;
    fake->id_marked_id = user_id;
    return fake->id_mark_ok;
}

static bool ops_id_release(void *ctx, uint16_t user_id)
{
    fake_ops_ctx_t *fake = ctx;
    fake->id_release_calls++;
    fake->id_released_id = user_id;
    return fake->id_release_ok;
}

static void ops_show(void *ctx, fp_maintenance_ui_t state)
{
    fake_ops_ctx_t *fake = ctx;
    assert(fake->screen_count < FAKE_MAX_EVENTS);
    fake->screens[fake->screen_count++] = state;
}

static fp_maintenance_ops_t make_ops(fake_ops_ctx_t *ctx)
{
    fp_maintenance_ops_t ops = {
        .ctx = ctx,
        .relay_force_off = ops_relay_force_off,
        .module_ready = ops_module_ready,
        .resync = ops_resync,
        .get_user_count = ops_get_user_count,
        .get_unused_user_id = ops_get_unused_user_id,
        .enroll_3c3r = ops_enroll_3c3r,
        .delete_module_user = ops_delete_module_user,
        .store_enroll = ops_store_enroll,
        .store_delete = ops_store_delete,
        .show = ops_show,
        .id_mark = ops_id_mark,
        .id_release = ops_id_release,
    };
    return ops;
}

static fake_ops_ctx_t make_happy_ops_ctx(void)
{
    fake_ops_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ready = true;
    ctx.resync_ok = true;
    ctx.count_ok = true;
    ctx.counts[0] = 2;
    ctx.counts[1] = 3;
    ctx.unused_ok = true;
    ctx.unused_id = 0x0023U;
    ctx.enroll_status = TZM1026_OP_SUCCESS;
    ctx.module_delete_ok = true;
    ctx.store_enroll_ok = true;
    ctx.store_delete_ok = true;
    ctx.id_mark_ok = true;
    ctx.id_release_ok = true;
    return ctx;
}

static fp_maintenance_ui_t last_screen(const fake_ops_ctx_t *ctx)
{
    assert(ctx->screen_count > 0U);
    return ctx->screens[ctx->screen_count - 1U];
}

static void test_maintenance_success_path(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    fp_maintenance_ops_t ops = make_ops(&ctx);

    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_SUCCESS);
    assert(ctx.enroll_calls == 1);
    assert(ctx.enrolled_id == 0x0023U);
    assert(ctx.store_enroll_calls == 1);
    assert(ctx.count_calls == 2);
    assert(ctx.module_delete_calls == 0);
    assert(ctx.store_delete_calls == 0);
    assert(last_screen(&ctx) == FP_MAINTENANCE_UI_SUCCESS);
    assert(ctx.screens[0] == FP_MAINTENANCE_UI_START);
    /* Relay forced OFF at entry and re-asserted at exit. */
    assert(ctx.relay_off_calls >= 2);
}

static void test_maintenance_gate_module_not_ready(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.ready = false;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    assert(ctx.count_calls == 0);
    assert(ctx.enroll_calls == 0);
    assert(last_screen(&ctx) == FP_MAINTENANCE_UI_FAILED);
    assert(ctx.relay_off_calls >= 2);
}

static void test_maintenance_gate_unused_id_failure_blocks_enroll(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.unused_ok = false;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    /* Abort without sending the 0x01 enrollment command. */
    assert(ctx.enroll_calls == 0);

    ctx = make_happy_ops_ctx();
    ctx.unused_id = 0;
    ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    assert(ctx.enroll_calls == 0);

    ctx = make_happy_ops_ctx();
    ctx.unused_id = TZM1026_MAX_USER_ID + 1U;
    ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    assert(ctx.enroll_calls == 0);

    ctx = make_happy_ops_ctx();
    ctx.resync_ok = false;
    ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    assert(ctx.enroll_calls == 0);
}

static void test_maintenance_duplicate_result(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.enroll_status = TZM1026_OP_DUPLICATE;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) ==
            FP_MAINTENANCE_ENROLL_DUPLICATE);
    assert(ctx.store_enroll_calls == 0);
    assert(ctx.module_delete_calls == 0);
    assert(last_screen(&ctx) == FP_MAINTENANCE_UI_DUPLICATE);
    assert(ctx.relay_off_calls >= 2);
}

static void test_maintenance_timeout_results(void)
{
    const tzm1026_op_status_t timeouts[3] = {
        TZM1026_OP_TIMEOUT,
        TZM1026_OP_TOUCH_TIMEOUT,
        TZM1026_OP_COMM_TIMEOUT,
    };
    for (size_t index = 0; index < 3U; index++) {
        fake_ops_ctx_t ctx = make_happy_ops_ctx();
        ctx.enroll_status = timeouts[index];
        fp_maintenance_ops_t ops = make_ops(&ctx);
        assert(fp_maintenance_run_enrollment(&ops) ==
                FP_MAINTENANCE_ENROLL_TIMEOUT);
        assert(ctx.store_enroll_calls == 0);
        assert(last_screen(&ctx) == FP_MAINTENANCE_UI_TIMEOUT);
        assert(ctx.relay_off_calls >= 2);
    }
}

static void test_maintenance_undefined_enroll_status_fails(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.enroll_status = TZM1026_OP_UNDEFINED;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) ==
            FP_MAINTENANCE_ENROLL_FAILED);
    assert(ctx.store_enroll_calls == 0);
    assert(last_screen(&ctx) == FP_MAINTENANCE_UI_FAILED);
}

static void test_maintenance_store_failure_rolls_back(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.store_enroll_ok = false;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_ROLLED_BACK);
    assert(ctx.module_delete_calls == 1);
    assert(ctx.module_deleted_id == 0x0023U);
    assert(ctx.store_delete_calls == 1);
    bool saw_rollback = false;
    for (size_t index = 0; index < ctx.screen_count; index++) {
        if (ctx.screens[index] == FP_MAINTENANCE_UI_ROLLBACK) {
            saw_rollback = true;
        }
    }
    assert(saw_rollback);
    assert(ctx.relay_off_calls >= 2);
}

static void test_maintenance_verify_failure_rolls_back(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    /* user_count did not increase after enrollment. */
    ctx.counts[0] = 5;
    ctx.counts[1] = 5;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_ROLLED_BACK);
    assert(ctx.store_enroll_calls == 1);
    assert(ctx.module_delete_calls == 1);
    assert(ctx.store_delete_calls == 1);
}

static void test_maintenance_failed_rollback_reports_partial(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.store_enroll_ok = false;
    ctx.module_delete_ok = false;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) ==
            FP_MAINTENANCE_PARTIAL_ENROLLMENT);
    assert(last_screen(&ctx) == FP_MAINTENANCE_UI_FAILED);
    assert(ctx.relay_off_calls >= 2);

    ctx = make_happy_ops_ctx();
    ctx.store_enroll_ok = false;
    ctx.store_delete_ok = false;
    ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) ==
            FP_MAINTENANCE_PARTIAL_ENROLLMENT);
}

static void test_maintenance_rejects_missing_ops(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    fp_maintenance_ops_t ops = make_ops(&ctx);
    ops.enroll_3c3r = NULL;
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    assert(fp_maintenance_run_enrollment(NULL) == FP_MAINTENANCE_GATE_FAILED);
    assert(ctx.enroll_calls == 0);
}

static void test_maintenance_id_mark_failure_blocks_enroll(void)
{
    /* The allocation is claimed after the gate and before any module
     * command: an unpersisted claim could be handed out again after a
     * reboot, so a failed mark must abort before 0x01 is ever sent. */
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.id_mark_ok = false;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_GATE_FAILED);
    assert(ctx.enroll_calls == 0);
    assert(ctx.id_mark_calls == 1);
    assert(ctx.id_marked_id == 0x0023U);
    /* Not the rollback path: nothing was ever enrolled. */
    assert(ctx.module_delete_calls == 0);
}

static void test_maintenance_success_claims_id_without_release(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_SUCCESS);
    assert(ctx.id_mark_calls == 1);
    assert(ctx.id_marked_id == 0x0023U);
    assert(ctx.id_release_calls == 0);
}

static void test_maintenance_rollback_releases_claimed_id(void)
{
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    ctx.store_enroll_ok = false;
    fp_maintenance_ops_t ops = make_ops(&ctx);
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_ROLLED_BACK);
    assert(ctx.id_mark_calls == 1);
    assert(ctx.id_release_calls == 1);
    assert(ctx.id_released_id == 0x0023U);
}

static void test_maintenance_ops_without_allocator_still_work(void)
{
    /* NULL id_mark/id_release preserves the pre-allocator behavior. */
    fake_ops_ctx_t ctx = make_happy_ops_ctx();
    fp_maintenance_ops_t ops = make_ops(&ctx);
    ops.id_mark = NULL;
    ops.id_release = NULL;
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_SUCCESS);

    ctx = make_happy_ops_ctx();
    ctx.store_enroll_ok = false;
    ops = make_ops(&ctx);
    ops.id_mark = NULL;
    ops.id_release = NULL;
    assert(fp_maintenance_run_enrollment(&ops) == FP_MAINTENANCE_ROLLED_BACK);
    assert(ctx.module_delete_calls == 1);
}

int main(void)
{
    test_button_fires_once_after_debounced_hold();
    test_button_press_glitch_never_fires();
    test_button_release_glitch_does_not_reset_hold();
    test_button_rearms_only_after_debounced_release();
    test_button_held_at_boot_never_fires_until_released();
    test_enroll_runner_success_sequence();
    test_enroll_runner_touch_timeout_sends_nothing();
    test_enroll_runner_release_timeout_stops_sequence();
    test_enroll_runner_duplicate_stops_at_failing_stage();
    test_enroll_runner_comm_timeout_maps();
    test_enroll_runner_stage3_id_mismatch_fails_closed();
    test_enroll_runner_undefined_status_fails_closed();
    test_enroll_runner_rejects_invalid_user_id();
    test_maintenance_success_path();
    test_maintenance_gate_module_not_ready();
    test_maintenance_gate_unused_id_failure_blocks_enroll();
    test_maintenance_duplicate_result();
    test_maintenance_timeout_results();
    test_maintenance_undefined_enroll_status_fails();
    test_maintenance_store_failure_rolls_back();
    test_maintenance_verify_failure_rolls_back();
    test_maintenance_failed_rollback_reports_partial();
    test_maintenance_rejects_missing_ops();
    test_maintenance_id_mark_failure_blocks_enroll();
    test_maintenance_success_claims_id_without_release();
    test_maintenance_rollback_releases_claimed_id();
    test_maintenance_ops_without_allocator_still_work();
    puts("fingerprint_maintenance_tests: all tests passed");
    return 0;
}
