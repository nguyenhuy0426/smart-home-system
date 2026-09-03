/*
 * Host tests for the vendored QR encoder that renders the pairing code on the
 * node display.
 *
 * The encoder had never been executed before the pairing FSM was fixed to
 * actually invoke display_qr, and it aborted on the first real call:
 *
 *   assert failed: drawCodewords qrcodegen.c:289 (i == dataLen * 8)
 *
 * These tests pin down the module accounting so a QR that the gateway camera
 * has to decode can never silently become a panic or an undecodable matrix.
 *
 * Run with "--dump <TEXT> <MAX_VERSION> <OUT.pgm>" to emit a scaled greyscale
 * image of the encoded matrix; qr_decode_check.py feeds those to an
 * independent decoder to prove the QR is really scannable.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qrcodegen.h"

/* Longest payload the pairing FSM can produce, i.e. PROV_QR_MAX_LEN (51) bytes:
 * "SH1:" (4) + 3-char type + ":" (1) + a node id of the full
 * PROV_QR_MAX_NODEID_LEN (16) + ":" (1) + 26 Base32 characters.
 * This string used to carry a 14-character id while claiming to be the maximum,
 * which is why nothing caught PROV_QR_MAX_LEN being hardcoded two bytes short.
 * The id below really is 16 characters -- count before changing it. */
static const char k_max_payload[] = "SH1:ACC:NODE-ACCESS-0001:MZXW6YTBOJUW4ZY3IFBEGRCFI4";

static void test_encodes_the_longest_pairing_payload(void)
{
    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];
    uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];

    bool ok = qrcodegen_encodeText(k_max_payload, temp, qrcode, qrcodegen_Ecc_MEDIUM,
            qrcodegen_VERSION_MIN, 3, qrcodegen_Mask_AUTO, true);

    assert(ok);
    assert(qrcodegen_getSize(qrcode) == 29);
}

static void test_encodes_a_short_pairing_payload(void)
{
    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];
    uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];

    bool ok = qrcodegen_encodeText("SH1:ENV:N1:MZXW6YTBOJUW4ZY3IFBEGRCFI4", temp, qrcode,
            qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, 3, qrcodegen_Mask_AUTO, true);

    assert(ok);
    assert(qrcodegen_getSize(qrcode) <= 29);
}

static void test_rejects_a_payload_that_exceeds_the_version_cap(void)
{
    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(1)];
    uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(1)];

    /* A version 1 M matrix holds 20 alphanumeric characters; refusing must be
     * a clean false, never an abort. */
    bool ok = qrcodegen_encodeText(k_max_payload, temp, qrcode, qrcodegen_Ecc_MEDIUM,
            1, 1, qrcodegen_Mask_AUTO, true);

    assert(!ok);
}

static void test_every_supported_version_places_all_codewords(void)
{
    /* drawCodewords asserts that every data bit found a home. If the function
     * module map and the raw module count disagree by even one module the
     * encoder aborts, so exercising each version is the regression guard. */
    for (int version = 1; version <= 6; version++) {
        uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
        uint8_t temp[qrcodegen_BUFFER_LEN_MAX];

        bool ok = qrcodegen_encodeText("SH1:ACC:N1:AB", temp, qrcode, qrcodegen_Ecc_MEDIUM,
                version, version, qrcodegen_Mask_AUTO, true);

        assert(ok);
        assert(qrcodegen_getSize(qrcode) == version * 4 + 17);
    }
}

static void test_refuses_versions_without_version_information_blocks(void)
{
    uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    uint8_t temp[qrcodegen_BUFFER_LEN_MAX];

    /* Versions 7 and up require the two 6x3 version information blocks, which
     * this encoder does not draw. Producing an undecodable matrix would be
     * worse than refusing, so it must fail closed. */
    bool ok = qrcodegen_encodeText("SH1:ACC:N1:AB", temp, qrcode, qrcodegen_Ecc_MEDIUM,
            7, 7, qrcodegen_Mask_AUTO, true);

    assert(!ok);
}

static int dump_pgm(const char *text, int max_version, const char *path)
{
    static uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    static uint8_t temp[qrcodegen_BUFFER_LEN_MAX];
    const int scale = 8;
    const int quiet = 4;

    if (!qrcodegen_encodeText(text, temp, qrcode, qrcodegen_Ecc_MEDIUM,
            qrcodegen_VERSION_MIN, max_version, qrcodegen_Mask_AUTO, true)) {
        fprintf(stderr, "encode failed for \"%s\" at version <= %d\n", text, max_version);
        return 1;
    }

    int size = qrcodegen_getSize(qrcode);
    int side = (size + quiet * 2) * scale;
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        perror(path);
        return 1;
    }
    fprintf(f, "P5\n%d %d\n255\n", side, side);
    for (int py = 0; py < side; py++) {
        for (int px = 0; px < side; px++) {
            int mx = px / scale - quiet;
            int my = py / scale - quiet;
            bool dark = qrcodegen_getModule(qrcode, mx, my);
            fputc(dark ? 0 : 255, f);
        }
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 5 && strcmp(argv[1], "--dump") == 0) {
        return dump_pgm(argv[2], atoi(argv[3]), argv[4]);
    }

    test_encodes_the_longest_pairing_payload();
    test_encodes_a_short_pairing_payload();
    test_rejects_a_payload_that_exceeds_the_version_cap();
    test_every_supported_version_places_all_codewords();
    test_refuses_versions_without_version_information_blocks();

    printf("qr_render_tests: all tests passed\n");
    return 0;
}
