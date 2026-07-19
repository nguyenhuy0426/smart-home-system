#include "camera_protocol.h"
#include "provisioning_parser.h"
#include "wifi_portal_parser.h"
#include "frame_pipeline_policy.h"
#include "storage_sink_policy.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t packets[8][RTP_JPEG_MAX_PACKET_BYTES];
    size_t lengths[8];
    size_t count;
} packet_collector_t;

typedef struct {
    size_t calls;
    size_t fail_on_call;
} packet_failure_t;

static bool collect_packet(const uint8_t *packet, size_t length, void *context)
{
    packet_collector_t *collector = context;
    if (collector->count >= 8 || length > sizeof(collector->packets[0]))
        return false;
    memcpy(collector->packets[collector->count], packet, length);
    collector->lengths[collector->count++] = length;
    return true;
}

static bool fail_selected_packet(const uint8_t *packet, size_t length,
                                 void *context)
{
    packet_failure_t *failure = context;
    assert(packet != NULL);
    assert(length > 0 && length <= RTP_JPEG_MAX_PACKET_BYTES);
    assert(failure != NULL);
    ++failure->calls;
    return failure->calls != failure->fail_on_call;
}

static size_t build_test_jpeg(uint8_t *output, size_t capacity,
                              size_t scan_length)
{
    const size_t needed = 2 + 2 + 2 + 130 + 2 + 2 + 15 + 2 + 2 + 10 +
            scan_length + 2;
    assert(capacity >= needed);
    size_t position = 0;
    output[position++] = 0xff; output[position++] = 0xd8;
    output[position++] = 0xff; output[position++] = 0xdb;
    output[position++] = 0x00; output[position++] = 0x84;
    output[position++] = 0x00;
    for (unsigned i = 0; i < 64; ++i) output[position++] = (uint8_t)(i + 1);
    output[position++] = 0x01;
    for (unsigned i = 0; i < 64; ++i) output[position++] = (uint8_t)(64 - i);
    output[position++] = 0xff; output[position++] = 0xc0;
    output[position++] = 0x00; output[position++] = 0x11;
    output[position++] = 8;
    output[position++] = 0x00; output[position++] = 0xf0;
    output[position++] = 0x01; output[position++] = 0x40;
    output[position++] = 3;
    output[position++] = 1; output[position++] = 0x22; output[position++] = 0;
    output[position++] = 2; output[position++] = 0x11; output[position++] = 1;
    output[position++] = 3; output[position++] = 0x11; output[position++] = 1;
    output[position++] = 0xff; output[position++] = 0xda;
    output[position++] = 0x00; output[position++] = 0x0c;
    output[position++] = 3;
    output[position++] = 1; output[position++] = 0x00;
    output[position++] = 2; output[position++] = 0x11;
    output[position++] = 3; output[position++] = 0x11;
    output[position++] = 0; output[position++] = 63; output[position++] = 0;
    for (size_t i = 0; i < scan_length; ++i)
        output[position++] = (uint8_t)((i % 250) + 1);
    output[position++] = 0xff; output[position++] = 0xd9;
    assert(position == needed);
    return position;
}

static uint16_t be16(const uint8_t *value)
{
    return (uint16_t)(((uint16_t)value[0] << 8) | value[1]);
}

static uint32_t be32(const uint8_t *value)
{
    return ((uint32_t)value[0] << 24) | ((uint32_t)value[1] << 16) |
            ((uint32_t)value[2] << 8) | value[3];
}

static void assert_packetization_rejected(const uint8_t *jpeg,
                                          size_t jpeg_length,
                                          size_t maximum_packet_size)
{
    rtp_jpeg_state_t state = {
        .sequence = 41,
        .timestamp = 123456,
        .timestamp_step = 9000,
        .ssrc = 0x10203040,
    };
    packet_collector_t collector = {0};
    assert(!rtp_jpeg_packetize(jpeg, jpeg_length, maximum_packet_size, &state,
                               collect_packet, &collector));
    assert(collector.count == 0);
    assert(state.sequence == 41);
    assert(state.timestamp == 123456);
}

