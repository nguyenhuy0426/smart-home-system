#include "wifi_portal_parser.h"

#include "provisioning_parser.h"

#include <string.h>

static int hex_value(uint8_t value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static bool decode_component(const uint8_t *input, size_t length,
                             char *output, size_t capacity)
{
    if (input == NULL || output == NULL || capacity == 0) return false;
    size_t written = 0;
    for (size_t i = 0; i < length; ++i) {
        uint8_t decoded = input[i];
        if (decoded == '+') {
            decoded = ' ';
        } else if (decoded == '%') {
            if (i + 2 >= length) return false;
            int high = hex_value(input[++i]);
            int low = hex_value(input[++i]);
            if (high < 0 || low < 0) return false;
            decoded = (uint8_t)((high << 4) | low);
        }
        if (decoded == '\0' || written + 1 >= capacity) return false;
        output[written++] = (char)decoded;
    }
    output[written] = '\0';
    return true;
}

static bool field_name_matches(const uint8_t *name, size_t length,
                               const char *expected)
{
    size_t expected_length = strlen(expected);
    return length == expected_length &&
            memcmp(name, expected, expected_length) == 0;
}

bool wifi_portal_parse_credentials_form(const uint8_t *body, size_t length,
                                        wifi_credentials_t *credentials)
{
    if (body == NULL || credentials == NULL || length == 0 ||
            length > WIFI_PORTAL_MAX_FORM_BYTES) return false;

    wifi_credentials_t parsed = {0};
    bool have_ssid = false;
    bool have_password = false;
    size_t offset = 0;
    while (offset < length) {
        size_t pair_end = offset;
        while (pair_end < length && body[pair_end] != '&') ++pair_end;
        if (pair_end == offset) return false;

        size_t equals = offset;
        while (equals < pair_end && body[equals] != '=') ++equals;
        if (equals == offset || equals == pair_end) return false;
        const uint8_t *value = body + equals + 1;
        size_t value_length = pair_end - equals - 1;

        if (field_name_matches(body + offset, equals - offset, "ssid")) {
            if (have_ssid || !decode_component(value, value_length,
                    parsed.ssid, sizeof(parsed.ssid))) return false;
            have_ssid = true;
        } else if (field_name_matches(body + offset, equals - offset,
                                      "password")) {
            if (have_password || !decode_component(value, value_length,
                    parsed.password, sizeof(parsed.password))) return false;
            have_password = true;
        } else {
            return false;
        }
        offset = pair_end + (pair_end < length ? 1U : 0U);
    }

    if (!have_ssid || !have_password ||
            !wifi_credentials_are_valid(&parsed)) return false;
    *credentials = parsed;
    return true;
}
