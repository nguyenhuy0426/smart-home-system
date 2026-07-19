#include "wifi_provisioning.h"
#include "runtime_coordinator.h"

#include "nvs_config.h"
#include "wifi_manager.h"
#include "wifi_portal_parser.h"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mbedtls/md.h"

#include <stdio.h>
#include <string.h>

#define TAG "WIFI_PROVISIONING"
#define PROVISIONING_HTTP_PORT 80U
#define PROVISIONING_CONNECT_ATTEMPTS 3U
#define PROVISIONING_CONNECT_TIMEOUT_MS 65000U
#define PROVISIONING_TASK_STACK_BYTES 5120U
#define PROVISIONING_TASK_PRIORITY 4U

typedef enum {
    PORTAL_STATE_IDLE = 0,
    PORTAL_STATE_READY,
    PORTAL_STATE_SCANNING,
    PORTAL_STATE_SAVING,
    PORTAL_STATE_CONNECTING,
    PORTAL_STATE_CONNECTED,
    PORTAL_STATE_FAILED,
} portal_state_t;

static SemaphoreHandle_t s_lock;
static httpd_handle_t s_attached_server;
static httpd_handle_t s_owned_server;
static uint16_t s_server_port;
static wifi_provisioning_connected_callback_t s_connected_callback;
static void *s_connected_context;
static wifi_credentials_t s_pending_credentials;
static char s_ap_ssid[WIFI_SSID_MAX_BYTES + 1U];
static char s_ap_password[WIFI_PASSWORD_MAX_BYTES + 2U];
static char s_ap_ipv4[16];
static char s_csrf_token[33];
static char s_message[80] = "Provisioning is inactive";
static portal_state_t s_state = PORTAL_STATE_IDLE;
static wifi_provisioning_stats_t s_stats;
static bool s_activation_in_progress;

static const char *state_name(portal_state_t state)
{
    switch (state) {
    case PORTAL_STATE_READY: return "ready";
    case PORTAL_STATE_SCANNING: return "scanning";
    case PORTAL_STATE_SAVING: return "saving";
    case PORTAL_STATE_CONNECTING: return "connecting";
    case PORTAL_STATE_CONNECTED: return "connected";
    case PORTAL_STATE_FAILED: return "failed";
    case PORTAL_STATE_IDLE:
    default: return "idle";
    }
}

static void set_state(portal_state_t state, const char *message)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state = state;
    if (message != NULL) {
        (void)snprintf(s_message, sizeof(s_message), "%s", message);
    }
    xSemaphoreGive(s_lock);
}

static int hex_value(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static void encode_hex(const uint8_t *input, size_t length, char *output)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) {
        output[i * 2U] = hex[input[i] >> 4];
        output[i * 2U + 1U] = hex[input[i] & 0x0f];
    }
    output[length * 2U] = '\0';
}

static bool derive_ap_identity(void)
{
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP) != ESP_OK) return false;
    int ssid_length = snprintf(s_ap_ssid, sizeof(s_ap_ssid),
            "NodeCam-%02X%02X%02X", mac[3], mac[4], mac[5]);
    if (ssid_length <= 0 || (size_t)ssid_length >= sizeof(s_ap_ssid))
        return false;

    char auth_key[65];
    if (!nvs_config_load_auth_key(auth_key, sizeof(auth_key))) return false;
    uint8_t key_bytes[32];
    for (size_t i = 0; i < sizeof(key_bytes); ++i) {
        int high = hex_value(auth_key[i * 2U]);
        int low = hex_value(auth_key[i * 2U + 1U]);
        if (high < 0 || low < 0) {
            memset(auth_key, 0, sizeof(auth_key));
            memset(key_bytes, 0, sizeof(key_bytes));
            return false;
        }
        key_bytes[i] = (uint8_t)((high << 4) | low);
    }
    char input[80];
    int input_length = snprintf(input, sizeof(input),
            "node-camera-provisioning-v1:%s", s_ap_ssid);
    uint8_t digest[32];
    const mbedtls_md_info_t *sha256 = mbedtls_md_info_from_type(
            MBEDTLS_MD_SHA256);
    bool derived = input_length > 0 && (size_t)input_length < sizeof(input) &&
            sha256 != NULL && mbedtls_md_hmac(sha256, key_bytes,
                    sizeof(key_bytes), (const unsigned char *)input,
                    (size_t)input_length, digest) == 0;
    if (derived) encode_hex(digest, 12, s_ap_password);
    memset(auth_key, 0, sizeof(auth_key));
    memset(key_bytes, 0, sizeof(key_bytes));
    memset(digest, 0, sizeof(digest));
    memset(input, 0, sizeof(input));
    return derived;
}

