#include "resource_monitor.h"

#include "frame_pipeline.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdlib.h>

#define TAG "RESOURCE_MONITOR"
#define MONITOR_STACK_BYTES 4096U
#define MONITOR_PRIORITY 2U
#define MONITOR_PERIOD_MS 30000U
#define TASK_SNAPSHOT_MARGIN 4U

static TaskHandle_t s_monitor_task;

void resource_monitor_log_stage(const char *stage)
{
    const char *name = stage == NULL ? "unnamed" : stage;
    ESP_LOGI(TAG,
             "Resource stage=%s total_free=%u total_min=%u internal_free=%u internal_min=%u internal_largest=%u dma_free=%u dma_largest=%u psram_free=%u psram_largest=%u tasks=%u",
             name,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)uxTaskGetNumberOfTasks());
}

void resource_monitor_log_tasks(const char *stage)
{
#if CONFIG_FREERTOS_USE_TRACE_FACILITY
    UBaseType_t capacity = uxTaskGetNumberOfTasks() + TASK_SNAPSHOT_MARGIN;
    TaskStatus_t *tasks = heap_caps_calloc(capacity, sizeof(*tasks),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (tasks == NULL) {
        ESP_LOGW(TAG, "Task snapshot stage=%s allocation failed capacity=%u",
                 stage == NULL ? "unnamed" : stage, (unsigned)capacity);
        return;
    }
    UBaseType_t count = uxTaskGetSystemState(tasks, capacity, NULL);
    ESP_LOGI(TAG, "Task snapshot stage=%s count=%u",
             stage == NULL ? "unnamed" : stage, (unsigned)count);
    for (UBaseType_t index = 0; index < count; ++index) {
        TaskStatus_t *task = &tasks[index];
        esp_err_t watched = esp_task_wdt_status(task->xHandle);
        ESP_LOGI(TAG,
                 "Task name=%s priority=%u base_priority=%u state=%d core=%d stack_hwm_bytes=%u watchdog=%s",
                 task->pcTaskName, (unsigned)task->uxCurrentPriority,
                 (unsigned)task->uxBasePriority, (int)task->eCurrentState,
                 (int)xTaskGetCoreID(task->xHandle),
                 (unsigned)(task->usStackHighWaterMark * sizeof(StackType_t)),
                 watched == ESP_OK ? "subscribed" :
                 (watched == ESP_ERR_NOT_FOUND ? "not_subscribed" : "unavailable"));
    }
    free(tasks);
#else
    ESP_LOGW(TAG, "Task snapshot stage=%s unavailable: CONFIG_FREERTOS_USE_TRACE_FACILITY=0",
             stage == NULL ? "unnamed" : stage);
#endif
}

void resource_monitor_log_startup_snapshot(const char *stage)
{
    resource_monitor_log_stage(stage);
    resource_monitor_log_tasks(stage);
    frame_pipeline_stats_t pipeline;
    frame_pipeline_get_stats(&pipeline);
    ESP_LOGI(TAG,
             "Startup queues stage=%s total=%u/%u high=%u sinks=0x%x sd=%u/high=%u web=%u/high=%u retained=%u/%u",
             stage == NULL ? "unnamed" : stage,
             (unsigned)pipeline.queued, (unsigned)pipeline.queue_capacity,
             (unsigned)pipeline.queue_high_water,
             (unsigned)pipeline.enabled_sinks,
             (unsigned)pipeline.sd.current_depth,
             (unsigned)pipeline.sd.high_water_depth,
             (unsigned)pipeline.web_upload.current_depth,
             (unsigned)pipeline.web_upload.high_water_depth,
             (unsigned)pipeline.retained_bytes,
             (unsigned)pipeline.maximum_retained_bytes);
}

static void monitor_task(void *context)
{
    (void)context;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(MONITOR_PERIOD_MS));
        resource_monitor_log_stage("periodic");
        resource_monitor_log_tasks("periodic");
    }
}

bool resource_monitor_start(void)
{
    if (s_monitor_task != NULL) return true;
    if (xTaskCreate(monitor_task, "resource_monitor", MONITOR_STACK_BYTES,
            NULL, MONITOR_PRIORITY, &s_monitor_task) != pdPASS) {
        s_monitor_task = NULL;
        ESP_LOGE(TAG, "Could not create bounded resource monitor task");
        return false;
    }
    return true;
}