static void test_rtsp_parser(void)
{
    static const char options[] =
            "OPTIONS * RTSP/1.0\r\nCSeq: 1\r\n\r\n";
    rtsp_request_t request;
    assert(rtsp_parse_request((const uint8_t *)options, sizeof(options) - 1,
                              &request));
    assert(request.method == RTSP_METHOD_OPTIONS);
    assert(strcmp(request.uri, "*") == 0);
    assert(request.cseq == 1);
    assert(!request.has_authorization && !request.has_session);

    static const char describe[] =
            "DESCRIBE rtsp://camera/live RTSP/1.0\r\n"
            "cseq:\t2\r\n"
            "authorization:\tBearer phase02-test-key \t\r\n\r\n";
    assert(rtsp_parse_request((const uint8_t *)describe, sizeof(describe) - 1,
                              &request));
    assert(request.method == RTSP_METHOD_DESCRIBE);
    assert(request.cseq == 2);
    assert(request.has_authorization);
    assert(strcmp(request.authorization, "Bearer phase02-test-key") == 0);

    static const char teardown[] =
            "TEARDOWN rtsp://camera/live RTSP/1.0\r\n"
            "CSeq: 5\r\n"
            "Session: ABCD1234;timeout=30\r\n"
            "Authorization: Bearer phase02-test-key\r\n\r\n";
    assert(rtsp_parse_request((const uint8_t *)teardown,
                              sizeof(teardown) - 1, &request));
    assert(request.method == RTSP_METHOD_TEARDOWN);
    assert(request.cseq == 5);
    assert(request.has_session);
    assert(strcmp(request.session_id, "ABCD1234") == 0);

    static const char unknown[] =
            "PAUSE rtsp://camera/live RTSP/1.0\r\nCSeq: 6\r\n\r\n";
    assert(rtsp_parse_request((const uint8_t *)unknown, sizeof(unknown) - 1,
                              &request));
    assert(request.method == RTSP_METHOD_UNKNOWN);

    static const char setup[] =
            "SETUP rtsp://192.168.1.9:8554/camera/trackID=0 RTSP/1.0\r\n"
            "CSeq: 3\r\n"
            "Transport: RTP/AVP;unicast;client_port=5000-5001\r\n"
            "Authorization: Bearer 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\r\n\r\n";
    assert(rtsp_parse_request((const uint8_t *)setup, sizeof(setup) - 1,
                              &request));
    assert(request.method == RTSP_METHOD_SETUP);
    assert(request.cseq == 3);
    assert(request.client_rtp_port == 5000);
    assert(request.client_rtcp_port == 5001);
    assert(request.transport_supported);
    assert(request.has_authorization);

    static const char play[] =
            "PLAY rtsp://camera/live RTSP/1.0\r\nCSeq: 4\r\n"
            "Session: A1B2C3D4;timeout=30\r\n\r\n";
    assert(rtsp_parse_request((const uint8_t *)play, sizeof(play) - 1,
                              &request));
    assert(request.method == RTSP_METHOD_PLAY);
    assert(strcmp(request.session_id, "A1B2C3D4") == 0);

    static const char no_cseq[] =
            "OPTIONS * RTSP/1.0\r\nUser-Agent: test\r\n\r\n";
    assert(!rtsp_parse_request((const uint8_t *)no_cseq,
                               sizeof(no_cseq) - 1, &request));
    static const char interleaved[] =
            "SETUP rtsp://camera/trackID=0 RTSP/1.0\r\nCSeq: 2\r\n"
            "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n";
    assert(rtsp_parse_request((const uint8_t *)interleaved,
                              sizeof(interleaved) - 1, &request));
    assert(request.has_transport && !request.transport_supported);
    static const char bad_ports[] =
            "SETUP rtsp://camera/trackID=0 RTSP/1.0\r\nCSeq: 2\r\n"
            "Transport: RTP/AVP;unicast;client_port=5000-5002\r\n\r\n";
    assert(!rtsp_parse_request((const uint8_t *)bad_ports,
                               sizeof(bad_ports) - 1, &request));
    static const char body[] =
            "OPTIONS * RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 1\r\n\r\nX";
    assert(!rtsp_parse_request((const uint8_t *)body, sizeof(body) - 1,
                               &request));
}

