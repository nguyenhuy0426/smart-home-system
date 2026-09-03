#include "tzm1026.h"
#include "tzm1026_enroll.h"
#include "tzm1026_protocol.h"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <stdio.h>
#include <string.h>

#define TAG "TZM1026"
#define UART_RX_BUFFER_SIZE 256

#define SFM_PROBE_COMMAND 0x09U
#define SFM_RECOGNITION_1VN_COMMAND 0x0CU
#define SFM_FAST_HANDSHAKE_COMMAND 0xFEU
#define SFM_SYNC_COMMAND 0xFDU

#define SFM_ACK_SUCCESS 0x00U
#define SFM_ACK_FAIL 0x01U

#define SFM_FAST_HANDSHAKE_OVERALL_TIMEOUT_MS 1000U
#define SFM_FAST_HANDSHAKE_INTERVAL_MS 10U
#define SFM_SYNC_TIMEOUT_MS 250U
#define SFM_PROBE_TIMEOUT_MS 800U
#define SFM_RECOGNITION_TIMEOUT_MS 3500U
#define SFM_INTERRUPT_TIMEOUT_MS 300U
#define SFM_TX_TIMEOUT_MS 100U
#define SFM_MAX_RX_BYTES 32U

/* Delete rewrites module flash; give it a little more than a probe. */
#define SFM_DELETE_TIMEOUT_MS 1000U
/* Each 3C3R stage acquires and processes one image with the finger already
 * placed; bounded like recognition so the task watchdog budget is proven. */
#define SFM_ENROLL_STAGE_TIMEOUT_MS 3500U
/* Operator place/remove wait per enrollment stage, polled with WDT feeds. */
#define SFM_ENROLL_TOUCH_TIMEOUT_MS 10000U
#define SFM_ENROLL_TOUCH_POLL_MS 25U
#define SFM_TOUCH_PRESS_DEBOUNCE_US 50000LL
#define SFM_TOUCH_RELEASE_DEBOUNCE_US 75000LL

typedef enum {
    SFM_TRANSACTION_OK = 0,
    SFM_TRANSACTION_TIMEOUT,
    SFM_TRANSACTION_MALFORMED,
    SFM_TRANSACTION_HARDWARE_ERROR,
} sfm_transaction_status_t;

typedef struct {
    sfm_rx_status_t status;
    tzm1026_frame_status_t parser_status;
    tzm1026_ack_t ack;
    uint8_t raw_bytes[SFM_MAX_RX_BYTES];
    uint8_t candidate_frame[TZM1026_SFM_FRAME_SIZE];
    size_t raw_length;
    size_t received_bytes;
    size_t partial_length;
    size_t discarded_before_start;
    uint8_t wrong_command;
    size_t wrong_command_count;
} sfm_receive_result_t;

static int s_uart_num = UART_NUM_1;
static bool s_initialized;
static bool s_uart_driver_installed;
static bool s_command_in_progress;
static int s_touch_pin = -1;
static int s_touch_active_level = 1;
static int s_tx_pin = -1;
static int s_rx_pin = -1;
static int s_baud_rate;
static tzm1026_diag_sink_t s_diag_sink;
static void *s_diag_sink_ctx;

void tzm1026_set_diag_sink(tzm1026_diag_sink_t sink, void *ctx)
{
    s_diag_sink = sink;
    s_diag_sink_ctx = ctx;
}

/*
 * Reports the transaction to the observer, if one is installed. Observation
 * only: the return value of execute_command() is decided before this runs and
 * is never affected by it.
 */
static void report_transaction_diag(uint8_t command, sfm_rx_status_t status,
                                    const sfm_receive_result_t *received,
                                    int64_t started_us)
{
    if (s_diag_sink == NULL) return;

    int64_t elapsed_ms = (esp_timer_get_time() - started_us) / 1000;
    if (elapsed_ms < 0) elapsed_ms = 0;
    if (elapsed_ms > UINT16_MAX) elapsed_ms = UINT16_MAX;

    tzm1026_transaction_diag_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.command = command;
    diag.rx_status = (uint8_t)status;
    diag.duration_ms = (uint16_t)elapsed_ms;
    diag.touch_level = tzm1026_touch_level();
    if (status == SFM_RX_COMPLETE) {
        diag.q1 = received->ack.q1;
        diag.q2 = received->ack.q2;
        diag.q3 = received->ack.q3;
    }
    size_t copied = received->raw_length > sizeof(diag.raw)
            ? sizeof(diag.raw) : received->raw_length;
    memcpy(diag.raw, received->raw_bytes, copied);
    diag.raw_length = (uint8_t)copied;

    s_diag_sink(s_diag_sink_ctx, &diag);
}

