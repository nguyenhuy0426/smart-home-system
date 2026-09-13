#include "prov_seal.h"
#include "prov_qr.h"
#include "provisioning_parser.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#include <openssl/hmac.h>
#include <openssl/evp.h>

static void test_hkdf_rfc5869_case1(void)
{
    /* RFC 5869 Test Case 1 */
    uint8_t ikm[22];
    memset(ikm, 0x0b, sizeof(ikm));

    uint8_t salt[] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c
    };

    uint8_t info[] = {
        0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9
    };

    /* Expected PRK (32 bytes) */
    uint8_t expected_prk[] = {
        0x07, 0x77, 0x09, 0x36, 0x2c, 0x2e, 0x32, 0xdf,
        0x0d, 0xdc, 0x3f, 0x0d, 0xc4, 0x7b, 0xba, 0x63,
        0x90, 0xb6, 0xc7, 0x3b, 0xb5, 0x0f, 0x9c, 0x31,
        0x22, 0xec, 0x84, 0x4a, 0xd7, 0xc2, 0xb3, 0xe5
    };


    /* Expected OKM first 32 bytes (L=42 in test vector, first 32 is T(1)) */
    uint8_t expected_okm_32[] = {
        0x3c, 0xb2, 0x5f, 0x25, 0xfa, 0xac, 0xd5, 0x7a,
        0x90, 0x43, 0x4f, 0x64, 0xd0, 0x36, 0x2f, 0x2a,
        0x2d, 0x2d, 0x0a, 0x90, 0xcf, 0x1a, 0x5a, 0x4c,
        0x5d, 0xb0, 0x2d, 0x56, 0xec, 0xc4, 0xc5, 0xbf
    };

    uint8_t prk[32];
    unsigned int prk_len = 0;
    assert(HMAC(EVP_sha256(), salt, sizeof(salt), ikm, sizeof(ikm), prk, &prk_len) != NULL);
    assert(prk_len == 32);
    assert(memcmp(prk, expected_prk, 32) == 0);

    uint8_t info_expanded[sizeof(info) + 1];
    memcpy(info_expanded, info, sizeof(info));
    info_expanded[sizeof(info)] = 0x01;

    uint8_t okm[32];
    unsigned int okm_len = 0;
    assert(HMAC(EVP_sha256(), prk, 32, info_expanded, sizeof(info_expanded), okm, &okm_len) != NULL);
    assert(okm_len == 32);
    assert(memcmp(okm, expected_okm_32, 32) == 0);

    printf("  [PASS] test_hkdf_rfc5869_case1\n");
}

static void test_prov_seal_key_derivation(void)
{
    uint8_t oob[16] = {
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80,
        0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0, 0xF0, 0x00
    };
    uint8_t uuid[16] = {
        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x11, 0x22,
        0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0x00
    };

    uint8_t key1[32];
    uint8_t key2[32];

    assert(prov_seal_derive_key(oob, sizeof(oob), uuid, sizeof(uuid), key1, sizeof(key1)));
    assert(prov_seal_derive_key(oob, sizeof(oob), uuid, sizeof(uuid), key2, sizeof(key2)));
    assert(memcmp(key1, key2, 32) == 0);

    /* Invalid parameters */
    assert(!prov_seal_derive_key(NULL, 16, uuid, 16, key1, 32));
    assert(!prov_seal_derive_key(oob, 15, uuid, 16, key1, 32));
    assert(!prov_seal_derive_key(oob, 16, NULL, 16, key1, 32));
    assert(!prov_seal_derive_key(oob, 16, uuid, 15, key1, 32));
    assert(!prov_seal_derive_key(oob, 16, uuid, 16, NULL, 32));
    assert(!prov_seal_derive_key(oob, 16, uuid, 16, key1, 31));

    /* Different OOB produces different key */
    uint8_t oob_diff[16];
    memcpy(oob_diff, oob, 16);
    oob_diff[0] ^= 0x01;
    uint8_t key_diff[32];
    assert(prov_seal_derive_key(oob_diff, sizeof(oob_diff), uuid, sizeof(uuid), key_diff, sizeof(key_diff)));
    assert(memcmp(key1, key_diff, 32) != 0);

    /* Different UUID produces different key */
    uint8_t uuid_diff[16];
    memcpy(uuid_diff, uuid, 16);
    uuid_diff[0] ^= 0x01;
    assert(prov_seal_derive_key(oob, sizeof(oob), uuid_diff, sizeof(uuid_diff), key_diff, sizeof(key_diff)));
    assert(memcmp(key1, key_diff, 32) != 0);

    printf("  [PASS] test_prov_seal_key_derivation\n");
}