static bool parse_play_with_header(const char *header_name,
                                   const char *header_value,
                                   rtsp_request_t *request)
{
    char text[512];
    int length = snprintf(text, sizeof(text),
            "PLAY rtsp://camera/live RTSP/1.0\r\nCSeq: 9\r\n%s: %s\r\n\r\n",
            header_name, header_value);
    assert(length > 0 && (size_t)length < sizeof(text));
    return rtsp_parse_request((const uint8_t *)text, (size_t)length, request);
}

static void test_rtsp_header_boundaries(void)
{
    rtsp_request_t request;
    char session[RTSP_SESSION_ID_MAX_BYTES + 1];
    memset(session, 'S', RTSP_SESSION_ID_MAX_BYTES - 1);
    session[RTSP_SESSION_ID_MAX_BYTES - 1] = '\0';
    assert(parse_play_with_header("Session", session, &request));
    assert(request.has_session);
    assert(strlen(request.session_id) == RTSP_SESSION_ID_MAX_BYTES - 1);

    memset(session, 'S', RTSP_SESSION_ID_MAX_BYTES);
    session[RTSP_SESSION_ID_MAX_BYTES] = '\0';
    assert(!parse_play_with_header("Session", session, &request));

    char authorization[RTSP_AUTH_VALUE_MAX_BYTES + 1];
    memset(authorization, 'A', RTSP_AUTH_VALUE_MAX_BYTES - 1);
    authorization[RTSP_AUTH_VALUE_MAX_BYTES - 1] = '\0';
    assert(parse_play_with_header("Authorization", authorization, &request));
    assert(request.has_authorization);
    assert(strlen(request.authorization) == RTSP_AUTH_VALUE_MAX_BYTES - 1);

    memset(authorization, 'A', RTSP_AUTH_VALUE_MAX_BYTES);
    authorization[RTSP_AUTH_VALUE_MAX_BYTES] = '\0';
    assert(!parse_play_with_header("Authorization", authorization, &request));

    static const char duplicate_session[] =
            "PLAY rtsp://camera/live RTSP/1.0\r\nCSeq: 10\r\n"
            "Session: first\r\nSession: second\r\n\r\n";
    assert(!rtsp_parse_request((const uint8_t *)duplicate_session,
                               sizeof(duplicate_session) - 1, &request));

    static const char duplicate_authorization[] =
            "PLAY rtsp://camera/live RTSP/1.0\r\nCSeq: 11\r\n"
            "Authorization: Bearer first\r\n"
            "Authorization: Bearer second\r\n\r\n";
    assert(!rtsp_parse_request((const uint8_t *)duplicate_authorization,
                               sizeof(duplicate_authorization) - 1, &request));

    assert(!parse_play_with_header("Session", ";timeout=30", &request));
    assert(!parse_play_with_header("Authorization", "", &request));
}

static void test_sdp_and_timeout(void)
{
    char sdp[768];
    assert(rtsp_generate_sdp(sdp, sizeof(sdp), "192.168.1.40", "camera-01",
                             "living-room", 1234, 10));
    assert(strstr(sdp, "m=video 0 RTP/AVP 26\r\n") != NULL);
    assert(strstr(sdp, "a=rtpmap:26 JPEG/90000\r\n") != NULL);
    assert(strstr(sdp, "a=control:trackID=0\r\n") != NULL);
    assert(strstr(sdp, "a=x-node-id:camera-01\r\n") != NULL);
    assert(strstr(sdp, "a=x-room-id:living-room\r\n") != NULL);
    assert(!rtsp_generate_sdp(sdp, 20, "192.168.1.40", "camera-01",
                              "living-room", 1234, 10));
    assert(!rtsp_session_is_expired(29999, 0, 30000));
    assert(rtsp_session_is_expired(30000, 0, 30000));
    assert(rtsp_session_is_expired(1, 2, 30000));
}