static void diagnostic_hex(const char *label, const uint8_t *bytes, size_t length)
{
#if CONFIG_ACCESS_TZM1026_HEX_LOG
    if (bytes == NULL || length == 0) {
        ESP_LOGI(TAG, "%s len=0 bytes=<none>", label);
        return;
    }
    size_t bounded_length = length > SFM_MAX_RX_BYTES ? SFM_MAX_RX_BYTES : length;
    char encoded[SFM_MAX_RX_BYTES * 3U];
    size_t offset = 0;
    encoded[0] = '\0';
    for (size_t index = 0; index < bounded_length; index++) {
        int written = snprintf(encoded + offset, sizeof(encoded) - offset,
                "%s%02X", index == 0 ? "" : " ", bytes[index]);
        if (written <= 0 || (size_t)written >= sizeof(encoded) - offset) break;
        offset += (size_t)written;
    }
    ESP_LOGI(TAG, "%s len=%u bytes=%s%s", label, (unsigned)length, encoded,
            length > bounded_length ? " <truncated>" : "");
#else
    (void)label;
    (void)bytes;
    (void)length;
#endif
}

static void build_command(uint8_t command, uint8_t p1, uint8_t p2, uint8_t p3,
                          uint8_t frame[TZM1026_SFM_FRAME_SIZE])
{
    frame[0] = TZM1026_SFM_FRAME_MARKER;
    frame[1] = command;
    frame[2] = p1;
    frame[3] = p2;
    frame[4] = p3;
    frame[5] = 0;
    frame[6] = tzm1026_sfm_checksum(frame);
    frame[7] = TZM1026_SFM_FRAME_MARKER;
}

static const char *rx_status_name(sfm_rx_status_t status)
{
    switch (status) {
    case SFM_RX_COMPLETE: return "VALID_ACK";
    case SFM_RX_NO_BYTES: return "NO_BYTES";
    case SFM_RX_PARTIAL: return "PARTIAL_FRAME";
    case SFM_RX_BAD_START: return "BAD_START";
    case SFM_RX_BAD_END: return "BAD_END";
    case SFM_RX_BAD_RESERVED: return "BAD_RESERVED";
    case SFM_RX_BAD_CHECKSUM: return "BAD_CHECKSUM";
    case SFM_RX_WRONG_COMMAND: return "WRONG_ACK_COMMAND";
    case SFM_RX_UART_ERROR: return "UART_RX_ERROR";
    default: return "UNKNOWN";
    }
}

static int read_byte_until(uint8_t *out, int64_t deadline_us)
{
    while (esp_timer_get_time() < deadline_us) {
        int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) return 0;
        TickType_t ticks = pdMS_TO_TICKS((remaining_us + 999) / 1000);
        if (ticks == 0) ticks = 1;
        int count = uart_read_bytes(s_uart_num, out, 1, ticks);
        if (count == 1) return 1;
        if (count < 0) return -1;
    }
    return 0;
}

static sfm_rx_status_t parser_error_to_rx(tzm1026_frame_status_t status)
{
    switch (status) {
    case TZM1026_FRAME_END: return SFM_RX_BAD_END;
    case TZM1026_FRAME_RESERVED: return SFM_RX_BAD_RESERVED;
    case TZM1026_FRAME_CHECKSUM: return SFM_RX_BAD_CHECKSUM;
    case TZM1026_FRAME_COMMAND: return SFM_RX_WRONG_COMMAND;
    case TZM1026_FRAME_START: return SFM_RX_BAD_START;
    default: return SFM_RX_BAD_START;
    }
}

static sfm_rx_status_t receive_matching_ack(uint8_t expected_command,
                                            uint32_t timeout_ms,
                                            sfm_receive_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->status = SFM_RX_NO_BYTES;
    result->parser_status = TZM1026_FRAME_INCOMPLETE;
    tzm1026_stream_parser_t parser;
    tzm1026_stream_parser_init(&parser);
    int64_t deadline_us = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    sfm_rx_status_t last_complete_error = SFM_RX_BAD_START;
    bool saw_complete_error = false;

    while (esp_timer_get_time() < deadline_us &&
            result->received_bytes < SFM_MAX_RX_BYTES) {
        uint8_t byte = 0;
        int read_status = read_byte_until(&byte, deadline_us);
        if (read_status < 0) {
            result->status = SFM_RX_UART_ERROR;
            return result->status;
        }
        if (read_status == 0) break;

        if (result->raw_length < sizeof(result->raw_bytes)) {
            result->raw_bytes[result->raw_length++] = byte;
        }
        result->received_bytes++;
        tzm1026_ack_t ack;
        tzm1026_frame_status_t parsed = tzm1026_stream_parser_push(
                &parser, byte, expected_command, &ack);
        if (parsed == TZM1026_FRAME_INCOMPLETE) continue;
        result->parser_status = parsed;
        memcpy(result->candidate_frame, parser.last_frame,
                TZM1026_SFM_FRAME_SIZE);
        if (parsed == TZM1026_FRAME_OK) {
            result->ack = ack;
            result->status = SFM_RX_COMPLETE;
            result->discarded_before_start = parser.discarded_bytes;
            return result->status;
        }

        saw_complete_error = true;
        last_complete_error = parser_error_to_rx(parsed);
        if (parsed == TZM1026_FRAME_COMMAND) {
            result->wrong_command = ack.command;
            result->wrong_command_count++;
        }
        /* Continue within the byte bound so a stale or noisy queued frame does
         * not hide a later valid response for the command being executed. */
    }

    result->partial_length = parser.frame_length;
    result->discarded_before_start = parser.discarded_bytes;
    if (result->partial_length > 0) result->status = SFM_RX_PARTIAL;
    else if (result->received_bytes == 0) result->status = SFM_RX_NO_BYTES;
    else if (saw_complete_error) result->status = last_complete_error;
    else result->status = SFM_RX_BAD_START;
    return result->status;
}