static void new_csrf_token(void)
{
    uint8_t random[16];
    esp_fill_random(random, sizeof(random));
    encode_hex(random, sizeof(random), s_csrf_token);
    memset(random, 0, sizeof(random));
}

static bool request_arrived_on_ap(httpd_req_t *request)
{
    char ap_ipv4[16];
    if (request == NULL ||
            !wifi_manager_get_ap_ipv4(ap_ipv4, sizeof(ap_ipv4))) return false;
    int socket_fd = httpd_req_to_sockfd(request);
    struct sockaddr_storage local = {0};
    socklen_t length = sizeof(local);
    if (socket_fd < 0 || getsockname(socket_fd, (struct sockaddr *)&local,
                                    &length) != 0 ||
            local.ss_family != AF_INET) return false;
    const struct sockaddr_in *local_ipv4 = (const struct sockaddr_in *)&local;
    return local_ipv4->sin_addr.s_addr == inet_addr(ap_ipv4);
}

static bool request_is_allowed(httpd_req_t *request)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.request_count;
    bool active = s_stats.active;
    xSemaphoreGive(s_lock);
    if (active && request_arrived_on_ap(request)) return true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.interface_rejection_count;
    ++s_stats.request_error_count;
    xSemaphoreGive(s_lock);
    (void)httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                              "Provisioning is available only on the local AP");
    return false;
}

static bool constant_time_token_matches(const char *provided)
{
    unsigned difference = 0;
    for (size_t i = 0; i < sizeof(s_csrf_token); ++i)
        difference |= (unsigned char)provided[i] ^
                (unsigned char)s_csrf_token[i];
    return difference == 0;
}

static bool request_has_valid_csrf(httpd_req_t *request)
{
    size_t length = httpd_req_get_hdr_value_len(request,
                                                "X-Provisioning-CSRF");
    char provided[sizeof(s_csrf_token)] = {0};
    bool valid = length == sizeof(s_csrf_token) - 1U &&
            httpd_req_get_hdr_value_str(request, "X-Provisioning-CSRF",
                    provided, sizeof(provided)) == ESP_OK &&
            constant_time_token_matches(provided);
    memset(provided, 0, sizeof(provided));
    if (valid) return true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.csrf_rejection_count;
    ++s_stats.request_error_count;
    xSemaphoreGive(s_lock);
    (void)httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                              "Invalid provisioning request token");
    return false;
}

static void set_security_headers(httpd_req_t *request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(request, "Content-Security-Policy",
            "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
}

static esp_err_t send_text_status(httpd_req_t *request, const char *status,
                                  const char *message)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, message);
}

static const char s_page_prefix[] =
"<!doctype html><html lang=en><head><meta charset=utf-8>"
"<meta name=viewport content=\"width=device-width,initial-scale=1\">"
"<meta name=csrf content=\"";

