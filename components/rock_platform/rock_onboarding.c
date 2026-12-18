// Wi-Fi SoftAP onboarding flow: pre-AP scan, random setup PIN, SoftAP
// configuration, QR code display and blocking wait for portal completion.
// Portal HTTP handlers live in rock_onboarding_http.c; HTML pages in
// rock_onboarding_pages.c.

#include "rock_onboarding.h"
#include "rock_onboarding_internal.h"
#include "control_platform_internal.h"
#include "rock_ffi_exports.h"

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "rock-onboard";

char s_onboarding_pin[8] = {0};
wifi_ap_record_t s_scan_cache[MAX_SCAN_APS];
uint16_t s_scan_count;
static const char *PORTAL_URL = "http://192.168.4.1/";
static uint8_t s_wifi_qr_modules[1024];
static uint8_t s_url_qr_modules[1024];

static void show_onboarding_qr(void)
{
    char payload[128];
    if (CONFIG_ROCK_AP_PASSWORD[0] != '\0') {
        snprintf(payload, sizeof(payload), "WIFI:S:%s;T:WPA;P:%s;;", CONFIG_ROCK_AP_SSID, CONFIG_ROCK_AP_PASSWORD);
    } else {
        snprintf(payload, sizeof(payload), "WIFI:S:%s;T:nopass;;", CONFIG_ROCK_AP_SSID);
    }

    uint16_t wifi_width = 0;
    uint16_t url_width = 0;
    if (rock_qr_encode(payload, s_wifi_qr_modules, sizeof(s_wifi_qr_modules), &wifi_width) != 0) {
        ESP_LOGE(TAG, "Failed to encode Wi-Fi QR");
        return;
    }
    snprintf(payload, sizeof(payload), "%s?pin=%s", PORTAL_URL, s_onboarding_pin);
    if (rock_qr_encode(payload, s_url_qr_modules, sizeof(s_url_qr_modules), &url_width) != 0 ||
        !rock_platform_notify_onboarding_show(CONFIG_ROCK_AP_SSID, s_onboarding_pin,
                                              PORTAL_URL, s_wifi_qr_modules, wifi_width,
                                              s_url_qr_modules, url_width)) {
        ESP_LOGE(TAG, "Failed to display onboarding QR");
    }
}

wifi_scan_config_t onboarding_scan_config(void)
{
    return (wifi_scan_config_t) {
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = {.min = 60, .max = 120},
    };
}

static void scan_before_softap(void)
{
    wifi_scan_config_t cfg = onboarding_scan_config();
    int64_t start = esp_timer_get_time();
    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    uint16_t count = 0;
    if (err == ESP_OK) err = esp_wifi_scan_get_ap_num(&count);
    if (err == ESP_OK) {
        count = count > MAX_SCAN_APS ? MAX_SCAN_APS : count;
        if (count) err = esp_wifi_scan_get_ap_records(&count, s_scan_cache);
    }
    s_scan_count = err == ESP_OK ? count : 0;
    ESP_LOGI(TAG, "STA pre-AP scan result=%s count=%u elapsed_ms=%lld",
             esp_err_to_name(err), s_scan_count, (long long)((esp_timer_get_time() - start) / 1000));
}

esp_err_t rock_onboarding_run(void)
{
    ESP_LOGI(TAG, "Entering Wi-Fi SoftAP onboarding mode");

    // ESP-Hosted can scan in STA mode before SoftAP starts; retain this list if APSTA scan fails.
    scan_before_softap();

    // Generate random 6-digit PIN for anti-hijack protection
    uint32_t rand_val = esp_random();
    snprintf(s_onboarding_pin, sizeof(s_onboarding_pin), "%06lu", (unsigned long)(rand_val % 1000000));
    ESP_LOGI(TAG, "Onboarding setup PIN generated");

    // Configure and start SoftAP
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    if (!ap_netif) return ESP_FAIL;
    esp_err_t portal_err = esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET,
                                                   ESP_NETIF_CAPTIVEPORTAL_URI,
                                                   (void *)PORTAL_URL, strlen(PORTAL_URL));
    if (portal_err != ESP_OK) {
        ESP_LOGW(TAG, "Captive portal DHCP option unavailable: %s", esp_err_to_name(portal_err));
    }

    wifi_config_t ap_config = {
        .ap = {
            .channel = CONFIG_ROCK_AP_CHANNEL,
            .max_connection = CONFIG_ROCK_AP_MAX_CONN,
        },
    };
    strlcpy((char *)ap_config.ap.ssid, CONFIG_ROCK_AP_SSID, sizeof(ap_config.ap.ssid));
    ap_config.ap.ssid_len = strlen(CONFIG_ROCK_AP_SSID);

    if (CONFIG_ROCK_AP_PASSWORD[0] != '\0') {
        strlcpy((char *)ap_config.ap.password, CONFIG_ROCK_AP_PASSWORD, sizeof(ap_config.ap.password));
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_config.ap.authmode = WIFI_AUTH_OPEN;
    }

    // Try APSTA first (allows STA scanning if supported); fall back to AP mode if needed
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "APSTA mode failed (%s); falling back to pure AP mode", esp_err_to_name(err));
        err = esp_wifi_set_mode(WIFI_MODE_AP);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set Wi-Fi mode: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set AP config: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Wi-Fi: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "SoftAP active. SSID: '%s', IP: 192.168.4.1", CONFIG_ROCK_AP_SSID);

    onboarding_http_start();

    show_onboarding_qr();

    // Block here while user completes onboarding (reboot task handles exit)
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