static void test_rtp_jpeg_packetization(void)
{
    uint8_t jpeg[4096];
    size_t jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 2600);
    rtp_jpeg_state_t state = {
        .sequence = 100,
        .timestamp = 90000,
        .timestamp_step = 9000,
        .ssrc = 0x11223344,
    };
    packet_collector_t collector = {0};
    assert(rtp_jpeg_packetize(jpeg, jpeg_length, 600, &state,
                              collect_packet, &collector));
    assert(collector.count > 1);
    size_t reconstructed = 0;
    uint8_t scan[2600];
    for (size_t i = 0; i < collector.count; ++i) {
        const uint8_t *packet = collector.packets[i];
        assert((packet[0] >> 6) == 2);
        assert((packet[1] & 0x7f) == RTP_JPEG_PAYLOAD_TYPE);
        assert(((packet[1] & 0x80) != 0) == (i + 1 == collector.count));
        assert(be16(packet + 2) == 100 + i);
        assert(be32(packet + 4) == 90000);
        assert(be32(packet + 8) == 0x11223344);
        size_t offset = ((size_t)packet[13] << 16) |
                ((size_t)packet[14] << 8) | packet[15];
        assert(offset == reconstructed);
        assert(packet[16] == 1);
        assert(packet[17] == 255);
        assert(packet[18] == 40);
        assert(packet[19] == 30);
        size_t header = 20;
        if (i == 0) {
            assert(be16(packet + 22) == 128);
            header += 132;
        }
        size_t payload = collector.lengths[i] - header;
        memcpy(scan + reconstructed, packet + header, payload);
        reconstructed += payload;
    }
    assert(reconstructed == sizeof(scan));
    size_t scan_start = jpeg_length - sizeof(scan) - 2;
    assert(memcmp(scan, jpeg + scan_start, sizeof(scan)) == 0);
    assert(state.sequence == 100 + collector.count);
    assert(state.timestamp == 99000);

    jpeg[0] = 0;
    assert(!rtp_jpeg_packetize(jpeg, jpeg_length, 600, &state,
                               collect_packet, &collector));
}

static void test_rtp_jpeg_boundaries_and_failures(void)
{
    uint8_t jpeg[512];
    size_t jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 104);
    rtp_jpeg_state_t state = {
        .sequence = 7,
        .timestamp = 45000,
        .timestamp_step = 9000,
        .ssrc = 0x55667788,
    };
    packet_collector_t collector = {0};
    assert(rtp_jpeg_packetize(jpeg, jpeg_length, 256, &state,
                              collect_packet, &collector));
    assert(collector.count == 1);
    assert(collector.lengths[0] == 256);
    assert((collector.packets[0][1] & 0x80) != 0);
    assert(state.sequence == 8);
    assert(state.timestamp == 54000);

    jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 105);
    state.sequence = 20;
    state.timestamp = 90000;
    collector = (packet_collector_t){0};
    assert(rtp_jpeg_packetize(jpeg, jpeg_length, 256, &state,
                              collect_packet, &collector));
    assert(collector.count == 2);
    assert(collector.lengths[0] == 256);
    assert(collector.lengths[1] == 21);
    assert((collector.packets[0][1] & 0x80) == 0);
    assert((collector.packets[1][1] & 0x80) != 0);
    assert(collector.packets[1][13] == 0);
    assert(collector.packets[1][14] == 0);
    assert(collector.packets[1][15] == 104);
    assert(state.sequence == 22);
    assert(state.timestamp == 99000);

    assert_packetization_rejected(jpeg, jpeg_length, 255);
    assert_packetization_rejected(jpeg, jpeg_length,
                                  RTP_JPEG_MAX_PACKET_BYTES + 1U);
    assert(!rtp_jpeg_packetize(jpeg, jpeg_length, 256, NULL,
                               collect_packet, &collector));
    assert(!rtp_jpeg_packetize(jpeg, jpeg_length, 256, &state, NULL,
                               &collector));

    packet_failure_t failure = {.calls = 0, .fail_on_call = 1};
    state.sequence = 30;
    state.timestamp = 180000;
    assert(!rtp_jpeg_packetize(jpeg, jpeg_length, 256, &state,
                               fail_selected_packet, &failure));
    assert(failure.calls == 1);
    assert(state.sequence == 30);
    assert(state.timestamp == 180000);

    failure = (packet_failure_t){.calls = 0, .fail_on_call = 2};
    assert(!rtp_jpeg_packetize(jpeg, jpeg_length, 256, &state,
                               fail_selected_packet, &failure));
    assert(failure.calls == 2);
    assert(state.sequence == 31);
    assert(state.timestamp == 180000);

    jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 64);
    jpeg[jpeg_length - 1] = 0;
    assert_packetization_rejected(jpeg, jpeg_length, 600);

    jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 64);
    jpeg[5] = 0x83;
    assert_packetization_rejected(jpeg, jpeg_length, 600);

    jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 64);
    jpeg[147] = 0x11;
    assert_packetization_rejected(jpeg, jpeg_length, 600);

    jpeg_length = build_test_jpeg(jpeg, sizeof(jpeg), 0);
    assert_packetization_rejected(jpeg, jpeg_length, 600);
}