static const char s_page_suffix[] =
"\"><title>Node Camera Wi-Fi</title><style>"
":root{color-scheme:light;--ink:#17211c;--muted:#627068;--line:#d9e2dc;--brand:#176b4d;--bg:#f4f7f5}*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.45 system-ui,sans-serif}.wrap{width:min(680px,calc(100% - 28px));margin:clamp(22px,7vw,72px) auto}.panel{background:#fff;border:1px solid var(--line);border-radius:18px;padding:clamp(20px,5vw,36px);box-shadow:0 16px 45px #183c2a12}h1{font-size:clamp(1.8rem,6vw,3rem);line-height:1.05;margin:0 0 12px}p{color:var(--muted)}.status{padding:12px 14px;border-radius:10px;background:#e9f3ee;color:#174d39;margin:22px 0}label{display:block;font-weight:650;margin:18px 0 7px}input,button{width:100%;min-height:48px;border-radius:10px;font:inherit}input{border:1px solid #afbeb5;padding:0 13px;background:#fff}button{border:0;background:var(--brand);color:#fff;font-weight:700;padding:11px 15px;cursor:pointer}button.alt{background:#e8efeb;color:#214a39;margin-bottom:8px;text-align:left}button:disabled{opacity:.55;cursor:wait}.row{display:grid;grid-template-columns:1fr auto;gap:10px}.row button{width:auto}.networks{margin-top:10px}.hint{font-size:.9rem}.foot{margin-top:24px;font-size:.85rem}@media(max-width:480px){.row{grid-template-columns:1fr}.row button{width:100%}}</style></head><body><main class=wrap><section class=panel>"
"<h1>Connect this camera</h1><p>Choose a nearby network or enter its exact name. The saved password is never returned by this page.</p>"
"<div id=status class=status role=status>Ready</div><div class=row><strong>Nearby networks</strong><button id=scan type=button>Scan</button></div><div id=networks class=networks></div>"
"<form id=form><label for=ssid>Wi-Fi name (SSID)</label><input id=ssid name=ssid maxlength=32 required autocomplete=off>"
"<label for=password>Wi-Fi password</label><input id=password name=password type=password minlength=8 maxlength=63 required autocomplete=new-password>"
"<p class=hint>8–63 printable characters. Existing credentials remain active in storage until this network reaches Got-IP.</p><button id=save type=submit>Save and connect</button></form>"
"<p class=foot>This temporary portal closes after a verified connection. Camera capture continues locally while network state changes.</p>"
"</section></main><script>const q=s=>document.querySelector(s),token=q('meta[name=csrf]').content,status=q('#status'),scan=q('#scan'),save=q('#save'),nets=q('#networks'),ssid=q('#ssid');let submitted=false,last='ready';function show(s,m){last=s;status.textContent=m||s;save.disabled=['saving','connecting','retrying'].includes(s);scan.disabled=save.disabled}async function json(path,opt={}){opt.cache='no-store';const r=await fetch(path,opt);if(!r.ok)throw Error(await r.text());return r.json()}async function poll(){try{const x=await json('/api/provisioning/status');show(x.state,x.message);if(x.state==='connected')submitted=false}catch(e){if(submitted&&last!=='connected')show('connecting','The portal is switching networks. Reconnect to the provisioning AP if this does not complete.')}setTimeout(poll,1000)}scan.onclick=async()=>{show('scanning','Scanning nearby networks…');nets.replaceChildren();try{const x=await json('/api/provisioning/scan');for(const n of x.networks){const b=document.createElement('button');b.type='button';b.className='alt';b.textContent=`${n.ssid}  (${n.rssi} dBm${n.secure?', secured':''})`;b.onclick=()=>{ssid.value=n.ssid;ssid.focus()};nets.append(b)}if(!x.networks.length)nets.textContent='No supported broadcast SSIDs found.';show('ready','Scan complete. Choose a network or enter one manually.')}catch(e){show('failed',e.message)}};q('#form').onsubmit=async e=>{e.preventDefault();submitted=true;show('saving','Saving a protected candidate…');const body=new URLSearchParams(new FormData(e.target));try{await json('/api/provisioning/credentials',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-Provisioning-CSRF':token},body});show('connecting','Connecting with bounded retries…')}catch(e){submitted=false;show('failed',e.message)}};poll();</script></body></html>";

static esp_err_t page_handler(httpd_req_t *request)
{
    if (!request_is_allowed(request)) return ESP_FAIL;
    set_security_headers(request);
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    if (httpd_resp_send_chunk(request, s_page_prefix,
            HTTPD_RESP_USE_STRLEN) != ESP_OK ||
            httpd_resp_send_chunk(request, s_csrf_token,
            HTTPD_RESP_USE_STRLEN) != ESP_OK ||
            httpd_resp_send_chunk(request, s_page_suffix,
            HTTPD_RESP_USE_STRLEN) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(request, NULL, 0);
}

static esp_err_t status_handler(httpd_req_t *request)
{
    if (!request_is_allowed(request)) return ESP_FAIL;
    char message[sizeof(s_message)];
    portal_state_t state;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    state = s_state;
    memcpy(message, s_message, sizeof(message));
    xSemaphoreGive(s_lock);
    wifi_manager_stats_t wifi_stats;
    wifi_manager_get_stats(&wifi_stats);
    const char *name = state_name(state);
    if (state == PORTAL_STATE_CONNECTING &&
            wifi_stats.current_connection_attempt > 1U) name = "retrying";
    char response[192];
    int length = snprintf(response, sizeof(response),
            "{\"state\":\"%s\",\"message\":\"%s\",\"attempt\":%u,\"limit\":%u}",
            name, message, (unsigned)wifi_stats.current_connection_attempt,
            (unsigned)wifi_stats.connection_attempt_limit);
    if (length <= 0 || (size_t)length >= sizeof(response)) return ESP_FAIL;
    set_security_headers(request);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, response, (size_t)length);
}