static bool clear_stale_rx(const char *phase, bool log_always)
{
    size_t buffered_bytes = 0;
    esp_err_t error = uart_get_buffered_data_len(s_uart_num, &buffered_bytes);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "UART%d RX buffer query phase=%s result=%s",
                s_uart_num, phase, esp_err_to_name(error));
        return false;
    }
    if (buffered_bytes == 0 && !log_always) return true;

    error = uart_flush_input(s_uart_num);
    ESP_LOGI(TAG, "UART%d RX clear phase=%s stale_bytes=%u api=uart_flush_input result=%s",
            s_uart_num, phase, (unsigned)buffered_bytes, esp_err_to_name(error));
    return error == ESP_OK;
}

static bool transmit_frame(const uint8_t frame[TZM1026_SFM_FRAME_SIZE],
                           const char *trace_label, bool trace_bytes)
{
    if (trace_bytes) diagnostic_hex(trace_label, frame, TZM1026_SFM_FRAME_SIZE);
    int written = uart_write_bytes(s_uart_num, (const char *)frame,
            TZM1026_SFM_FRAME_SIZE);
    esp_err_t tx_done = written == (int)TZM1026_SFM_FRAME_SIZE
            ? uart_wait_tx_done(s_uart_num, pdMS_TO_TICKS(SFM_TX_TIMEOUT_MS))
            : ESP_FAIL;
    if (written != (int)TZM1026_SFM_FRAME_SIZE || tx_done != ESP_OK) {
        ESP_LOGE(TAG, "UART%d command=0x%02X result=TX_ERROR written=%d/%u tx_done=%s",
                s_uart_num, frame[1], written, (unsigned)TZM1026_SFM_FRAME_SIZE,
                esp_err_to_name(tx_done));
        return false;
    }
    return true;
}

static void log_receive_failure(uint8_t command, uint32_t timeout_ms,
                                const sfm_receive_result_t *received)
{
    switch (received->status) {
    case SFM_RX_NO_BYTES:
        ESP_LOGW(TAG, "command=0x%02X result=NO_BYTES timeout_type=command timeout_ms=%u",
                command, (unsigned)timeout_ms);
        break;
    case SFM_RX_PARTIAL:
        ESP_LOGW(TAG, "command=0x%02X result=PARTIAL_FRAME received=%u/%u total_rx=%u timeout_type=command timeout_ms=%u",
                command, (unsigned)received->partial_length,
                (unsigned)TZM1026_SFM_FRAME_SIZE,
                (unsigned)received->received_bytes, (unsigned)timeout_ms);
        break;
    case SFM_RX_BAD_START:
        ESP_LOGW(TAG, "command=0x%02X result=BAD_START discarded=%u total_rx=%u",
                command, (unsigned)received->discarded_before_start,
                (unsigned)received->received_bytes);
        break;
    case SFM_RX_BAD_END:
        ESP_LOGW(TAG, "command=0x%02X result=BAD_END received=0x%02X expected=0xF5 checksum=not_accepted",
                command, received->candidate_frame[7]);
        break;
    case SFM_RX_BAD_RESERVED:
        ESP_LOGW(TAG, "command=0x%02X result=BAD_RESERVED received=0x%02X expected=0x00 checksum=not_accepted",
                command, received->candidate_frame[5]);
        break;
    case SFM_RX_BAD_CHECKSUM:
        ESP_LOGW(TAG, "command=0x%02X result=BAD_CHECKSUM received=0x%02X expected=0x%02X",
                command, received->candidate_frame[6],
                tzm1026_sfm_checksum(received->candidate_frame));
        break;
    case SFM_RX_WRONG_COMMAND:
        ESP_LOGW(TAG, "command=0x%02X result=WRONG_ACK_COMMAND received=0x%02X checksum=valid",
                command, received->wrong_command);
        break;
    case SFM_RX_UART_ERROR:
        ESP_LOGE(TAG, "command=0x%02X result=UART_RX_ERROR total_rx=%u",
                command, (unsigned)received->received_bytes);
        break;
    case SFM_RX_COMPLETE:
    default:
        break;
    }
}

