#pragma once

// Private plumbing shared by the Wi-Fi onboarding modules:
// rock_onboarding.c (SoftAP flow / QR), rock_onboarding_http.c (captive
// portal handlers + DNS) and rock_onboarding_pages.c (embedded HTML).
// Not a public header: the public entry point stays in rock_onboarding.h.

#include "esp_http_server.h"
#include "esp_wifi.h"

#include <stdbool.h>
#include <stdint.h>

#define MAX_SCAN_APS 100

// Onboarding state shared between the SoftAP flow and the portal handlers.
extern char s_onboarding_pin[8];
extern wifi_ap_record_t s_scan_cache[MAX_SCAN_APS];
extern uint16_t s_scan_count;

// Embedded portal pages (rock_onboarding_pages.c).
extern const char ONBOARDING_HTML[];
extern const char CONNECTED_HTML[];
extern const char FORBIDDEN_PIN_HTML[];

wifi_scan_config_t onboarding_scan_config(void);

// Start the captive DNS task and the HTTP portal server.
void onboarding_http_start(void);