/*
 * Known-answer test pinning HKDF-SHA256 against the gateway.
 *
 * The same OOB/UUID pair and the same expected key appear in the Android test
 * MeshConfigSealerTest.testHkdfKnownAnswerMatchesFirmware. If either side ever
 * changes its HKDF inputs -- salt, info string, or ordering -- exactly one of the
 * two tests goes red, instead of the mismatch surfacing as a silent tag
 * verification failure on real hardware.
 */
static void test_hkdf_known_answer_matches_gateway(void)
{
    uint8_t oob[16];
    uint8_t uuid[16];
    for (int i = 0; i < 16; i++) {
        oob[i] = (uint8_t)i;              /* 00 01 .. 0f */
        uuid[i] = (uint8_t)(0xF0 + i);    /* f0 f1 .. ff */
    }

    /* HKDF-SHA256(IKM = oob, salt = uuid, info = "smarthome-wifi-seal-v1", L = 32) */
    const uint8_t expected_key[32] = {
        0x40, 0xB9, 0xA2, 0x02, 0x68, 0x7D, 0x3D, 0x0B,
        0xB6, 0x18, 0xDD, 0x63, 0xCA, 0x9C, 0xA2, 0x4D,
        0xE0, 0x6B, 0x75, 0xB8, 0x78, 0xE5, 0x9D, 0xDD,
        0x49, 0x83, 0xF1, 0x16, 0x0C, 0x73, 0x42, 0x06
    };

    uint8_t key[32];
    assert(prov_seal_derive_key(oob, sizeof(oob), uuid, sizeof(uuid), key, sizeof(key)));
    assert(memcmp(key, expected_key, sizeof(expected_key)) == 0);

    printf("  [PASS] test_hkdf_known_answer_matches_gateway\n");
}

static void test_seal_unseal_roundtrip(void)
{
    uint8_t oob[16] = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF,
        0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10
    };
    uint8_t uuid[16] = {
        0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE, 0xBA, 0xBE,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
    };

    uint8_t key[32];
    assert(prov_seal_derive_key(oob, sizeof(oob), uuid, sizeof(uuid), key, sizeof(key)));

    uint8_t nonce[12] = {
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC
    };

    uint8_t aad[20];
    memcpy(aad, uuid, 16);
    uint32_t session_id = 0x12345678;
    memcpy(aad + 16, &session_id, sizeof(session_id));

    const uint8_t plaintext[] = "HomeWiFi\0SuperSecretKey2026\0192.168.1.1\0NODE-ENV-01\0ROOM-01\0"
                                "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\0";
    size_t pt_len = sizeof(plaintext); /* includes all bytes of literal */


    uint8_t sealed[256];
    size_t sealed_len = 0;

    assert(prov_seal_create(key, nonce, aad, sizeof(aad),
                            (const uint8_t *)plaintext, pt_len,
                            sealed, sizeof(sealed), &sealed_len));

    assert(sealed_len == PROV_SEAL_OVERHEAD + pt_len);
    assert(sealed[0] == PROV_SEAL_VERSION);
    assert(memcmp(sealed + 1, nonce, 12) == 0);

    /* Open */
    uint8_t decrypted[256];
    size_t dec_len = 0;
    assert(prov_seal_open(key, aad, sizeof(aad), sealed, sealed_len,
                          decrypted, sizeof(decrypted), &dec_len));

    assert(dec_len == pt_len);
    assert(memcmp(plaintext, decrypted, pt_len) == 0);

    printf("  [PASS] test_seal_unseal_roundtrip\n");
}