static bool utf8_printable(const char *text)
{
    const uint8_t *data = (const uint8_t *)text;
    size_t length = strnlen(text, WIFI_SSID_MAX_BYTES + 1U);
    size_t i = 0;
    while (i < length) {
        uint8_t first = data[i++];
        if (first < 0x20 || first == 0x7f) return false;
        if (first < 0x80) continue;
        unsigned count;
        uint32_t codepoint;
        if (first >= 0xc2 && first <= 0xdf) {
            count = 1; codepoint = first & 0x1f;
        } else if (first >= 0xe0 && first <= 0xef) {
            count = 2; codepoint = first & 0x0f;
        } else if (first >= 0xf0 && first <= 0xf4) {
            count = 3; codepoint = first & 0x07;
        } else return false;
        if (i + count > length) return false;
        for (unsigned j = 0; j < count; ++j) {
            uint8_t next = data[i++];
            if ((next & 0xc0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if ((count == 2 && codepoint < 0x800) ||
                (count == 3 && codepoint < 0x10000) ||
                codepoint > 0x10ffff ||
                (codepoint >= 0xd800 && codepoint <= 0xdfff)) return false;
    }
    return true;
}

static bool json_escape_ssid(const char *ssid, char *output, size_t capacity)
{
    if (!utf8_printable(ssid)) return false;
    size_t written = 0;
    for (size_t i = 0; ssid[i] != '\0'; ++i) {
        const char *escaped = NULL;
        if (ssid[i] == '"') escaped = "\\\"";
        else if (ssid[i] == '\\') escaped = "\\\\";
        if (escaped != NULL) {
            if (written + 2U >= capacity) return false;
            output[written++] = escaped[0];
            output[written++] = escaped[1];
        } else {
            if (written + 1U >= capacity) return false;
            output[written++] = ssid[i];
        }
    }
    output[written] = '\0';
    return true;
}

static esp_err_t scan_handler(httpd_req_t *request)
{
    if (!request_is_allowed(request)) return ESP_FAIL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.scan_request_count;
    bool busy = s_stats.worker_active;
    portal_state_t previous = s_state;
    xSemaphoreGive(s_lock);
    if (busy) return send_text_status(request, "409 Conflict",
                                      "Connection attempt is active");
    set_state(PORTAL_STATE_SCANNING, "Scanning nearby networks");
    wifi_manager_scan_result_t results[WIFI_MANAGER_MAX_SCAN_RESULTS] = {0};
    uint16_t count = WIFI_MANAGER_MAX_SCAN_RESULTS;
    bool scanned = wifi_manager_scan(results, &count);
    if (!scanned) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        ++s_stats.scan_failure_count;
        ++s_stats.request_error_count;
        xSemaphoreGive(s_lock);
        set_state(PORTAL_STATE_FAILED,
                  "Scan unavailable while Wi-Fi is changing state; retry shortly");
        return send_text_status(request, "503 Service Unavailable",
                                "Wi-Fi scan unavailable; retry shortly");
    }
    set_state(previous == PORTAL_STATE_FAILED ? PORTAL_STATE_FAILED :
            PORTAL_STATE_READY, "Scan complete");
    set_security_headers(request);
    httpd_resp_set_type(request, "application/json");
    if (httpd_resp_send_chunk(request, "{\"networks\":[",
            HTTPD_RESP_USE_STRLEN) != ESP_OK) return ESP_FAIL;
    bool first = true;
    for (uint16_t i = 0; i < count; ++i) {
        char escaped[WIFI_SSID_MAX_BYTES * 2U + 1U];
        if (!json_escape_ssid(results[i].ssid, escaped, sizeof(escaped)))
            continue;
        char item[160];
        int length = snprintf(item, sizeof(item),
                "%s{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s}",
                first ? "" : ",", escaped, (int)results[i].rssi,
                results[i].auth_mode == 0 ? "false" : "true");
        if (length <= 0 || (size_t)length >= sizeof(item) ||
                httpd_resp_send_chunk(request, item, (size_t)length) != ESP_OK)
            return ESP_FAIL;
        first = false;
    }
    if (httpd_resp_send_chunk(request, "]}", 2) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(request, NULL, 0);
}

static bool content_type_is_form(httpd_req_t *request)
{
    char value[64];
    size_t length = httpd_req_get_hdr_value_len(request, "Content-Type");
    if (length == 0 || length >= sizeof(value) ||
            httpd_req_get_hdr_value_str(request, "Content-Type", value,
                                        sizeof(value)) != ESP_OK) return false;
    static const char expected[] = "application/x-www-form-urlencoded";
    return strncmp(value, expected, sizeof(expected) - 1U) == 0 &&
            (value[sizeof(expected) - 1U] == '\0' ||
             value[sizeof(expected) - 1U] == ';');
}

static void candidate_task(void *context)
{
    (void)context;
    wifi_credentials_t candidate;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    candidate = s_pending_credentials;
    memset(&s_pending_credentials, 0, sizeof(s_pending_credentials));
    xSemaphoreGive(s_lock);

    set_state(PORTAL_STATE_SAVING, "Saving a protected candidate");
    if (!nvs_config_stage_wifi_credentials(&candidate)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        ++s_stats.credential_stage_failure_count;
        ++s_stats.candidate_connect_failure_count;
        s_stats.worker_active = false;
        xSemaphoreGive(s_lock);
        set_state(PORTAL_STATE_FAILED,
                  "Could not stage credentials; active settings were preserved");
        memset(&candidate, 0, sizeof(candidate));
        vTaskDelete(NULL);
        return;
    }

    set_state(PORTAL_STATE_CONNECTING,
              "Connecting; the portal remains available during bounded retries");
    (void)wifi_manager_connect_bounded(candidate.ssid, candidate.password,
                                       PROVISIONING_CONNECT_ATTEMPTS);
    wifi_connection_outcome_t outcome =
            wifi_manager_wait_for_connection_outcome(
                    PROVISIONING_CONNECT_TIMEOUT_MS);
    bool connected = outcome == WIFI_CONNECTION_OUTCOME_CONNECTED;
    bool committed = connected && nvs_config_commit_staged_wifi_credentials();
    if (!committed) {
        wifi_manager_disconnect();
        (void)nvs_config_discard_staged_wifi_credentials();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        ++s_stats.candidate_connect_failure_count;
        s_stats.worker_active = false;
        xSemaphoreGive(s_lock);
        set_state(PORTAL_STATE_FAILED, connected ?
                "Connection succeeded but storage verification failed; prior settings were restored" :
                "Connection failed after bounded retries; prior settings remain stored");
        memset(&candidate, 0, sizeof(candidate));
        vTaskDelete(NULL);
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.candidate_connect_success_count;
    xSemaphoreGive(s_lock);
    set_state(PORTAL_STATE_CONNECTED,
              "Connected and verified. The temporary provisioning AP will close");
    memset(&candidate, 0, sizeof(candidate));
    vTaskDelay(pdMS_TO_TICKS(2500));

    if (s_owned_server != NULL) {
        httpd_handle_t owned = s_owned_server;
        if (httpd_stop(owned) == ESP_OK) s_owned_server = NULL;
    }
    bool stopped = wifi_manager_stop_provisioning_ap();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (stopped) {
        ++s_stats.ap_stop_count;
        s_stats.active = false;
        runtime_coordinator_set(RUNTIME_EVENT_PORTAL_ACTIVE, false);
        runtime_coordinator_set(RUNTIME_EVENT_RECONFIGURE_REQUEST, false);
        memset(s_ap_password, 0, sizeof(s_ap_password));
    } else {
        ++s_stats.request_error_count;
    }
    s_stats.worker_active = false;
    xSemaphoreGive(s_lock);
    if (!stopped) {
        set_state(PORTAL_STATE_FAILED,
                  "Connected, but provisioning AP shutdown failed");
    }
    if (s_connected_callback != NULL)
        s_connected_callback(s_connected_context);
    vTaskDelete(NULL);
}

static esp_err_t credentials_handler(httpd_req_t *request)
{
    if (!request_is_allowed(request) || !request_has_valid_csrf(request))
        return ESP_FAIL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.credential_submission_count;
    bool busy = s_stats.worker_active;
    xSemaphoreGive(s_lock);
    if (busy) return send_text_status(request, "409 Conflict",
                    "A connection attempt is already active");
    if (!content_type_is_form(request) || request->content_len == 0 ||
            request->content_len > WIFI_PORTAL_MAX_FORM_BYTES) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        ++s_stats.credential_rejection_count;
        ++s_stats.request_error_count;
        xSemaphoreGive(s_lock);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                    "Malformed or oversized request");
    }
    uint8_t body[WIFI_PORTAL_MAX_FORM_BYTES];
    size_t received = 0;
    while (received < request->content_len) {
        int result = httpd_req_recv(request, (char *)body + received,
                request->content_len - received);
        if (result <= 0) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            ++s_stats.request_error_count;
            xSemaphoreGive(s_lock);
            memset(body, 0, sizeof(body));
            return ESP_FAIL;
        }
        received += (size_t)result;
    }
    wifi_credentials_t parsed;
    bool valid = wifi_portal_parse_credentials_form(body, received, &parsed);
    memset(body, 0, sizeof(body));
    if (!valid) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        ++s_stats.credential_rejection_count;
        ++s_stats.request_error_count;
        xSemaphoreGive(s_lock);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                    "Invalid SSID or password length/encoding");
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pending_credentials = parsed;
    s_stats.worker_active = true;
    xSemaphoreGive(s_lock);
    memset(&parsed, 0, sizeof(parsed));
    if (xTaskCreate(candidate_task, "wifi_portal_connect",
            PROVISIONING_TASK_STACK_BYTES, NULL, PROVISIONING_TASK_PRIORITY,
            NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        memset(&s_pending_credentials, 0, sizeof(s_pending_credentials));
        s_stats.worker_active = false;
        ++s_stats.request_error_count;
        xSemaphoreGive(s_lock);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                    "Could not start bounded connection task");
    }
    set_security_headers(request);
    httpd_resp_set_status(request, "202 Accepted");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request,
                              "{\"accepted\":true,\"state\":\"saving\"}");
}

