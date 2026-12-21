#ifndef CONNECT_H_
#define CONNECT_H_

#include "lwip/sys.h"
#include <arpa/inet.h>
#include <lwip/netdb.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "esp_wifi_types.h"

typedef struct GlobalState GlobalState;

#define WIFI_SCAN_MAX_AP_COUNT 20U

// Structure to hold WiFi scan results
typedef struct {
    char ssid[33];  // 32 chars + null terminator
    int8_t rssi;
    wifi_auth_mode_t authmode;
} wifi_ap_record_simple_t;

void toggle_wifi_softap(void);
void connect_init(void *pvParameters);
void connect_await_connection(void *pvParameters);
esp_err_t wifi_apply_hostname(const char *hostname);
void connect_spawn_mdns_init(GlobalState *GLOBAL_STATE);
esp_err_t wifi_scan(wifi_ap_record_simple_t *ap_records, size_t records_capacity, uint16_t *ap_count);
esp_err_t get_wifi_current_rssi(int8_t *rssi);
bool wifi_is_connected(void);
esp_err_t update_mdns_hostname(const char *new_hostname, GlobalState *GLOBAL_STATE);

#endif /* CONNECT_H_ */
