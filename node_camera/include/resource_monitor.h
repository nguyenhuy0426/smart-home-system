#ifndef RESOURCE_MONITOR_H
#define RESOURCE_MONITOR_H

#include <stdbool.h>

void resource_monitor_log_stage(const char *stage);
void resource_monitor_log_tasks(const char *stage);
void resource_monitor_log_startup_snapshot(const char *stage);
bool resource_monitor_start(void);

#endif