static const httpd_uri_t s_root_uri = {
    .uri = "/", .method = HTTP_GET, .handler = page_handler,
};
static const httpd_uri_t s_page_uri = {
    .uri = "/provision", .method = HTTP_GET, .handler = page_handler,
};
static const httpd_uri_t s_status_uri = {
    .uri = "/api/provisioning/status", .method = HTTP_GET,
    .handler = status_handler,
};
static const httpd_uri_t s_scan_uri = {
    .uri = "/api/provisioning/scan", .method = HTTP_GET,
    .handler = scan_handler,
};
static const httpd_uri_t s_credentials_uri = {
    .uri = "/api/provisioning/credentials", .method = HTTP_POST,
    .handler = credentials_handler,
};

static bool register_handlers(httpd_handle_t server)
{
    return httpd_register_uri_handler(server, &s_root_uri) == ESP_OK &&
            httpd_register_uri_handler(server, &s_page_uri) == ESP_OK &&
            httpd_register_uri_handler(server, &s_status_uri) == ESP_OK &&
            httpd_register_uri_handler(server, &s_scan_uri) == ESP_OK &&
            httpd_register_uri_handler(server, &s_credentials_uri) == ESP_OK;
}

bool wifi_provisioning_register_handlers(httpd_handle_t server,
                                         uint16_t server_port)
{
    if (server == NULL || s_lock == NULL || server_port == 0 ||
            !register_handlers(server)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_attached_server = server;
    s_server_port = server_port;
    xSemaphoreGive(s_lock);
    return true;
}

void wifi_provisioning_forget_server(httpd_handle_t server)
{
    if (s_lock == NULL || server == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_attached_server == server) s_attached_server = NULL;
    xSemaphoreGive(s_lock);
}

static bool start_owned_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = PROVISIONING_HTTP_PORT;
    config.stack_size = 6144;
    config.max_open_sockets = 1;
    config.max_uri_handlers = 5;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 3;
    config.send_wait_timeout = 3;
    if (httpd_start(&s_owned_server, &config) != ESP_OK) return false;
    if (!register_handlers(s_owned_server)) {
        (void)httpd_stop(s_owned_server);
        s_owned_server = NULL;
        return false;
    }
    s_server_port = PROVISIONING_HTTP_PORT;
    return true;
}

