#ifndef ACCESS_STATUS_RX_H
#define ACCESS_STATUS_RX_H

#include "access_status_link.h"

#include <stdbool.h>
#include <stdint.h>

bool access_status_rx_start(void);
void access_status_rx_feed(const access_status_snapshot_t *snapshot, int8_t rssi);
bool access_status_rx_get(access_status_snapshot_t *out, int64_t *age_ms);
int8_t access_status_rx_rssi(void);

#endif /* ACCESS_STATUS_RX_H */
