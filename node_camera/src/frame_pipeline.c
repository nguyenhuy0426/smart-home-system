#include "frame_pipeline.h"
#include "frame_pipeline_policy.h"
#include "runtime_coordinator.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <string.h>

#define TAG "FRAME_PIPELINE"
#define FRAME_PIPELINE_QUEUE_DEPTH 2U
#define FRAME_PIPELINE_TASK_STACK 4096U
#define FRAME_PIPELINE_TASK_PRIORITY 3U
#define FRAME_PIPELINE_MAX_RETAINED_BYTES (1024U * 1024U)
#define FRAME_PIPELINE_SINK_COUNT 2U

typedef struct {
    volatile uint32_t references;
    size_t length;
    uint64_t captured_at_us;
    uint8_t jpeg[];
} shared_frame_t;

typedef struct {
    frame_sink_t sink;
    frame_sink_config_t config;
    QueueHandle_t queue;
    SemaphoreHandle_t gate;
    TaskHandle_t task;
    frame_sink_stats_t stats;
    bool registered;
    bool accepting;
} sink_slot_t;

static sink_slot_t s_slots[FRAME_PIPELINE_SINK_COUNT] = {
    {.sink = FRAME_SINK_SD},
    {.sink = FRAME_SINK_WEB_UPLOAD},
};
static frame_pipeline_stats_t s_stats = {
    .queue_capacity = FRAME_PIPELINE_QUEUE_DEPTH * FRAME_PIPELINE_SINK_COUNT,
    .maximum_retained_bytes = FRAME_PIPELINE_MAX_RETAINED_BYTES,
};
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_initialized;
static shared_frame_t *s_latest;

static sink_slot_t *find_slot(frame_sink_t sink)
{
    for (size_t index = 0; index < FRAME_PIPELINE_SINK_COUNT; ++index) {
        if (s_slots[index].sink == sink) return &s_slots[index];
    }
    return NULL;
}

static void release_shared_frame(shared_frame_t *frame)
{
    if (__atomic_sub_fetch(&frame->references, 1U, __ATOMIC_ACQ_REL) != 0U) return;
    size_t length = frame->length;
    heap_caps_free(frame);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.retained_bytes = s_stats.retained_bytes >= length ?
            s_stats.retained_bytes - length : 0U;
    portEXIT_CRITICAL(&s_stats_lock);
}