static sfm_transaction_status_t execute_command(
        const uint8_t command[TZM1026_SFM_FRAME_SIZE], uint32_t timeout_ms,
        tzm1026_ack_t *ack)
{
    const char *tx_label = "TZM1026 TX";
    const char *rx_label = "TZM1026 RX";
    if (command[1] == SFM_PROBE_COMMAND) {
        tx_label = "TM1026 PROBE 0x09 TX";
        rx_label = "TM1026 PROBE 0x09 RX";
    } else if (command[1] == SFM_RECOGNITION_1VN_COMMAND) {
        tx_label = "TM1026 RECOGNITION 0x0C TX";
        rx_label = "TM1026 RECOGNITION 0x0C RX";
    }
    sfm_receive_result_t received;
    memset(&received, 0, sizeof(received));
    int64_t started_us = esp_timer_get_time();
    if (!clear_stale_rx("before_command", false)) {
        report_transaction_diag(command[1], SFM_RX_UART_ERROR, &received,
                started_us);
        return SFM_TRANSACTION_HARDWARE_ERROR;
    }
    if (!transmit_frame(command, tx_label, true)) {
        report_transaction_diag(command[1], SFM_RX_UART_ERROR, &received,
                started_us);
        return SFM_TRANSACTION_HARDWARE_ERROR;
    }

    sfm_rx_status_t receive_status = receive_matching_ack(
            command[1], timeout_ms, &received);
    diagnostic_hex(rx_label, received.raw_bytes, received.raw_length);
    report_transaction_diag(command[1], receive_status, &received, started_us);
    if (receive_status == SFM_RX_COMPLETE) {
        *ack = received.ack;
        if (received.wrong_command_count > 0) {
            ESP_LOGW(TAG, "command=0x%02X ignored_unexpected_ack_count=%u last_unexpected_command=0x%02X before_matching_response",
                    command[1], (unsigned)received.wrong_command_count,
                    received.wrong_command);
        }
        ESP_LOGI(TAG, "command=0x%02X result=VALID_ACK checksum=valid ack_command=match Q1=0x%02X Q2=0x%02X Q3=0x%02X noise_discarded=%u",
                command[1], ack->q1, ack->q2, ack->q3,
                (unsigned)received.discarded_before_start);
        return SFM_TRANSACTION_OK;
    }

    log_receive_failure(command[1], timeout_ms, &received);
    if (receive_status == SFM_RX_NO_BYTES) return SFM_TRANSACTION_TIMEOUT;
    if (receive_status == SFM_RX_UART_ERROR) {
        return SFM_TRANSACTION_HARDWARE_ERROR;
    }
    return SFM_TRANSACTION_MALFORMED;
}

static bool perform_fast_handshake(void)
{
    uint8_t wake_frame[TZM1026_SFM_FRAME_SIZE];
    build_command(SFM_FAST_HANDSHAKE_COMMAND, 0, 0, 0, wake_frame);
    int64_t deadline_us = esp_timer_get_time() +
            (int64_t)SFM_FAST_HANDSHAKE_OVERALL_TIMEOUT_MS * 1000;
    unsigned attempts = 0;
    unsigned no_bytes = 0;
    unsigned partial_frames = 0;
    unsigned malformed_frames = 0;
    unsigned wrong_commands = 0;
    unsigned wrong_status = 0;
    bool wake_acknowledged = false;
    sfm_receive_result_t last_received = {0};

    while (esp_timer_get_time() < deadline_us) {
        int64_t attempt_started_us = esp_timer_get_time();
        attempts++;
        if (!transmit_frame(wake_frame, "TM1026 FAST_HANDSHAKE 0xFE TX",
                attempts == 1U)) {
            return false;
        }

        sfm_receive_result_t received;
        sfm_rx_status_t status = receive_matching_ack(
                SFM_FAST_HANDSHAKE_COMMAND,
                SFM_FAST_HANDSHAKE_INTERVAL_MS, &received);
        last_received = received;
        if (status == SFM_RX_COMPLETE) {
            if (received.ack.q3 == SFM_ACK_FAIL || received.ack.q3 == SFM_ACK_SUCCESS || received.ack.q3 == 0x00 || received.ack.q3 == 0x01) {
                diagnostic_hex("TM1026 FAST_HANDSHAKE 0xFE RX",
                        received.raw_bytes, received.raw_length);
                ESP_LOGI(TAG, "handshake command=0xFE result=VALID_0xFE_RESPONSE checksum=valid ack_command=match status=0x%02X attempts=%u",
                        received.ack.q3, attempts);
                wake_acknowledged = true;
                break;
            }
            wrong_status++;
        } else if (status == SFM_RX_NO_BYTES) no_bytes++;
        else if (status == SFM_RX_PARTIAL) partial_frames++;
        else if (status == SFM_RX_WRONG_COMMAND) wrong_commands++;
        else malformed_frames++;

        int64_t elapsed_us = esp_timer_get_time() - attempt_started_us;
        int64_t interval_us = (int64_t)SFM_FAST_HANDSHAKE_INTERVAL_MS * 1000;
        if (elapsed_us < interval_us) {
            TickType_t delay_ticks = pdMS_TO_TICKS(
                    (interval_us - elapsed_us + 999) / 1000);
            if (delay_ticks > 0) vTaskDelay(delay_ticks);
        }
    }

    if (!wake_acknowledged) {
        diagnostic_hex("TM1026 FAST_HANDSHAKE final RX",
                last_received.raw_bytes, last_received.raw_length);
        const char *classification = wrong_status > 0 &&
                last_received.status == SFM_RX_COMPLETE
                ? "UNEXPECTED_STATUS" : rx_status_name(last_received.status);
        ESP_LOGE(TAG, "handshake command=0xFE result=%s timeout_type=overall timeout_ms=%u attempts=%u no_bytes=%u partial=%u malformed=%u wrong_command=%u wrong_status=%u",
                classification,
                (unsigned)SFM_FAST_HANDSHAKE_OVERALL_TIMEOUT_MS, attempts,
                no_bytes, partial_frames, malformed_frames, wrong_commands,
                wrong_status);
        return false;
    }

    if (!clear_stale_rx("after_valid_0xFE", true)) return false;
    vTaskDelay(pdMS_TO_TICKS(50));
    return true;
}