static void test_provisioning(void)
{
    static const uint8_t valid[] =
            "HouseWiFi\0" "password123\0" "192.168.1.5\0" "8080\0"
            "camera-01\0" "living-room\0" "80\0" "8554\0"
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\0";
    app_config_t config;
    assert(provisioning_parse_config(valid, sizeof(valid) - 1, &config));
    assert(app_config_is_valid(&config));
    assert(strcmp(config.node_id, "camera-01") == 0);
    assert(config.gateway_port == 8080);
    assert(config.snapshot_port == 80);
    assert(config.rtsp_port == 8554);
    assert(!provisioning_parse_config(valid, sizeof(valid) - 2, &config));

    uint8_t trailing[sizeof(valid) + 1];
    memcpy(trailing, valid, sizeof(valid) - 1);
    trailing[sizeof(valid) - 1] = 'X';
    assert(!provisioning_parse_config(trailing, sizeof(valid), &config));

    static const uint8_t weak_key[] =
            "HouseWiFi\0" "password123\0" "192.168.1.5\0" "8080\0"
            "camera-01\0" "living-room\0" "80\0" "8554\0" "short\0";
    assert(!provisioning_parse_config(weak_key, sizeof(weak_key) - 1, &config));

    assert(constant_time_secret_matches(
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
            65));
    assert(!constant_time_secret_matches(
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
            "1123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
            65));
}