static const char *reason_name(wifi_provisioning_reason_t reason)
{
    switch (reason) {
    case WIFI_PROVISIONING_REASON_RETRY_EXHAUSTED: return "retry_exhausted";
    case WIFI_PROVISIONING_REASON_AUTHENTICATED_REQUEST:
        return "authenticated_request";
    case WIFI_PROVISIONING_REASON_NO_CREDENTIALS:
    default: return "no_credentials";
    }
}

bool wifi_provisioning_activate(wifi_provisioning_reason_t reason)
{
    if (s_lock == NULL) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool already_active = s_stats.active;
    bool busy = s_activation_in_progress;
    if (!already_active && !busy) s_activation_in_progress = true;
    xSemaphoreGive(s_lock);
    if (already_active) return true;
    if (busy) return false;
    if (!derive_ap_identity()) {
        ESP_LOGE(TAG,
                 "Secure provisioning AP unavailable: valid device authentication material is absent");
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_activation_in_progress = false;
        xSemaphoreGive(s_lock);
        return false;
    }
    new_csrf_token();
    if (!wifi_manager_start_provisioning_ap(s_ap_ssid, s_ap_password,
            s_ap_ipv4, sizeof(s_ap_ipv4))) {
        memset(s_ap_password, 0, sizeof(s_ap_password));
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_activation_in_progress = false;
        xSemaphoreGive(s_lock);
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool use_attached = s_attached_server != NULL;
    xSemaphoreGive(s_lock);
    if (!use_attached && !start_owned_server()) {
        (void)wifi_manager_stop_provisioning_ap();
        memset(s_ap_password, 0, sizeof(s_ap_password));
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_activation_in_progress = false;
        xSemaphoreGive(s_lock);
        ESP_LOGE(TAG, "Provisioning HTTP server failed to start");
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ++s_stats.ap_start_count;
    s_stats.active = true;
    s_activation_in_progress = false;
    xSemaphoreGive(s_lock);
    runtime_coordinator_set(RUNTIME_EVENT_PORTAL_ACTIVE, true);
    if (reason == WIFI_PROVISIONING_REASON_AUTHENTICATED_REQUEST) {
        runtime_coordinator_set(RUNTIME_EVENT_RECONFIGURE_REQUEST, true);
    }
    set_state(PORTAL_STATE_READY, "Ready to scan or enter a Wi-Fi network");
    ESP_LOGI(TAG,
             "Secure temporary provisioning portal started reason=%s ssid=%s ap_ip=%s port=%u security=WPA2/WPA3 password_logged=0",
             reason_name(reason), s_ap_ssid, s_ap_ipv4,
             (unsigned)s_server_port);
    return true;
}

static void retry_monitor_task(void *context)
{
    (void)context;
    for (;;) {
        if (wifi_manager_wait_for_retry_exhausted(1000)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            bool candidate_active = s_stats.worker_active;
            xSemaphoreGive(s_lock);
            if (!candidate_active) {
                (void)wifi_provisioning_activate(
                        WIFI_PROVISIONING_REASON_RETRY_EXHAUSTED);
                wifi_manager_ack_retry_exhausted();
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

bool wifi_provisioning_init(wifi_provisioning_connected_callback_t callback,
                            void *context)
{
    if (s_lock != NULL) return true;
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) return false;
    s_connected_callback = callback;
    s_connected_context = context;
    (void)nvs_config_discard_staged_wifi_credentials();
    new_csrf_token();
    s_stats.initialized = true;
    if (xTaskCreate(retry_monitor_task, "wifi_portal_monitor", 3072, NULL,
            PROVISIONING_TASK_PRIORITY, NULL) != pdPASS) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        memset(&s_stats, 0, sizeof(s_stats));
        return false;
    }
    return true;
}

bool wifi_provisioning_get_ap_info(char *ssid, size_t ssid_capacity,
                                   char *ipv4, size_t ipv4_capacity,
                                   uint16_t *port)
{
    if (s_lock == NULL || ssid == NULL || ipv4 == NULL || port == NULL ||
            ssid_capacity < sizeof(s_ap_ssid) ||
            ipv4_capacity < sizeof(s_ap_ipv4)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool active = s_stats.active;
    memcpy(ssid, s_ap_ssid, sizeof(s_ap_ssid));
    memcpy(ipv4, s_ap_ipv4, sizeof(s_ap_ipv4));
    *port = s_server_port;
    xSemaphoreGive(s_lock);
    return active;
}

void wifi_provisioning_get_stats(wifi_provisioning_stats_t *stats)
{
    if (stats == NULL) return;
    if (s_lock == NULL) {
        memset(stats, 0, sizeof(*stats));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *stats = s_stats;
    (void)snprintf(stats->state, sizeof(stats->state), "%s",
                   state_name(s_state));
    xSemaphoreGive(s_lock);
}