static bool perform_probe(void)
{
    uint8_t command[TZM1026_SFM_FRAME_SIZE];
    build_command(SFM_PROBE_COMMAND, 0, 0, 0, command);
    tzm1026_ack_t ack;
    sfm_transaction_status_t transaction = execute_command(
            command, SFM_PROBE_TIMEOUT_MS, &ack);
    if (transaction != SFM_TRANSACTION_OK) {
        ESP_LOGE(TAG, "probe command=0x09 module_detected=0 transaction_status=%d",
                transaction);
        return false;
    }
    uint16_t user_count = 0;
    if (!tzm1026_decode_user_count(&ack, &user_count)) {
        ESP_LOGE(TAG, "probe command=0x09 module_detected=1 checksum=valid ack_command=match Q1=0x%02X Q2=0x%02X Q3=0x%02X plausible_user_count=0 fingerprint_ready=0",
                ack.q1, ack.q2, ack.q3);
        return false;
    }

    ESP_LOGI(TAG, "probe command=0x09 module_detected=1 status=success plausible_user_count=1 user_count=%u",
            user_count);
    return true;
}

static bool synchronize_and_probe(void)
{
    s_initialized = false;
    if (!perform_fast_handshake()) return false;
    if (!perform_probe()) return false;
    s_initialized = true;
    return true;
}

static bool interrupt_acquisition(void)
{
    uint8_t interrupt_frame[TZM1026_SFM_FRAME_SIZE];
    build_command(SFM_FAST_HANDSHAKE_COMMAND, 0, 0, 0, interrupt_frame);
    if (!transmit_frame(interrupt_frame, "TM1026 INTERRUPT 0xFE TX", true)) {
        ESP_LOGE(TAG, "recognition interrupt result=TX_ERROR");
        return false;
    }

    sfm_receive_result_t received;
    sfm_rx_status_t status = receive_matching_ack(
            SFM_FAST_HANDSHAKE_COMMAND, SFM_INTERRUPT_TIMEOUT_MS, &received);
    diagnostic_hex("TM1026 INTERRUPT 0xFE RX", received.raw_bytes,
            received.raw_length);
    if (status != SFM_RX_COMPLETE) {
        log_receive_failure(SFM_FAST_HANDSHAKE_COMMAND,
                SFM_INTERRUPT_TIMEOUT_MS, &received);
        ESP_LOGE(TAG, "recognition interrupt result=%s synchronization=unknown",
                rx_status_name(status));
        return false;
    }
    if (received.ack.q3 != SFM_ACK_FAIL) {
        ESP_LOGE(TAG, "recognition interrupt result=UNEXPECTED_STATUS command=0xFE status=0x%02X",
                received.ack.q3);
        return false;
    }
    ESP_LOGI(TAG, "recognition interrupt result=VALID_RESPONSE command=0xFE checksum=valid status=0x01(TA_FAIL)");
    return true;
}

static tzm1026_scan_status_t transaction_to_scan_status(
        sfm_transaction_status_t status)
{
    if (status == SFM_TRANSACTION_TIMEOUT) return TZM1026_SCAN_TIMEOUT;
    if (status == SFM_TRANSACTION_HARDWARE_ERROR) {
        return TZM1026_SCAN_HARDWARE_ERROR;
    }
    return TZM1026_SCAN_MALFORMED;
}

void tzm1026_deinit(void)
{
    if (s_command_in_progress) {
        ESP_LOGE(TAG, "UART%d deinit refused while fingerprint command is in progress",
                s_uart_num);
        return;
    }
    s_initialized = false;
    if (s_uart_driver_installed) {
        (void)uart_driver_delete(s_uart_num);
        s_uart_driver_installed = false;
    }
}