static void test_wifi_portal_form_parser(void)
{
    wifi_credentials_t credentials;
    static const uint8_t valid[] =
            "ssid=Living+Room&password=correct%2Bhorse%21";
    assert(wifi_portal_parse_credentials_form(valid, sizeof(valid) - 1,
                                              &credentials));
    assert(strcmp(credentials.ssid, "Living Room") == 0);
    assert(strcmp(credentials.password, "correct+horse!") == 0);
    assert(wifi_credentials_are_valid(&credentials));

    static const uint8_t reversed[] =
            "password=12345678&ssid=Camera%20Network";
    assert(wifi_portal_parse_credentials_form(reversed,
            sizeof(reversed) - 1, &credentials));
    assert(strcmp(credentials.ssid, "Camera Network") == 0);

    static const uint8_t duplicate[] =
            "ssid=one&ssid=two&password=12345678";
    assert(!wifi_portal_parse_credentials_form(duplicate,
            sizeof(duplicate) - 1, &credentials));
    static const uint8_t unknown[] =
            "ssid=one&password=12345678&replace=yes";
    assert(!wifi_portal_parse_credentials_form(unknown,
            sizeof(unknown) - 1, &credentials));
    static const uint8_t bad_percent[] =
            "ssid=broken%2&password=12345678";
    assert(!wifi_portal_parse_credentials_form(bad_percent,
            sizeof(bad_percent) - 1, &credentials));
    static const uint8_t encoded_nul[] =
            "ssid=bad%00name&password=12345678";
    assert(!wifi_portal_parse_credentials_form(encoded_nul,
            sizeof(encoded_nul) - 1, &credentials));
    static const uint8_t short_password[] =
            "ssid=valid&password=1234567";
    assert(!wifi_portal_parse_credentials_form(short_password,
            sizeof(short_password) - 1, &credentials));

    static const uint8_t boundary[] =
            "ssid=12345678901234567890123456789012&password="
            "123456789012345678901234567890123456789012345678901234567890123";
    assert(wifi_portal_parse_credentials_form(boundary,
            sizeof(boundary) - 1, &credentials));
    assert(strlen(credentials.ssid) == WIFI_SSID_MAX_BYTES);
    assert(strlen(credentials.password) == WIFI_PASSWORD_MAX_BYTES);
    static const uint8_t ssid_too_long[] =
            "ssid=123456789012345678901234567890123&password=12345678";
    assert(!wifi_portal_parse_credentials_form(ssid_too_long,
            sizeof(ssid_too_long) - 1, &credentials));
    static const uint8_t pass_too_long[] =
            "ssid=valid&password="
            "1234567890123456789012345678901234567890123456789012345678901234";
    assert(!wifi_portal_parse_credentials_form(pass_too_long,
            sizeof(pass_too_long) - 1, &credentials));

    uint8_t oversized[WIFI_PORTAL_MAX_FORM_BYTES + 1U];
    memset(oversized, 'A', sizeof(oversized));
    assert(!wifi_portal_parse_credentials_form(oversized,
            sizeof(oversized), &credentials));
}

static void test_frame_pipeline_policy(void)
{
    assert(frame_pipeline_admit(false, true, 1000, 0, 4096, 1, 1) ==
           FRAME_ADMISSION_NO_SINK);
    assert(frame_pipeline_admit(true, false, 1000, 0, 4096, 1, 1) ==
           FRAME_ADMISSION_INVALID_FRAME);
    assert(frame_pipeline_admit(true, true, 0, 0, 4096, 1, 1) ==
           FRAME_ADMISSION_INVALID_FRAME);
    assert(frame_pipeline_admit(true, true, 4097, 0, 4096, 1, 1) ==
           FRAME_ADMISSION_INVALID_FRAME);
    assert(frame_pipeline_admit(true, true, 1000, 0, 4096, 0, 1) ==
           FRAME_ADMISSION_QUEUE_FULL);
    assert(frame_pipeline_admit(true, true, 1000, 3500, 4096, 1, 1) ==
           FRAME_ADMISSION_RETAINED_LIMIT);
    assert(frame_pipeline_admit(true, true, 1000, 3000, 4096, 1, 1) ==
           FRAME_ADMISSION_ACCEPT);
    assert(frame_pipeline_backoff_ms(0, 1000, 60000) == 1000);
    assert(frame_pipeline_backoff_ms(1, 1000, 60000) == 2000);
    assert(frame_pipeline_backoff_ms(6, 1000, 60000) == 60000);
    assert(frame_pipeline_backoff_ms(20, 1000, 60000) == 60000);
    assert(frame_pipeline_backoff_ms(1, 0, 60000) == 0);
}