static void test_seal_negative_tampering(void)
{
    uint8_t oob[16] = { 0x42 };
    uint8_t uuid[16] = { 0x24 };
    uint8_t key[32];
    assert(prov_seal_derive_key(oob, sizeof(oob), uuid, sizeof(uuid), key, sizeof(key)));

    uint8_t nonce[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    uint8_t aad[16] = { 0xFF };
    const char *plaintext = "Hello Secret World";
    size_t pt_len = strlen(plaintext);

    uint8_t sealed[128];
    size_t sealed_len = 0;
    assert(prov_seal_create(key, nonce, aad, sizeof(aad),
                            (const uint8_t *)plaintext, pt_len,
                            sealed, sizeof(sealed), &sealed_len));

    uint8_t decrypted[128];
    size_t dec_len = 0;

    /* 1. Tamper 1 bit in ciphertext */
    uint8_t tampered_ct[128];
    memcpy(tampered_ct, sealed, sealed_len);
    tampered_ct[1 + 12 + 2] ^= 0x01;
    memset(decrypted, 0xCC, sizeof(decrypted));
    assert(!prov_seal_open(key, aad, sizeof(aad), tampered_ct, sealed_len,
                           decrypted, sizeof(decrypted), &dec_len));

    /* 2. Tamper 1 bit in tag */
    uint8_t tampered_tag[128];
    memcpy(tampered_tag, sealed, sealed_len);
    tampered_tag[sealed_len - 1] ^= 0x80;
    assert(!prov_seal_open(key, aad, sizeof(aad), tampered_tag, sealed_len,
                           decrypted, sizeof(decrypted), &dec_len));

    /* 3. Tamper 1 bit in AAD */
    uint8_t tampered_aad[16];
    memcpy(tampered_aad, aad, sizeof(aad));
    tampered_aad[0] ^= 0x01;
    assert(!prov_seal_open(key, tampered_aad, sizeof(tampered_aad), sealed, sealed_len,
                           decrypted, sizeof(decrypted), &dec_len));

    /* 4. Tamper version byte */
    uint8_t tampered_ver[128];
    memcpy(tampered_ver, sealed, sealed_len);
    tampered_ver[0] = 0x01; /* Old plaintext version or wrong version */
    assert(!prov_seal_open(key, aad, sizeof(aad), tampered_ver, sealed_len,
                           decrypted, sizeof(decrypted), &dec_len));

    /* 5. Wrong key */
    uint8_t wrong_key[32];
    memcpy(wrong_key, key, 32);
    wrong_key[0] ^= 0x01;
    assert(!prov_seal_open(wrong_key, aad, sizeof(aad), sealed, sealed_len,
                           decrypted, sizeof(decrypted), &dec_len));

    /* 6. Truncated buffer */
    assert(!prov_seal_open(key, aad, sizeof(aad), sealed, 28,
                           decrypted, sizeof(decrypted), &dec_len));

    printf("  [PASS] test_seal_negative_tampering\n");
}

static void test_base32_codec(void)
{
    /* Test 1: all zeroes */
    uint8_t zeros[16] = {0};
    char base32_out[32];
    assert(prov_qr_base32_encode(zeros, sizeof(zeros), base32_out, sizeof(base32_out)));
    assert(strlen(base32_out) == 26);
    /* 16 zero bytes -> 26 'A' characters */
    for (int i = 0; i < 26; i++) {
        assert(base32_out[i] == 'A');
    }

    uint8_t decoded[16];
    assert(prov_qr_base32_decode(base32_out, decoded, sizeof(decoded)));
    assert(memcmp(zeros, decoded, 16) == 0);

    /* Test 2: all 0xFF */
    uint8_t ones[16];
    memset(ones, 0xFF, sizeof(ones));
    assert(prov_qr_base32_encode(ones, sizeof(ones), base32_out, sizeof(base32_out)));
    assert(strlen(base32_out) == 26);
    assert(prov_qr_base32_decode(base32_out, decoded, sizeof(decoded)));
    assert(memcmp(ones, decoded, 16) == 0);

    /* Test 3: Pseudo-random vector */
    uint8_t rand_vec[16] = {
        0x48, 0x65, 0x6C, 0x6C, 0x6F, 0x21, 0xDE, 0xAD,
        0xBE, 0xEF, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB
    };
    assert(prov_qr_base32_encode(rand_vec, sizeof(rand_vec), base32_out, sizeof(base32_out)));
    assert(strlen(base32_out) == 26);
    for (int i = 0; i < 26; i++) {
        char c = base32_out[i];
        assert((c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7'));
    }
    assert(prov_qr_base32_decode(base32_out, decoded, sizeof(decoded)));
    assert(memcmp(rand_vec, decoded, 16) == 0);

    /* Negative tests for Base32 decode */
    assert(!prov_qr_base32_decode("JBSWY3DPEHPK3PXPJBSWY3DPE8", decoded, 16)); /* '8' invalid */
    assert(!prov_qr_base32_decode("JBSWY3DPEHPK3PXPJBSWY3DPE1", decoded, 16)); /* '1' invalid */
    assert(!prov_qr_base32_decode("JBSWY3DPEHPK3PXPJBSWY3DPE=", decoded, 16)); /* '=' invalid */
    assert(!prov_qr_base32_decode("JBSWY3DPEHPK3PXPJBSWY3DP", decoded, 16));   /* too short (24) */
    assert(!prov_qr_base32_decode("JBSWY3DPEHPK3PXPJBSWY3DPEHAA", decoded, 16)); /* too long (28) */

    printf("  [PASS] test_base32_codec\n");
}

static void test_qr_formatting_and_parsing(void)
{
    uint8_t oob[16] = {
        0x48, 0x65, 0x6C, 0x6C, 0x6F, 0x21, 0xDE, 0xAD,
        0xBE, 0xEF, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB
    };

    char qr_buf[64];

    /* Access node formatting */
    assert(prov_qr_format(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01", oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
    assert(strlen(qr_buf) <= PROV_QR_MAX_LEN);
    assert(strncmp(qr_buf, "SH1:ACC:NODE-ACCESS-01:", 23) == 0);

    /* Validate QR alphanumeric mode constraint: only '0-9', 'A-Z', '-', ':' */
    for (size_t i = 0; i < strlen(qr_buf); i++) {
        char c = qr_buf[i];
        assert((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == ':');
    }

    /* Parse Access node QR */
    prov_node_type_t parsed_type;
    char parsed_node_id[32];
    uint8_t parsed_oob[16];
    assert(prov_qr_parse(qr_buf, &parsed_type, parsed_node_id, sizeof(parsed_node_id), parsed_oob, sizeof(parsed_oob)));
    assert(parsed_type == PROV_NODE_TYPE_ACCESS);
    assert(strcmp(parsed_node_id, "NODE-ACCESS-01") == 0);
    assert(memcmp(oob, parsed_oob, 16) == 0);

    /* Env node formatting & parsing */
    assert(prov_qr_format(PROV_NODE_TYPE_ENV, "NODE-ENV-01", oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
    assert(strlen(qr_buf) <= PROV_QR_MAX_LEN);
    assert(strncmp(qr_buf, "SH1:ENV:NODE-ENV-01:", 20) == 0);

    assert(prov_qr_parse(qr_buf, &parsed_type, parsed_node_id, sizeof(parsed_node_id), parsed_oob, sizeof(parsed_oob)));
    assert(parsed_type == PROV_NODE_TYPE_ENV);
    assert(strcmp(parsed_node_id, "NODE-ENV-01") == 0);
    assert(memcmp(oob, parsed_oob, 16) == 0);

    /* Negative tests */
    /* Lowercase node ID rejected */
    assert(!prov_qr_format(PROV_NODE_TYPE_ACCESS, "node_access_01", oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
    /* Underscore rejected (must use hyphen to preserve alphanumeric mode) */
    assert(!prov_qr_format(PROV_NODE_TYPE_ACCESS, "NODE_ACCESS_01", oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
    /* Empty node ID rejected */
    assert(!prov_qr_format(PROV_NODE_TYPE_ACCESS, "", oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
    /* Node ID too long rejected */
    assert(!prov_qr_format(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01-VERY-LONG-NAME", oob, sizeof(oob), qr_buf, sizeof(qr_buf)));

    /*
     * The boundary itself. PROV_QR_MAX_LEN used to be the literal 49 while
     * PROV_QR_MAX_NODEID_LEN said 16, so everything from 15 characters up was
     * accepted by is_valid_node_id() and then silently refused by the length
     * guard -- a node that could never show a QR and never said why. Walk the
     * whole range so the two bounds can never drift apart again.
     */
    for (size_t len = 1; len <= PROV_QR_MAX_NODEID_LEN; len++) {
        char node_id[PROV_QR_MAX_NODEID_LEN + 2];
        memset(node_id, 'A', len);
        node_id[len] = '\0';

        assert(prov_qr_format(PROV_NODE_TYPE_ACCESS, node_id, oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
        assert(strlen(qr_buf) <= PROV_QR_MAX_LEN);

        assert(prov_qr_parse(qr_buf, &parsed_type, parsed_node_id, sizeof(parsed_node_id), parsed_oob, sizeof(parsed_oob)));
        assert(parsed_type == PROV_NODE_TYPE_ACCESS);
        assert(strcmp(parsed_node_id, node_id) == 0);
        assert(memcmp(oob, parsed_oob, 16) == 0);
    }

    /* One past the bound is still rejected, by is_valid_node_id() this time. */
    {
        char too_long[PROV_QR_MAX_NODEID_LEN + 2];
        memset(too_long, 'A', PROV_QR_MAX_NODEID_LEN + 1);
        too_long[PROV_QR_MAX_NODEID_LEN + 1] = '\0';
        assert(!prov_qr_format(PROV_NODE_TYPE_ACCESS, too_long, oob, sizeof(oob), qr_buf, sizeof(qr_buf)));
    }

    printf("  [PASS] test_qr_formatting_and_parsing\n");
}

static void test_integrated_unseal_and_parse_config(void)
{
    uint8_t oob[16] = { 0x55, 0xAA, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    uint8_t uuid[16] = { 0xDD, 0xDD, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC };

    uint8_t key[32];
    assert(prov_seal_derive_key(oob, 16, uuid, 16, key, 32));

    uint8_t nonce[12] = { 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xAC };
    uint8_t aad[16];
    memcpy(aad, uuid, 16);

    /* Construct NUL-delimited configuration payload */
    char plaintext_buf[256];
    size_t offset = 0;

    const char *ssid = "HomeSecureNetwork";
    const char *pass = "WPA3EnterprisePass2026";
    const char *gw_ip = "192.168.1.254";
    const char *node_id = "NODE-ENV-01";
    const char *room_id = "LIVING-ROOM";
    const char *auth_key = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    strcpy(plaintext_buf + offset, ssid); offset += strlen(ssid) + 1;
    strcpy(plaintext_buf + offset, pass); offset += strlen(pass) + 1;
    strcpy(plaintext_buf + offset, gw_ip); offset += strlen(gw_ip) + 1;
    strcpy(plaintext_buf + offset, node_id); offset += strlen(node_id) + 1;
    strcpy(plaintext_buf + offset, room_id); offset += strlen(room_id) + 1;
    strcpy(plaintext_buf + offset, auth_key); offset += strlen(auth_key) + 1;

    uint8_t sealed[300];
    size_t sealed_len = 0;
    assert(prov_seal_create(key, nonce, aad, sizeof(aad),
                            (const uint8_t *)plaintext_buf, offset,
                            sealed, sizeof(sealed), &sealed_len));

    /* Node side: Unseal */
    uint8_t unsealed_buf[256];
    size_t unsealed_len = 0;
    assert(prov_seal_open(key, aad, sizeof(aad), sealed, sealed_len,
                          unsealed_buf, sizeof(unsealed_buf), &unsealed_len));
    assert(unsealed_len == offset);

    /* Pass directly to provisioning parser */
    app_config_t config;
    assert(provisioning_parse_config(unsealed_buf, unsealed_len, &config));

    assert(strcmp(config.wifi_ssid, ssid) == 0);
    assert(strcmp(config.wifi_pass, pass) == 0);
    assert(strcmp(config.gateway_ip, gw_ip) == 0);
    assert(strcmp(config.node_id, node_id) == 0);
    assert(strcmp(config.room_id, room_id) == 0);
    assert(strcmp(config.auth_key, auth_key) == 0);
    assert(config.provisioned == 1);

    printf("  [PASS] test_integrated_unseal_and_parse_config\n");
}

/*
 * The SSID length boundary. IEEE 802.11-2020 7.3.2.1 allows an SSID of up to
 * 32 octets, and parse_field() refuses a field whose length is >= the
 * destination size because it must also store the NUL. NODE-ACCESS-01 declared
 * wifi_ssid[32] while NODE-ENV-01 declared wifi_ssid[33], so a home running a
 * full-length 32-character SSID paired the environment node and got a bare
 * "config parse failed" from the access node, with nothing naming the field.
 * Walk the whole legal range on both nodes so the two can never disagree about
 * it again.
 */
static void test_config_ssid_length_boundary(void)
{
    const char *pass = "WPA3EnterprisePass2026";
    const char *gw_ip = "192.168.1.254";
    const char *node_id = "NODE-BOUNDARY-01";
    const char *room_id = "FRONT-DOOR";
    const char *auth_key = "0123456789abcdef0123456789abcdef";

    for (size_t ssid_len = 1; ssid_len <= 32; ssid_len++) {
        char ssid[34];
        memset(ssid, 'S', ssid_len);
        ssid[ssid_len] = '\0';

        uint8_t buf[256];
        size_t offset = 0;
        const char *fields[] = { ssid, pass, gw_ip, node_id, room_id, auth_key };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
            size_t len = strlen(fields[i]) + 1;
            assert(offset + len <= sizeof(buf));
            memcpy(buf + offset, fields[i], len);
            offset += len;
        }

        app_config_t config;
        assert(provisioning_parse_config(buf, offset, &config));
        assert(strcmp(config.wifi_ssid, ssid) == 0);
        assert(strlen(config.wifi_ssid) == ssid_len);
    }

    /* 33 octets is past what the standard allows and must still be refused. */
    {
        char ssid[34];
        memset(ssid, 'S', 33);
        ssid[33] = '\0';

        uint8_t buf[256];
        size_t offset = 0;
        const char *fields[] = { ssid, pass, gw_ip, node_id, room_id, auth_key };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
            size_t len = strlen(fields[i]) + 1;
            memcpy(buf + offset, fields[i], len);
            offset += len;
        }

        app_config_t config;
        assert(!provisioning_parse_config(buf, offset, &config));
    }

    printf("  [PASS] test_config_ssid_length_boundary\n");
}

int main(void)
{
    printf("--- Running Prov Seal & QR Crypto Tests (Env Node) ---\n");
    test_hkdf_rfc5869_case1();
    test_prov_seal_key_derivation();
    test_hkdf_known_answer_matches_gateway();
    test_seal_unseal_roundtrip();
    test_seal_negative_tampering();
    test_base32_codec();
    test_qr_formatting_and_parsing();
    test_integrated_unseal_and_parse_config();
    test_config_ssid_length_boundary();
    printf("--- ALL PROV SEAL & QR TESTS PASSED ---\n");
    return 0;
}