bool tzm1026_init(int uart_num, int tx_pin, int rx_pin, int touch_pin,
                  int touch_active_level, int baud_rate)
{
    if (s_uart_driver_installed) tzm1026_deinit();
    s_uart_num = uart_num;
    s_initialized = false;
    s_command_in_progress = false;
    s_touch_pin = touch_pin;
    s_touch_active_level = touch_active_level;
    s_tx_pin = tx_pin;
    s_rx_pin = rx_pin;
    s_baud_rate = baud_rate;
    if (!GPIO_IS_VALID_OUTPUT_GPIO(tx_pin) || !GPIO_IS_VALID_GPIO(rx_pin) ||
            !GPIO_IS_VALID_GPIO(touch_pin) ||
            (touch_active_level != 0 && touch_active_level != 1)) {
        ESP_LOGE(TAG, "invalid GPIO configuration TX=%d RX=%d TOUCH=%d active=%d",
                tx_pin, rx_pin, touch_pin, touch_active_level);
        return false;
    }

    gpio_config_t touch_config = {
        .pin_bit_mask = 1ULL << touch_pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&touch_config) != ESP_OK) {
        ESP_LOGE(TAG, "TOUCH_OUT GPIO configuration failed");
        return false;
    }

    uart_config_t uart_config = {
        .baud_rate = baud_rate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t error = uart_driver_install(
            s_uart_num, UART_RX_BUFFER_SIZE, 0, 0, NULL, 0);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "UART driver install failed: %s", esp_err_to_name(error));
        return false;
    }
    s_uart_driver_installed = true;

    /* Candidate configurations to auto-probe in case of TX/RX swap or baud variation */
    const struct {
        int tx;
        int rx;
        int baud;
    } candidates[] = {
        {tx_pin, rx_pin, baud_rate},
        {tx_pin, rx_pin, 115200},
        {tx_pin, rx_pin, 9600},
        {rx_pin, tx_pin, baud_rate},
        {rx_pin, tx_pin, 115200},
        {rx_pin, tx_pin, 9600},
    };

    bool detected = false;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        uart_config.baud_rate = candidates[i].baud;
        if (uart_param_config(s_uart_num, &uart_config) != ESP_OK) continue;
        if (uart_set_pin(s_uart_num, candidates[i].tx, candidates[i].rx,
                         UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) continue;

        s_tx_pin = candidates[i].tx;
        s_rx_pin = candidates[i].rx;
        s_baud_rate = candidates[i].baud;

        ESP_LOGI(TAG, "Probing TM1026 candidate #%u: ESP_TX=%d ESP_RX=%d baud=%d...",
                 (unsigned)(i + 1), s_tx_pin, s_rx_pin, s_baud_rate);

        if (synchronize_and_probe()) {
            detected = true;
            ESP_LOGI(TAG, "[SUCCESS] TM1026 detected on ESP_TX=%d ESP_RX=%d baud=%d!",
                     s_tx_pin, s_rx_pin, s_baud_rate);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    int touch_level = tzm1026_touch_level();
    ESP_LOGI(TAG, "TOUCH_OUT level=%d active_level=%d touched=%d phase=startup",
            touch_level, s_touch_active_level,
            touch_level == s_touch_active_level);

    if (!detected) {
        ESP_LOGE(TAG, "TM1026 startup probe failed on all candidates; fingerprint remains isolated offline");
        tzm1026_deinit();
        return false;
    }
    ESP_LOGI(TAG, "TM1026 ready UART%d baud=%d 8N1 ESP_TX=%d ESP_RX=%d TOUCH=%d",
            s_uart_num, s_baud_rate, s_tx_pin, s_rx_pin, s_touch_pin);
    return true;
}

bool tzm1026_recover(void)
{
    if (!s_uart_driver_installed || s_command_in_progress) {
        ESP_LOGE(TAG, "TM1026 recovery unavailable driver_installed=%d command_in_progress=%d",
                s_uart_driver_installed, s_command_in_progress);
        return false;
    }
    ESP_LOGW(TAG, "TM1026 recovery starting on existing UART%d; driver remains installed",
            s_uart_num);
    bool recovered = synchronize_and_probe();
    ESP_LOGI(TAG, "TM1026 recovery result=%s UART_driver_reinitialized=0",
            recovered ? "ready" : "offline");
    return recovered;
}

bool tzm1026_is_ready(void)
{
    return s_initialized;
}

bool tzm1026_is_touched(void)
{
    return s_initialized && tzm1026_touch_level() == s_touch_active_level;
}

int tzm1026_touch_level(void)
{
    if (!GPIO_IS_VALID_GPIO(s_touch_pin)) return -1;
    return gpio_get_level((gpio_num_t)s_touch_pin);
}

tzm1026_scan_status_t tzm1026_scan_finger(uint16_t *page_id,
                                          uint16_t *match_score)
{
    if (!s_initialized || page_id == NULL || match_score == NULL) {
        return TZM1026_SCAN_HARDWARE_ERROR;
    }
    *page_id = 0;
    *match_score = 0;
    if (!tzm1026_is_touched()) return TZM1026_SCAN_NO_FINGER;

    uint8_t command[TZM1026_SFM_FRAME_SIZE];
    build_command(SFM_RECOGNITION_1VN_COMMAND, 0, 0, 0, command);
    tzm1026_ack_t ack;
    s_command_in_progress = true;
    sfm_transaction_status_t transaction = execute_command(
            command, SFM_RECOGNITION_TIMEOUT_MS, &ack);
    if (transaction != SFM_TRANSACTION_OK) {
        bool interrupted = interrupt_acquisition();
        s_command_in_progress = false;
        s_initialized = false;
        ESP_LOGW(TAG, "recognition command=0x0C aborted=%d ready=0 recovery_required=1",
                interrupted);
        return transaction_to_scan_status(transaction);
    }
    s_command_in_progress = false;

    tzm1026_recognition_result_t recognition;
    switch (tzm1026_decode_recognition(&ack, &recognition)) {
    case TZM1026_RECOGNITION_MATCH:
        *page_id = recognition.user_id;
        /* The 0x0C ACK carries no score; main logs confidence=not_reported. */
        ESP_LOGI(TAG, "recognition command=0x0C result=MATCH user_id=%u role=0x%02X",
                recognition.user_id, recognition.role);
        return TZM1026_SCAN_MATCH;
    case TZM1026_RECOGNITION_NO_MATCH:
        ESP_LOGI(TAG, "recognition command=0x0C result=NO_MATCH access_event=denied");
        return TZM1026_SCAN_NO_MATCH;
    case TZM1026_RECOGNITION_INTERRUPTED:
        ESP_LOGW(TAG, "recognition command=0x0C result=INTERRUPTED status=0x18 access_event=denied");
        return TZM1026_SCAN_TIMEOUT;
    case TZM1026_RECOGNITION_INVALID:
        return TZM1026_SCAN_MALFORMED;
    case TZM1026_RECOGNITION_UNVERIFIED:
    default:
        ESP_LOGW(TAG, "recognition command=0x0C result=UNVERIFIED_SEMANTICS Q1=0x%02X Q2=0x%02X Q3=0x%02X observed_user_id=%u access_event=blocked",
                ack.q1, ack.q2, ack.q3, recognition.user_id);
        /* Q3=0x83 and every other undocumented tuple stay denied until
         * controlled captures for this exact module revision prove them. */
        return TZM1026_SCAN_UNVERIFIED;
    }
}

/*
 * Shared wrapper for the single-transaction maintenance commands (0x09, 0x0D,
 * 0x04). Any transport failure invalidates synchronization so the owner task
 * must run bounded recovery before the module is trusted again.
 */
static bool run_maintenance_command(uint8_t command_byte, uint8_t p1,
                                    uint8_t p2, uint8_t p3,
                                    uint32_t timeout_ms, tzm1026_ack_t *ack)
{
    if (!s_initialized || s_command_in_progress) {
        ESP_LOGE(TAG, "command=0x%02X refused ready=%d command_in_progress=%d",
                command_byte, s_initialized, s_command_in_progress);
        return false;
    }
    uint8_t command[TZM1026_SFM_FRAME_SIZE];
    build_command(command_byte, p1, p2, p3, command);
    s_command_in_progress = true;
    sfm_transaction_status_t transaction = execute_command(
            command, timeout_ms, ack);
    s_command_in_progress = false;
    if (transaction != SFM_TRANSACTION_OK) {
        s_initialized = false;
        ESP_LOGW(TAG, "command=0x%02X transaction_status=%d ready=0 recovery_required=1",
                command_byte, transaction);
        return false;
    }
    return true;
}

bool tzm1026_get_user_count(uint16_t *out_count)
{
    tzm1026_ack_t ack;
    if (out_count == NULL ||
            !run_maintenance_command(TZM1026_CMD_USER_COUNT, 0, 0, 0,
                    SFM_PROBE_TIMEOUT_MS, &ack)) {
        return false;
    }
    if (!tzm1026_decode_user_count(&ack, out_count)) {
        ESP_LOGW(TAG, "command=0x09 result=IMPLAUSIBLE_COUNT Q1=0x%02X Q2=0x%02X Q3=0x%02X",
                ack.q1, ack.q2, ack.q3);
        return false;
    }
    return true;
}

bool tzm1026_get_unused_user_id(uint16_t *out_user_id)
{
    if (out_user_id == NULL) return false;
    tzm1026_ack_t ack;
    if (run_maintenance_command(TZM1026_CMD_UNUSED_USER_ID, 0, 0, 0,
                    SFM_PROBE_TIMEOUT_MS, &ack)) {
        if (tzm1026_decode_unused_user_id(&ack, out_user_id)) {
            return true;
        }
        ESP_LOGW(TAG, "command=0x0D result=INVALID_UNUSED_ID Q1=0x%02X Q2=0x%02X Q3=0x%02X; falling back to count+1",
                ack.q1, ack.q2, ack.q3);
    }
    uint16_t count = 0;
    if (tzm1026_get_user_count(&count) && count < TZM1026_MAX_USER_ID) {
        *out_user_id = count + 1;
        ESP_LOGI(TAG, "derived unused user_id=%u from user_count=%u", *out_user_id, count);
        return true;
    }
    return false;
}

bool tzm1026_delete_user(uint16_t user_id)
{
    if (user_id == 0U || user_id > TZM1026_MAX_USER_ID) {
        ESP_LOGE(TAG, "delete command=0x04 refused user_id=%u out_of_range", user_id);
        return false;
    }
    tzm1026_ack_t ack;
    if (!run_maintenance_command(TZM1026_CMD_DELETE_USER,
            (uint8_t)(user_id >> 8), (uint8_t)(user_id & 0xFFU), 0,
            SFM_DELETE_TIMEOUT_MS, &ack)) {
        return false;
    }
    tzm1026_op_status_t status = tzm1026_decode_delete_ack(&ack);
    if (status != TZM1026_OP_SUCCESS) {
        ESP_LOGW(TAG, "delete command=0x04 user_id=%u status=%d Q3=0x%02X denied",
                user_id, status, ack.q3);
        return false;
    }
    /* No user-ID echo is proven for this module revision: this only means
     * "delete 0x04 acknowledged success", nothing stronger. */
    ESP_LOGI(TAG, "delete command=0x04 user_id=%u result=ACK_SUCCESS id_echo=unproven",
            user_id);
    return true;
}

/* Debounced TOUCH_OUT wait used between enrollment stages; feeds the task
 * watchdog every poll so the operator wait never trips the TWDT. */
static bool wait_for_debounced_touch(bool want_present)
{
    int inactive_level = s_touch_active_level == 1 ? 0 : 1;
    int target_level = want_present ? s_touch_active_level : inactive_level;
    int64_t debounce_us = want_present
            ? SFM_TOUCH_PRESS_DEBOUNCE_US : SFM_TOUCH_RELEASE_DEBOUNCE_US;
    int64_t deadline_us = esp_timer_get_time() +
            (int64_t)SFM_ENROLL_TOUCH_TIMEOUT_MS * 1000;
    int64_t stable_since_us = -1;

    while (esp_timer_get_time() < deadline_us) {
        if (tzm1026_touch_level() == target_level) {
            int64_t now_us = esp_timer_get_time();
            if (stable_since_us < 0) stable_since_us = now_us;
            else if (now_us - stable_since_us >= debounce_us) return true;
        } else {
            stable_since_us = -1;
        }
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(SFM_ENROLL_TOUCH_POLL_MS));
    }
    ESP_LOGW(TAG, "enroll touch_wait want_present=%d result=TIMEOUT timeout_ms=%u",
            want_present, (unsigned)SFM_ENROLL_TOUCH_TIMEOUT_MS);
    return false;
}

