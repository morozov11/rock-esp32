// Wi-Fi onboarding captive portal: HTTP handlers, embedded page serving,
// username/PIN-protected credential save/forget and the captive DNS
// redirector. Split out of rock_onboarding.c.

#include "rock_onboarding_internal.h"
#include "rock_wifi_storage.h"
#include "control_platform_internal.h"

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "rock-onboard";
static httpd_handle_t s_httpd = NULL;
static TaskHandle_t s_dns_task_handle = NULL;

static void url_decode(char *dst, const char *src, size_t dst_cap)
{
    size_t d = 0;
    while (*src && d + 1 < dst_cap) {
        if (*src == '%' && isxdigit((int)*(src + 1)) && isxdigit((int)*(src + 2))) {
            char hex[3] = { *(src + 1), *(src + 2), '\0' };
            dst[d++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else if (*src == '+') {
            dst[d++] = ' ';
            src++;
        } else {
            dst[d++] = *src++;
        }
    }
    dst[d] = '\0';
}

static void reboot_task(void *pvParameter)
{
    (void)pvParameter;
    vTaskDelay(pdMS_TO_TICKS(1500));
    ESP_LOGI(TAG, "Rebooting into STA mode...");
    esp_restart();
}

static int compare_ap_rssi(const void *a, const void *b)
{
    const wifi_ap_record_t *ap_a = (const wifi_ap_record_t *)a;
    const wifi_ap_record_t *ap_b = (const wifi_ap_record_t *)b;
    return (int)ap_b->rssi - (int)ap_a->rssi;
}

static uint16_t scan_collect_records(wifi_ap_record_t *records)
{
    wifi_scan_config_t scan_cfg = onboarding_scan_config();
    int64_t start = esp_timer_get_time();
    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    uint16_t ap_count = 0;
    if (err == ESP_OK) err = esp_wifi_scan_get_ap_num(&ap_count);
    ESP_LOGI(TAG, "APSTA scan result=%s count=%u elapsed_ms=%lld",
             esp_err_to_name(err), ap_count, (long long)((esp_timer_get_time() - start) / 1000));
    uint16_t fetch_count = ap_count > MAX_SCAN_APS ? MAX_SCAN_APS : ap_count;
    if (err == ESP_OK && fetch_count) {
        err = esp_wifi_scan_get_ap_records(&fetch_count, records);
    }
    if (err != ESP_OK) fetch_count = 0;
    if (s_scan_count) {
        memcpy(records + fetch_count, s_scan_cache, s_scan_count * sizeof(*records));
        fetch_count += s_scan_count;
        ESP_LOGI(TAG, "Merged pre-AP scan results: total records=%u", fetch_count);
    }
    return fetch_count;
}

static void escape_json_ssid(const char *ssid, char *escaped, size_t escaped_cap)
{
    size_t e = 0;
    for (size_t k = 0; ssid[k] != '\0' && e + 2 < escaped_cap; k++) {
        if (ssid[k] == '"' || ssid[k] == '\\') {
            escaped[e++] = '\\';
        }
        escaped[e++] = ssid[k];
    }
    escaped[e] = '\0';
}

static size_t scan_records_to_json(wifi_ap_record_t *records, uint16_t fetch_count,
                                   char *json, size_t json_cap)
{
    size_t offset = 0;
    json[offset++] = '[';
    if (records && fetch_count) {
        if (fetch_count > 1) {
            qsort(records, fetch_count, sizeof(wifi_ap_record_t), compare_ap_rssi);
        }
        for (uint16_t i = 0; i < fetch_count; i++) {
            if (records[i].ssid[0] == '\0') {
                continue;
            }
            const char *curr_ssid = (const char *)records[i].ssid;
            bool duplicate = false;
            for (uint16_t s = 0; s < i; s++) {
                if (strcmp((const char *)records[s].ssid, curr_ssid) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            char esc_ssid[65] = {0};
            escape_json_ssid(curr_ssid, esc_ssid, sizeof(esc_ssid));
            char entry[128];
            int entry_len = snprintf(entry, sizeof(entry),
                                     "%s{\"ssid\":\"%s\",\"rssi\":%d,\"auth\":%d}",
                                     (offset > 1 ? "," : ""),
                                     esc_ssid,
                                     (int)records[i].rssi,
                                     (int)records[i].authmode);
            if (entry_len > 0 && offset + (size_t)entry_len < json_cap - 2) {
                memcpy(json + offset, entry, entry_len);
                offset += entry_len;
            }
        }
    }
    json[offset++] = ']';
    json[offset] = '\0';
    return offset;
}

static esp_err_t scan_handler(httpd_req_t *req)
{
    wifi_ap_record_t *records = calloc((size_t)MAX_SCAN_APS + s_scan_count, sizeof(*records));
    if (!records) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    uint16_t fetch_count = scan_collect_records(records);

    size_t json_cap = (size_t)fetch_count * 128 + 3;
    char *json = malloc(json_cap);
    if (!json) {
        free(records);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    size_t offset = scan_records_to_json(records, fetch_count, json, json_cap);
    free(records);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_send(req, json, offset);
    free(json);
    return ESP_OK;
}

static esp_err_t index_handler(httpd_req_t *req)
{
    rock_platform_notify_onboarding_status("Phone connected! Complete setup in browser...");
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, ONBOARDING_HTML, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t captive_redirect_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_sendstr(req, "Open RockCast Wi-Fi setup");
    return ESP_OK;
}

static esp_err_t captive_not_found_handler(httpd_req_t *req, httpd_err_code_t error)
{
    (void)error;
    return captive_redirect_handler(req);
}

static esp_err_t connect_handler(httpd_req_t *req)
{
    char buf[512];
    int ret, remaining = req->content_len;
    if (remaining >= sizeof(buf)) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    ret = httpd_req_recv(req, buf, remaining);
    if (ret <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    char raw_pin[32] = {0};
    char raw_ssid[64] = {0};
    char raw_pwd[128] = {0};
    char *token = strtok(buf, "&");
    while (token) {
        if (strncmp(token, "pin=", 4) == 0) {
            strlcpy(raw_pin, token + 4, sizeof(raw_pin));
        } else if (strncmp(token, "ssid=", 5) == 0) {
            strlcpy(raw_ssid, token + 5, sizeof(raw_ssid));
        } else if (strncmp(token, "password=", 9) == 0) {
            strlcpy(raw_pwd, token + 9, sizeof(raw_pwd));
        }
        token = strtok(NULL, "&");
    }

    char pin[16] = {0};
    char ssid[33] = {0};
    char pwd[65] = {0};
    url_decode(pin, raw_pin, sizeof(pin));
    url_decode(ssid, raw_ssid, sizeof(ssid));
    url_decode(pwd, raw_pwd, sizeof(pwd));

    // Verify 6-digit setup PIN for anti-hijack protection
    if (strcmp(pin, s_onboarding_pin) != 0) {
        ESP_LOGW(TAG, "Onboarding rejected: invalid PIN provided");
        httpd_resp_set_status(req, "403 Forbidden");
        httpd_resp_set_type(req, "text/html");
        httpd_resp_send(req, FORBIDDEN_PIN_HTML, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    if (ssid[0] == '\0') {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID cannot be empty");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Setup PIN verified. Received Wi-Fi credentials (SSID length: %u)", (unsigned)strlen(ssid));

    if (!rock_wifi_storage_save(ssid, pwd)) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    rock_platform_notify_onboarding_status("Credentials saved! Restarting into network...");

    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, CONNECTED_HTML, HTTPD_RESP_USE_STRLEN);

    xTaskCreate(reboot_task, "rock_reboot", 3072, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t forget_handler(httpd_req_t *req)
{
    char body[32] = {0};
    if (req->content_len < 10 || req->content_len >= sizeof(body) ||
        httpd_req_recv(req, body, req->content_len) != req->content_len ||
        strncmp(body, "pin=", 4) != 0 || strcmp(body + 4, s_onboarding_pin) != 0) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid setup PIN");
        return ESP_OK;
    }
    if (!rock_wifi_storage_clear()) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Saved Wi-Fi network forgotten by portal action");
    httpd_resp_sendstr(req, "Network forgotten");
    return ESP_OK;
}

static void dns_server_task(void *pvParameter)
{
    (void)pvParameter;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(TAG, "DNS socket creation failed");
        vTaskDelete(NULL);
        return;
    }

    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    serv_addr.sin_port = htons(53);

    if (bind(sock, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        ESP_LOGE(TAG, "DNS bind failed");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Captive DNS server started on port 53");

    uint8_t rx_buf[512];
    uint8_t tx_buf[512];

    // The DNS server runs until reboot; nothing in onboarding stops it.
    while (1) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int len = recvfrom(sock, rx_buf, sizeof(rx_buf), 0, (struct sockaddr *)&client_addr, &addr_len);
        if (len < 12) {
            continue;
        }

        // Parse query and craft DNS response pointing to 192.168.4.1
        memcpy(tx_buf, rx_buf, len);
        tx_buf[2] = 0x81; // Flags: Response, Opcode 0, Authoritative
        tx_buf[3] = 0x80; // Flags: Recursion Available, No Error
        tx_buf[6] = 0x00; tx_buf[7] = 0x01; // Answer count: 1

        size_t tx_len = len;
        if (tx_len + 16 <= sizeof(tx_buf)) {
            tx_buf[tx_len++] = 0xc0; // Name pointer to question
            tx_buf[tx_len++] = 0x0c;
            tx_buf[tx_len++] = 0x00; tx_buf[tx_len++] = 0x01; // Type A
            tx_buf[tx_len++] = 0x00; tx_buf[tx_len++] = 0x01; // Class IN
            tx_buf[tx_len++] = 0x00; tx_buf[tx_len++] = 0x00; tx_buf[tx_len++] = 0x00; tx_buf[tx_len++] = 0x3c; // TTL 60
            tx_buf[tx_len++] = 0x00; tx_buf[tx_len++] = 0x04; // Data length 4
            tx_buf[tx_len++] = 192;  tx_buf[tx_len++] = 168;  tx_buf[tx_len++] = 4;    tx_buf[tx_len++] = 1;    // IP: 192.168.4.1

            sendto(sock, tx_buf, tx_len, 0, (struct sockaddr *)&client_addr, addr_len);
        }
    }

    close(sock);
    vTaskDelete(NULL);
}

void onboarding_http_start(void)
{
    // Start Captive DNS server
    xTaskCreate(dns_server_task, "rock_dns", 4096, NULL, 5, &s_dns_task_handle);

    // Start HTTP server
    httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
    http_cfg.stack_size = 8192;
    http_cfg.lru_purge_enable = true;

    if (httpd_start(&s_httpd, &http_cfg) == ESP_OK) {
        httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, captive_not_found_handler);
        httpd_uri_t uri_get = { .uri = "/", .method = HTTP_GET, .handler = index_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_get);

        httpd_uri_t uri_scan = { .uri = "/api/scan", .method = HTTP_GET, .handler = scan_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_scan);

        httpd_uri_t uri_post = { .uri = "/connect", .method = HTTP_POST, .handler = connect_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_post);

        httpd_uri_t uri_forget = { .uri = "/forget", .method = HTTP_POST, .handler = forget_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_forget);

        // Captive portal detection redirects
        httpd_uri_t uri_c1 = { .uri = "/generate_204", .method = HTTP_GET, .handler = captive_redirect_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_c1);
        httpd_uri_t uri_c2 = { .uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = captive_redirect_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_c2);
        httpd_uri_t uri_c3 = { .uri = "/connecttest.txt", .method = HTTP_GET, .handler = captive_redirect_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_c3);
        httpd_uri_t uri_c4 = { .uri = "/ncsi.txt", .method = HTTP_GET, .handler = captive_redirect_handler, .user_ctx = NULL };
        httpd_register_uri_handler(s_httpd, &uri_c4);
    } else {
        ESP_LOGE(TAG, "Failed to start HTTP server");
    }
}
