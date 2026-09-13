#include "prov_qr.h"
#include <string.h>
#include <ctype.h>

static const char BASE32_ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

static int base32_char_to_val(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= '2' && c <= '7') {
        return c - '2' + 26;
    }
    return -1;
}

bool prov_qr_base32_encode(const uint8_t *oob, size_t oob_len, char *out_base32, size_t out_size)
{
    if (oob == NULL || oob_len != PROV_QR_OOB_LEN || out_base32 == NULL || out_size < (PROV_QR_BASE32_LEN + 1)) {
        return false;
    }

    size_t out_idx = 0;
    uint32_t buffer = 0;
    int bits_left = 0;

    for (size_t i = 0; i < oob_len; i++) {
        buffer = (buffer << 8) | oob[i];
        bits_left += 8;

        while (bits_left >= 5) {
            bits_left -= 5;
            int val = (buffer >> bits_left) & 0x1F;
            out_base32[out_idx++] = BASE32_ALPHABET[val];
        }
    }

    if (bits_left > 0) {
        int val = (buffer << (5 - bits_left)) & 0x1F;
        out_base32[out_idx++] = BASE32_ALPHABET[val];
    }

    if (out_idx != PROV_QR_BASE32_LEN) {
        return false;
    }

    out_base32[out_idx] = '\0';
    return true;
}

bool prov_qr_base32_decode(const char *base32, uint8_t *out_oob, size_t out_size)
{
    if (base32 == NULL || out_oob == NULL || out_size < PROV_QR_OOB_LEN) {
        return false;
    }

    if (strlen(base32) != PROV_QR_BASE32_LEN) {
        return false;
    }

    size_t out_idx = 0;
    uint32_t buffer = 0;
    int bits_left = 0;

    for (size_t i = 0; i < PROV_QR_BASE32_LEN; i++) {
        int val = base32_char_to_val(base32[i]);
        if (val < 0) {
            return false;
        }

        buffer = (buffer << 5) | (uint32_t)val;
        bits_left += 5;

        if (bits_left >= 8) {
            bits_left -= 8;
            if (out_idx >= PROV_QR_OOB_LEN) {
                return false;
            }
            out_oob[out_idx++] = (uint8_t)((buffer >> bits_left) & 0xFF);
        }
    }

    /* Verify leftover bits are 0 (canonical encoding check) */
    if (bits_left > 0) {
        uint32_t mask = (1u << bits_left) - 1u;
        if ((buffer & mask) != 0) {
            return false;
        }
    }

    return out_idx == PROV_QR_OOB_LEN;
}

static bool is_valid_node_id(const char *node_id)
{
    if (node_id == NULL) return false;
    size_t len = strlen(node_id);
    if (len == 0 || len > PROV_QR_MAX_NODEID_LEN) return false;

    for (size_t i = 0; i < len; i++) {
        char c = node_id[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

bool prov_qr_format(prov_node_type_t type, const char *node_id,
                    const uint8_t *oob, size_t oob_len,
                    char *out_qr, size_t out_size)
{
    if (node_id == NULL || oob == NULL || oob_len != PROV_QR_OOB_LEN ||
        out_qr == NULL || out_size < (PROV_QR_MAX_LEN + 1)) {
        return false;
    }

    if (!is_valid_node_id(node_id)) {
        return false;
    }

    const char *type_str = NULL;
    if (type == PROV_NODE_TYPE_ACCESS) {
        type_str = "ACC";
    } else if (type == PROV_NODE_TYPE_ENV) {
        type_str = "ENV";
    } else {
        return false;
    }

    char base32_buf[PROV_QR_BASE32_LEN + 1];
    if (!prov_qr_base32_encode(oob, oob_len, base32_buf, sizeof(base32_buf))) {
        return false;
    }

    /* "SH1:" (4) + type (3) + ":" (1) + node_id (len) + ":" (1) + base32 (26) */
    size_t needed = 4 + 3 + 1 + strlen(node_id) + 1 + PROV_QR_BASE32_LEN;
    if (needed > PROV_QR_MAX_LEN || needed >= out_size) {
        return false;
    }

    size_t offset = 0;
    memcpy(out_qr + offset, "SH1:", 4);
    offset += 4;
    memcpy(out_qr + offset, type_str, 3);
    offset += 3;
    out_qr[offset++] = ':';

    size_t id_len = strlen(node_id);
    memcpy(out_qr + offset, node_id, id_len);
    offset += id_len;
    out_qr[offset++] = ':';

    memcpy(out_qr + offset, base32_buf, PROV_QR_BASE32_LEN);
    offset += PROV_QR_BASE32_LEN;
    out_qr[offset] = '\0';

    return true;
}

bool prov_qr_parse(const char *qr, prov_node_type_t *out_type,
                   char *out_node_id, size_t node_id_size,
                   uint8_t *out_oob, size_t oob_size)
{
    if (qr == NULL || out_type == NULL || out_node_id == NULL ||
        node_id_size < (PROV_QR_MAX_NODEID_LEN + 1) ||
        out_oob == NULL || oob_size < PROV_QR_OOB_LEN) {
        return false;
    }

    size_t qr_len = strlen(qr);
    if (qr_len < 36 || qr_len > PROV_QR_MAX_LEN) {
        return false;
    }

    if (strncmp(qr, "SH1:", 4) != 0) {
        return false;
    }

    const char *cursor = qr + 4;
    prov_node_type_t type;
    if (strncmp(cursor, "ACC:", 4) == 0) {
        type = PROV_NODE_TYPE_ACCESS;
        cursor += 4;
    } else if (strncmp(cursor, "ENV:", 4) == 0) {
        type = PROV_NODE_TYPE_ENV;
        cursor += 4;
    } else {
        return false;
    }

    const char *colon = strchr(cursor, ':');
    if (colon == NULL) {
        return false;
    }

    size_t id_len = (size_t)(colon - cursor);
    if (id_len == 0 || id_len > PROV_QR_MAX_NODEID_LEN || id_len >= node_id_size) {
        return false;
    }

    memcpy(out_node_id, cursor, id_len);
    out_node_id[id_len] = '\0';
    if (!is_valid_node_id(out_node_id)) {
        return false;
    }

    const char *base32_str = colon + 1;
    if (strlen(base32_str) != PROV_QR_BASE32_LEN) {
        return false;
    }

    if (!prov_qr_base32_decode(base32_str, out_oob, oob_size)) {
        return false;
    }

    *out_type = type;
    return true;
}