typedef struct {
    void (*show)(void *ctx, fp_maintenance_ui_t state);
    void *show_ctx;
} sfm_enroll_bridge_t;

static void enroll_bridge_show(void *ctx, fp_maintenance_ui_t state)
{
    const sfm_enroll_bridge_t *bridge = ctx;
    if (bridge->show != NULL) bridge->show(bridge->show_ctx, state);
}

static bool enroll_bridge_wait_touch(void *ctx, bool want_present)
{
    (void)ctx;
    return wait_for_debounced_touch(want_present);
}

static tzm1026_enroll_io_status_t enroll_bridge_transact(
        void *ctx, const uint8_t frame[TZM1026_SFM_FRAME_SIZE],
        tzm1026_ack_t *out_ack)
{
    (void)ctx;
    sfm_transaction_status_t transaction = execute_command(
            frame, SFM_ENROLL_STAGE_TIMEOUT_MS, out_ack);
    if (transaction == SFM_TRANSACTION_OK) return TZM1026_ENROLL_IO_OK;
    /* Abort any in-flight acquisition and force bounded recovery before the
     * module is trusted again, exactly like a failed recognition. */
    bool interrupted = interrupt_acquisition();
    s_initialized = false;
    ESP_LOGW(TAG, "enroll command=0x%02X aborted=%d ready=0 recovery_required=1",
            frame[1], interrupted);
    return transaction == SFM_TRANSACTION_TIMEOUT
            ? TZM1026_ENROLL_IO_TIMEOUT : TZM1026_ENROLL_IO_ERROR;
}

tzm1026_op_status_t tzm1026_enroll_3c3r(uint16_t user_id,
        void (*show)(void *ctx, fp_maintenance_ui_t state), void *show_ctx)
{
    if (!s_initialized || s_command_in_progress) {
        ESP_LOGE(TAG, "enroll refused ready=%d command_in_progress=%d",
                s_initialized, s_command_in_progress);
        return TZM1026_OP_COMM_ERROR;
    }
    sfm_enroll_bridge_t bridge = { .show = show, .show_ctx = show_ctx };
    tzm1026_enroll_io_t io = {
        .ctx = &bridge,
        .show = enroll_bridge_show,
        .wait_touch = enroll_bridge_wait_touch,
        .transact = enroll_bridge_transact,
    };
    /* Guarded like recognition: deinit/recover are refused while a 3C3R
     * stage may be acquiring, so the UART is never deleted mid-acquisition. */
    s_command_in_progress = true;
    tzm1026_op_status_t status = tzm1026_enroll_3c3r_run(&io, user_id);
    s_command_in_progress = false;
    ESP_LOGI(TAG, "enroll 3C3R user_id=%u status=%d", user_id, status);
    return status;
}
