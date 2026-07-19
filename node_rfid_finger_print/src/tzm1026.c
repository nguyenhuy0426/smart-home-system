#include "tzm1026.h"
#include "tzm1026_protocol.h"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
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
#define SFM_SYNC_TIMEOUT_MS 30U
#define SFM_PROBE_TIMEOUT_MS 800U
#define SFM_RECOGNITION_TIMEOUT_MS 3500U
#define SFM_INTERRUPT_TIMEOUT_MS 300U
#define SFM_TX_TIMEOUT_MS 100U
#define SFM_MAX_RX_BYTES 32U

typedef enum {
    SFM_RX_COMPLETE = 0,
    SFM_RX_NO_BYTES,
    SFM_RX_PARTIAL,
    SFM_RX_BAD_START,
    SFM_RX_BAD_END,
    SFM_RX_BAD_RESERVED,
    SFM_RX_BAD_CHECKSUM,
    SFM_RX_WRONG_COMMAND,
    SFM_RX_UART_ERROR,
} sfm_rx_status_t;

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
    if (!clear_stale_rx("before_command", false)) {
        return SFM_TRANSACTION_HARDWARE_ERROR;
    }
    if (!transmit_frame(command, tx_label, true)) {
        return SFM_TRANSACTION_HARDWARE_ERROR;
    }

    sfm_receive_result_t received;
    sfm_rx_status_t receive_status = receive_matching_ack(
            command[1], timeout_ms, &received);
    diagnostic_hex(rx_label, received.raw_bytes, received.raw_length);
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
            if (received.ack.q3 == SFM_ACK_FAIL) {
                diagnostic_hex("TM1026 FAST_HANDSHAKE 0xFE RX",
                        received.raw_bytes, received.raw_length);
                ESP_LOGI(TAG, "handshake command=0xFE result=VALID_0xFE_RESPONSE checksum=valid ack_command=match status=0x01(TA_FAIL) attempts=%u",
                        attempts);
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

    uint8_t sync_frame[TZM1026_SFM_FRAME_SIZE];
    build_command(SFM_SYNC_COMMAND, 0, 0, 0, sync_frame);
    if (!transmit_frame(sync_frame, "TM1026 SYNC 0xFD TX", true)) return false;

    sfm_receive_result_t sync_received;
    sfm_rx_status_t sync_status = receive_matching_ack(
            SFM_SYNC_COMMAND, SFM_SYNC_TIMEOUT_MS, &sync_received);
    diagnostic_hex("TM1026 SYNC 0xFD RX", sync_received.raw_bytes,
            sync_received.raw_length);
    if (sync_status != SFM_RX_COMPLETE) {
        log_receive_failure(SFM_SYNC_COMMAND, SFM_SYNC_TIMEOUT_MS,
                &sync_received);
        ESP_LOGE(TAG, "handshake command=0xFD result=%s synchronization=failed",
                rx_status_name(sync_status));
        return false;
    }
    bool used_zero_compatibility = false;
    if (sync_received.ack.q3 == SFM_ACK_SUCCESS &&
            CONFIG_ACCESS_TZM1026_FD_Q3_ZERO_COMPAT &&
            tzm1026_fd_zero_compat_frame_valid(sync_received.raw_bytes,
                    sync_received.raw_length)) {
        used_zero_compatibility = true;
    } else if (sync_received.ack.q3 != SFM_ACK_FAIL) {
        ESP_LOGE(TAG, "handshake command=0xFD result=UNEXPECTED_STATUS checksum=valid ack_command=match status=0x%02X expected=0x01(TA_FAIL)",
                sync_received.ack.q3);
        return false;
    }

    if (sync_received.wrong_command_count > 0) {
        ESP_LOGW(TAG, "handshake command=0xFD ignored_unexpected_ack_count=%u last_unexpected_command=0x%02X before_matching_response",
                (unsigned)sync_received.wrong_command_count,
                sync_received.wrong_command);
    }

    if (used_zero_compatibility) {
        ESP_LOGW(TAG, "handshake command=0xFD result=VALID_COMPAT_0xFD_SYNC_RESPONSE frame_length=8 checksum=valid ack_command=match reserved=0x00 status=0x00 compatibility=enabled synchronization=complete");
    } else {
        ESP_LOGI(TAG, "handshake command=0xFD result=VALID_0xFD_SYNC_RESPONSE checksum=valid ack_command=match status=0x01(TA_FAIL) synchronization=complete");
    }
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
        .pull_down_en = touch_active_level == 1
                ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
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
    error = uart_param_config(s_uart_num, &uart_config);
    if (error == ESP_OK) {
        error = uart_set_pin(s_uart_num, tx_pin, rx_pin,
                UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "UART fingerprint configuration failed: %s",
                esp_err_to_name(error));
        tzm1026_deinit();
        return false;
    }

    ESP_LOGI(TAG, "UART%d config baud=%d data_bits=8 parity=none stop_bits=1 flow_control=none TX_GPIO=%d RX_GPIO=%d TOUCH_OUT_GPIO=%d TTL=3.3V startup=bounded_fast_handshake",
            s_uart_num, s_baud_rate, s_tx_pin, s_rx_pin, s_touch_pin);
    int touch_level = tzm1026_touch_level();
    ESP_LOGI(TAG, "TOUCH_OUT level=%d active_level=%d touched=%d phase=startup",
            touch_level, s_touch_active_level,
            touch_level == s_touch_active_level);

    if (!synchronize_and_probe()) {
        ESP_LOGE(TAG, "TM1026 startup synchronization/probe failed; fingerprint remains isolated offline");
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

    tzm1026_recognition_observation_t observation;
    if (tzm1026_observe_recognition(&ack, &observation) !=
            TZM1026_RECOGNITION_UNVERIFIED) {
        return TZM1026_SCAN_MALFORMED;
    }
    ESP_LOGW(TAG, "recognition command=0x0C result=UNVERIFIED_SEMANTICS Q1=0x%02X Q2=0x%02X Q3=0x%02X observed_user_id=%u access_event=blocked",
            ack.q1, ack.q2, ack.q3, observation.observed_user_id);
    /* The connected TM1026M has produced Q3=0x00 and Q3=0x83. Available
     * protocol revisions disagree about the meaning of Q3=0x00, and none of
     * the matching documentation identifies 0x83. Do not translate even a
     * structurally valid response into MATCH, NO_USER, timeout, or success
     * until controlled captures for this exact module revision prove it. */
    return TZM1026_SCAN_UNVERIFIED;
}