static void sink_worker(void *context)
{
    sink_slot_t *slot = context;
    shared_frame_t *frame;
    for (;;) {
        if (xQueueReceive(slot->queue, &frame, pdMS_TO_TICKS(1000)) != pdTRUE) {
            continue;
        }
        uint64_t started_us = (uint64_t)esp_timer_get_time();
        portENTER_CRITICAL(&s_stats_lock);
        ++slot->stats.dequeued;
        portEXIT_CRITICAL(&s_stats_lock);
        bool success = slot->config.handler(frame->jpeg, frame->length,
                frame->captured_at_us, slot->config.timeout_ms,
                slot->config.context);
        uint32_t latency_ms = (uint32_t)(((uint64_t)esp_timer_get_time() -
                started_us) / 1000ULL);
        portENTER_CRITICAL(&s_stats_lock);
        if (success) ++slot->stats.succeeded;
        else {
            ++slot->stats.failed;
            ++s_stats.sink_failures;
        }
        ++slot->stats.forward_progress;
        slot->stats.last_latency_ms = latency_ms;
        if (latency_ms > slot->stats.maximum_latency_ms) {
            slot->stats.maximum_latency_ms = latency_ms;
        }
        slot->stats.stack_hwm_bytes =
                (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        ++s_stats.completed;
        portEXIT_CRITICAL(&s_stats_lock);
        release_shared_frame(frame);
        runtime_coordinator_note_progress();
    }
}

static bool start_slot(sink_slot_t *slot)
{
    slot->gate = xSemaphoreCreateMutex();
    slot->queue = xQueueCreate(FRAME_PIPELINE_QUEUE_DEPTH,
                               sizeof(shared_frame_t *));
    if (slot->gate == NULL || slot->queue == NULL || xTaskCreate(sink_worker,
            slot->config.task_name, FRAME_PIPELINE_TASK_STACK, slot,
            FRAME_PIPELINE_TASK_PRIORITY, &slot->task) != pdPASS) {
        if (slot->queue != NULL) {
            vQueueDelete(slot->queue);
            slot->queue = NULL;
        }
        if (slot->gate != NULL) {
            vSemaphoreDelete(slot->gate);
            slot->gate = NULL;
        }
        slot->task = NULL;
        ESP_LOGE(TAG, "Could not start independently bounded sink=0x%x",
                 (unsigned)slot->sink);
        return false;
    }
    slot->accepting = true;
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.enabled_sinks |= slot->sink;
    portEXIT_CRITICAL(&s_stats_lock);
    return true;
}

bool frame_pipeline_set_sink_accepting(frame_sink_t sink, bool accepting,
                                       bool drop_queued)
{
    sink_slot_t *slot = find_slot(sink);
    if (slot == NULL || slot->gate == NULL || slot->queue == NULL ||
            xSemaphoreTake(slot->gate, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return false;
    }
    slot->accepting = accepting;
    uint32_t dropped = 0U;
    if (!accepting && drop_queued) {
        shared_frame_t *frame;
        while (xQueueReceive(slot->queue, &frame, 0) == pdTRUE) {
            ++dropped;
            release_shared_frame(frame);
        }
    }
    xSemaphoreGive(slot->gate);
    if (dropped > 0U) {
        portENTER_CRITICAL(&s_stats_lock);
        slot->stats.drained_drops += dropped;
        s_stats.queue_full_drops += dropped;
        portEXIT_CRITICAL(&s_stats_lock);
    }
    return true;
}

bool frame_pipeline_register_sink(const frame_sink_config_t *config)
{
    if (config == NULL || config->handler == NULL || config->task_name == NULL ||
            config->task_name[0] == '\0' || config->timeout_ms == 0U ||
            config->timeout_ms > 30000U) return false;
    sink_slot_t *slot = find_slot(config->sink);
    if (slot == NULL || slot->registered) return false;
    slot->config = *config;
    if (s_initialized && !start_slot(slot)) {
        memset(&slot->config, 0, sizeof(slot->config));
        return false;
    }
    slot->registered = true;
    return true;
}

bool frame_pipeline_init(void)
{
    if (s_initialized) return true;
    uint32_t enabled = 0U;
    for (size_t index = 0; index < FRAME_PIPELINE_SINK_COUNT; ++index) {
        sink_slot_t *slot = &s_slots[index];
        if (!slot->registered) continue;
        if (!start_slot(slot)) return false;
        enabled |= slot->sink;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.enabled_sinks |= enabled;
    portEXIT_CRITICAL(&s_stats_lock);
    s_initialized = true;
    ESP_LOGI(TAG,
             "Latest-frame distribution active; optional sink mask=0x%x queue_depth=%u retained_cap=%u",
             (unsigned)s_stats.enabled_sinks, FRAME_PIPELINE_QUEUE_DEPTH,
             FRAME_PIPELINE_MAX_RETAINED_BYTES);
    return true;
}

bool frame_pipeline_submit(const camera_frame_t *frame)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.submitted;
    uint32_t enabled = s_stats.enabled_sinks;
    size_t retained = s_stats.retained_bytes;
    portEXIT_CRITICAL(&s_stats_lock);
    uint32_t available = 0U;
    for (size_t index = 0; index < FRAME_PIPELINE_SINK_COUNT; ++index) {
        sink_slot_t *slot = &s_slots[index];
        if ((enabled & slot->sink) == 0U) continue;
        if (slot->accepting && uxQueueSpacesAvailable(slot->queue) > 0U)
            ++available;
    }
    frame_admission_result_t admission = frame_pipeline_admit(true,
            frame != NULL && frame->data != NULL && frame->jpeg_valid,
            frame == NULL ? 0U : frame->length, retained,
            FRAME_PIPELINE_MAX_RETAINED_BYTES, available + 1U, 1U);
    if (admission != FRAME_ADMISSION_ACCEPT) {
        portENTER_CRITICAL(&s_stats_lock);
        if (admission == FRAME_ADMISSION_INVALID_FRAME) {
            ++s_stats.invalid_frame_drops;
        } else if (admission == FRAME_ADMISSION_RETAINED_LIMIT) {
            ++s_stats.retained_limit_drops;
        } else {
            ++s_stats.queue_full_drops;
        }
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }

    shared_frame_t *copy = heap_caps_malloc(sizeof(*copy) + frame->length,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (copy == NULL) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.allocation_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }
    /* The latest-frame cache owns one reference. Queue references are added
     * only after each individual enqueue is known to be possible. */
    copy->references = 1U;
    copy->length = frame->length;
    copy->captured_at_us = frame->captured_at_us;
    memcpy(copy->jpeg, frame->data, frame->length);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.copied;
    s_stats.copied_bytes += frame->length;
    s_stats.retained_bytes += frame->length;
    portEXIT_CRITICAL(&s_stats_lock);

    shared_frame_t *previous;
    portENTER_CRITICAL(&s_stats_lock);
    previous = s_latest;
    s_latest = copy;
    ++s_stats.latest_updates;
    if (previous != NULL) ++s_stats.latest_replacements;
    s_stats.latest_bytes = copy->length;
    s_stats.latest_captured_at_us = copy->captured_at_us;
    if (enabled == 0U) ++s_stats.no_sink_skips;
    portEXIT_CRITICAL(&s_stats_lock);
    if (previous != NULL) release_shared_frame(previous);

    uint32_t queued = 0U;
    for (size_t index = 0; index < FRAME_PIPELINE_SINK_COUNT; ++index) {
        sink_slot_t *slot = &s_slots[index];
        if ((enabled & slot->sink) == 0U) continue;
        if (slot->gate == NULL ||
                xSemaphoreTake(slot->gate, 0) != pdTRUE) {
            portENTER_CRITICAL(&s_stats_lock);
            ++slot->stats.intake_paused_drops;
            portEXIT_CRITICAL(&s_stats_lock);
            continue;
        }
        if (!slot->accepting) {
            xSemaphoreGive(slot->gate);
            portENTER_CRITICAL(&s_stats_lock);
            ++slot->stats.intake_paused_drops;
            portEXIT_CRITICAL(&s_stats_lock);
            continue;
        }
        if (uxQueueSpacesAvailable(slot->queue) == 0U) {
            xSemaphoreGive(slot->gate);
            portENTER_CRITICAL(&s_stats_lock);
            ++slot->stats.queue_full_drops;
            ++s_stats.queue_full_drops;
            portEXIT_CRITICAL(&s_stats_lock);
            continue;
        }
        __atomic_add_fetch(&copy->references, 1U, __ATOMIC_ACQ_REL);
        if (xQueueSend(slot->queue, &copy, 0) == pdTRUE) {
            ++queued;
            UBaseType_t depth = uxQueueMessagesWaiting(slot->queue);
            portENTER_CRITICAL(&s_stats_lock);
            ++slot->stats.enqueued;
            if (depth > slot->stats.high_water_depth) {
                slot->stats.high_water_depth = (uint32_t)depth;
            }
            portEXIT_CRITICAL(&s_stats_lock);
        } else {
            portENTER_CRITICAL(&s_stats_lock);
            ++slot->stats.queue_full_drops;
            ++s_stats.queue_full_drops;
            portEXIT_CRITICAL(&s_stats_lock);
            release_shared_frame(copy);
        }
        xSemaphoreGive(slot->gate);
    }
    (void)queued;
    return true;
}

bool frame_pipeline_copy_latest(uint8_t **jpeg, size_t *length,
                                uint64_t *captured_at_us)
{
    if (jpeg == NULL || length == NULL) return false;
    *jpeg = NULL;
    *length = 0U;
    if (captured_at_us != NULL) *captured_at_us = 0U;

    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.latest_copy_requests;
    shared_frame_t *frame = s_latest;
    if (frame != NULL) {
        __atomic_add_fetch(&frame->references, 1U, __ATOMIC_ACQ_REL);
    } else {
        ++s_stats.latest_copy_misses;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    if (frame == NULL) return false;

    uint8_t *copy = heap_caps_malloc(frame->length,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (copy == NULL) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.latest_copy_allocation_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        release_shared_frame(frame);
        return false;
    }
    size_t frame_length = frame->length;
    uint64_t captured = frame->captured_at_us;
    memcpy(copy, frame->jpeg, frame_length);
    release_shared_frame(frame);

    *jpeg = copy;
    *length = frame_length;
    if (captured_at_us != NULL) *captured_at_us = captured;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.latest_copy_successes;
    portEXIT_CRITICAL(&s_stats_lock);
    return true;
}

void frame_pipeline_get_stats(frame_pipeline_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_stats;
    stats->sd = s_slots[0].stats;
    stats->web_upload = s_slots[1].stats;
    portEXIT_CRITICAL(&s_stats_lock);
    uint32_t current = 0U;
    for (size_t index = 0; index < FRAME_PIPELINE_SINK_COUNT; ++index) {
        sink_slot_t *slot = &s_slots[index];
        if (slot->queue == NULL) continue;
        uint32_t depth = (uint32_t)uxQueueMessagesWaiting(slot->queue);
        current += depth;
        if (slot->sink == FRAME_SINK_SD) stats->sd.current_depth = depth;
        else stats->web_upload.current_depth = depth;
    }
    stats->queued = current;
    stats->queue_high_water = stats->sd.high_water_depth +
            stats->web_upload.high_water_depth;
}
