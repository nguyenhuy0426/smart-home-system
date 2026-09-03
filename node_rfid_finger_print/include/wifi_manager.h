#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdbool.h>
#include <stddef.h>

bool wifi_manager_init(void);
bool wifi_manager_connect(const char *ssid, const char *password);
void wifi_manager_disconnect(void);
bool wifi_manager_is_connected(void);
bool wifi_manager_get_ip(char *out_ip, size_t max_len);

#endif /* WIFI_MANAGER_H */