static void test_storage_sink_policy(void)
{
    sd_sink_policy_t sd = {0};
    assert(sd_sink_policy_is_valid(&sd));
    sd.enabled = true;
    assert(!sd_sink_policy_is_valid(&sd));
    sd.policy = STORAGE_RECORDING_PERIODIC;
    sd.interval_ms = 5000U;
    sd.maximum_storage_bytes = 64U * 1024U * 1024U;
    sd.minimum_free_bytes = 8U * 1024U * 1024U;
    sd.format_failure_limit = 2U;
    assert(sd_sink_policy_is_valid(&sd));
    sd.interval_ms = 0U;
    assert(!sd_sink_policy_is_valid(&sd));

    web_upload_policy_t web = {0};
    assert(web_upload_policy_is_valid(&web));
    web.enabled = true;
    strcpy(web.server_url, "https://camera.example/upload");
    web.authentication = STORAGE_UPLOAD_AUTH_REFERENCE;
    strcpy(web.auth_reference, "camera_auth_key");
    web.timeout_ms = 5000U;
    web.interval_ms = 10000U;
    web.maximum_request_bytes = 128U * 1024U;
    web.maximum_response_bytes = 1024U;
    assert(web_upload_policy_is_valid(&web));
    strcpy(web.server_url, "https://secret@example/upload");
    assert(!web_upload_policy_is_valid(&web));
    strcpy(web.server_url, "https://camera.example/upload#secret");
    assert(!web_upload_policy_is_valid(&web));
    strcpy(web.server_url, "https://camera.example/upload");
    web.authentication = STORAGE_UPLOAD_AUTH_DISABLED;
    assert(!web_upload_policy_is_valid(&web));

    assert(storage_policy_due(STORAGE_RECORDING_CONTINUOUS, 1U, 1U, 0U,
                              false));
    assert(storage_policy_due(STORAGE_RECORDING_PERIODIC, 4999U, 0U, 5000U,
                              false));
    assert(!storage_policy_due(STORAGE_RECORDING_PERIODIC, 6999U, 2000U,
                               5000U, false));
    assert(storage_policy_due(STORAGE_RECORDING_PERIODIC, 5000U, 0U, 5000U,
                              false));
    assert(storage_policy_due(STORAGE_RECORDING_EVENT, 0U, 0U, 0U, true));
    assert(!storage_policy_due(STORAGE_RECORDING_DISABLED, 0U, 0U, 0U, true));

    assert(storage_relative_jpeg_path_is_safe("camera/000001.jpg"));
    assert(!storage_relative_jpeg_path_is_safe("../secret.jpg"));
    assert(!storage_relative_jpeg_path_is_safe("/absolute.jpg"));
    assert(!storage_relative_jpeg_path_is_safe("private key.jpg"));

    storage_format_gate_t gate = {
        .ownership_marker_present = true,
        .cleanup_exhausted = true,
        .all_files_closed = true,
        .jobs_drained = true,
        .card_present = true,
        .bus_exclusive = true,
        .qualifying_failure_count = 2U,
    };
    sd.interval_ms = 5000U;
    assert(!storage_format_should_attempt(&sd, &gate));
    sd.auto_format_on_full = true;
    assert(storage_format_should_attempt(&sd, &gate));
    gate.ownership_marker_present = false;
    assert(!storage_format_should_attempt(&sd, &gate));
    gate.ownership_marker_present = true;
    gate.attempted_this_boot = true;
    assert(!storage_format_should_attempt(&sd, &gate));
    gate.attempted_this_boot = false;
    gate.qualifying_failure_count = 1U;
    assert(!storage_format_should_attempt(&sd, &gate));
    gate.filesystem_corrupt = true;
    assert(storage_format_should_attempt(&sd, &gate));
    assert(storage_retry_backoff_ms(0U, 1000U, 60000U) == 1000U);
    assert(storage_retry_backoff_ms(6U, 1000U, 60000U) == 60000U);
}

int main(void)
{
    test_rtsp_parser();
    test_rtsp_header_boundaries();
    test_sdp_and_timeout();
    test_rtp_jpeg_packetization();
    test_rtp_jpeg_boundaries_and_failures();
    test_provisioning();
    test_wifi_portal_form_parser();
    test_frame_pipeline_policy();
    test_storage_sink_policy();
    puts("camera protocol safety tests passed");
    return 0;
}
