#ifndef WIFI_PORTAL_PARSER_H
#define WIFI_PORTAL_PARSER_H

#include "nvs_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_PORTAL_MAX_FORM_BYTES 320U

bool wifi_portal_parse_credentials_form(const uint8_t *body, size_t length,
                                        wifi_credentials_t *credentials);

#endif /* WIFI_PORTAL_PARSER_H */
