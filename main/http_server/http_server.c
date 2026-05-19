// Prometheus label value escaping (for ", \, \n, and ")
#include <stddef.h>
#include <pthread.h>
#include <fcntl.h>
#include <string.h>
#include <limits.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <esp_heap_caps.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_vfs.h"

#include "dns_server.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_wifi.h"
#include "lwip/inet.h"
#include <arpa/inet.h>
#include "lwip/sockets.h"

#include "cJSON.h"
#include "yyjson.h"
#include "yyjson_utils.h"
#include "global_state.h"
#include "nvs_config.h"
#include <inttypes.h>
#include "ota_security.h"
#include "system.h"
#include "firmware_checksum.h"
#include "connect.h"
#include "statistics_task.h"
#include "theme_api.h"
#include "axe-os/api/system/asic_settings.h"
#include "display.h"
#include "http_server.h"
#include "embedded_web_ui.h"
#include "sv2_protocol.h"
#include "tasks/stratum_task.h"
#include "websocket.h"
#include "websocket_log.h"
#include "websocket_api.h"
#include "http_auth.h"
#include "ota_api.h"
#include "system_api_json.h"
#include "log_buffer.h"
#include "utils.h"

// Forward declaration for Prometheus metrics endpoint handler
static esp_err_t GET_system_metrics(httpd_req_t *req);

static const char * TAG = "http_server";
static const char * CORS_TAG = "CORS";

static int system_wifi_scan_prebuffer_len = 256;
static int api_common_prebuffer_len = 256;

DataSource strToDataSource(const char * sourceStr)
{
    if (NULL != sourceStr) {
        for (int i = 0; i < SRC_NONE; i++) {
            if (strcmp(sourceStr, STATS_LABELS[i]) == 0) {
                return (DataSource)i;
            }
        }
    }
    return SRC_NONE;
}

static void prometheus_escape_label_value(const char *src, char *dst, size_t dst_size) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < dst_size; ++i) {
        char c = src[i];
        if (c == '\\' || c == '"') {
            if (j + 2 >= dst_size) break;
            dst[j++] = '\\';
            dst[j++] = c;
        } else if (c == '\n' || c == '\r') {
            if (j + 2 >= dst_size) break;
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else if ((unsigned char)c < 32 || (unsigned char)c > 126) {
            dst[j++] = '_';
        } else {
            dst[j++] = c;
        }
    }
    dst[j] = '\0';
}

// Helper: format a single label key-value pair, escaping value
static void prometheus_format_label(char *buf, size_t bufsize, const char *key, const char *value) {
    char esc[128];
    prometheus_escape_label_value(value, esc, sizeof(esc));
    snprintf(buf, bufsize, "%s=\"%s\"", key, esc);
}

// Helper: format a label list from arrays of keys/values
static void prometheus_format_labels(char *buf, size_t bufsize, const char **keys, const char **values, int count) {
    size_t pos = 0;
    if (count <= 0) {
        buf[0] = '\0';
        return;
    }
    if (pos < bufsize) buf[pos++] = '{';
    for (int i = 0; i < count; ++i) {
        char pair[192];
        prometheus_format_label(pair, sizeof(pair), keys[i], values[i]);
        size_t pairlen = strlen(pair);
        if (pos + pairlen + 2 >= bufsize) break;
        memcpy(buf + pos, pair, pairlen);
        pos += pairlen;
        if (i != count - 1) buf[pos++] = ',';
    }
    if (pos < bufsize) buf[pos++] = '}';
    buf[pos < bufsize ? pos : bufsize-1] = '\0';
}

static const char *prometheus_reset_reason_string(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_UNKNOWN:    return "unknown";
        case ESP_RST_POWERON:    return "power_on";
        case ESP_RST_EXT:        return "external";
        case ESP_RST_SW:         return "software";
        case ESP_RST_PANIC:      return "panic";
        case ESP_RST_INT_WDT:    return "interrupt_watchdog";
        case ESP_RST_TASK_WDT:   return "task_watchdog";
        case ESP_RST_WDT:        return "watchdog";
        case ESP_RST_DEEPSLEEP:  return "deep_sleep";
        case ESP_RST_BROWNOUT:   return "brownout";
        case ESP_RST_SDIO:       return "sdio";
        case ESP_RST_USB:        return "usb";
        case ESP_RST_JTAG:       return "jtag";
        case ESP_RST_EFUSE:      return "efuse";
        case ESP_RST_PWR_GLITCH: return "power_glitch";
        case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
        default:                 return "other";
    }
}

static esp_err_t GET_system_logs(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"bitaxe-logs.txt\"");

    uint64_t abs_pos = 0; /* Request reading from the absolute beginning */
    char chunk[4096];
    size_t read_bytes;
    esp_err_t res = ESP_OK;

    while ((read_bytes = log_buffer_read_absolute(&abs_pos, chunk, sizeof(chunk))) > 0) {
        res = httpd_resp_send_chunk(req, chunk, read_bytes);
        if (res != ESP_OK) {
            ESP_LOGE(TAG, "Failed to send chunk: %s", esp_err_to_name(res));
            break;
        }
    }

    /* Send empty chunk to terminate transfer */
    if (res == ESP_OK) {
        res = httpd_resp_send_chunk(req, NULL, 0);
    }

    return res;
}

esp_err_t HTTP_send_json(httpd_req_t * req, const cJSON * item, int * prebuffer_len)
{
    const char * response = cJSON_PrintBuffered(item, *prebuffer_len, false);
    if (response != NULL) {
        int len = strlen(response);
        esp_err_t res = httpd_resp_send(req, response, len);
        if (len > *prebuffer_len) *prebuffer_len = len * 1.2;
        free((void *)response);
        return res;
    }
    return ESP_ERR_NO_MEM;
}

/* Handler for WiFi scan endpoint */
static esp_err_t GET_wifi_scan(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");

    // Give some time for the connected flag to take effect
    vTaskDelay(100 / portTICK_PERIOD_MS);
    
    wifi_ap_record_simple_t ap_records[WIFI_SCAN_MAX_AP_COUNT];
    uint16_t ap_count = 0;

    esp_err_t err = wifi_scan(ap_records, sizeof(ap_records) / sizeof(ap_records[0]), &ap_count);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "WiFi scan failed");
        return ESP_OK;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *networks = cJSON_CreateArray();

    for (int i = 0; i < ap_count; i++) {
        cJSON *network = cJSON_CreateObject();
        cJSON_AddStringToObject(network, "ssid", (char *)ap_records[i].ssid);
        cJSON_AddNumberToObject(network, "rssi", ap_records[i].rssi);
        cJSON_AddNumberToObject(network, "authmode", ap_records[i].authmode);
        cJSON_AddItemToArray(networks, network);
    }

    cJSON_AddItemToObject(root, "networks", networks);

    esp_err_t res = HTTP_send_json(req, root, &system_wifi_scan_prebuffer_len);

    cJSON_Delete(root);

    return res;
}


#define REST_CHECK(a, str, goto_tag, ...)                                                                                          \
    do {                                                                                                                           \
        if (!(a)) {                                                                                                                \
            ESP_LOGE(TAG, "%s(%d): " str, __FUNCTION__, __LINE__, ##__VA_ARGS__);                                                  \
            goto goto_tag;                                                                                                         \
        }                                                                                                                          \
    } while (0)

#define FILE_PATH_MAX (ESP_VFS_PATH_MAX + 128)
#define MESSAGE_QUEUE_SIZE (128)
#define MAX_REST_PAYLOAD_SIZE (16384) /* 16 KB max REST JSON payload */

#define CHECK_FILE_EXTENSION(filename, ext) (strcasecmp(&filename[strlen(filename) - strlen(ext)], ext) == 0)

static esp_err_t ip_in_private_range(uint32_t address) {
    uint32_t ip_address = ntohl(address);

    // 10.0.0.0 - 10.255.255.255 (Class A)
    if ((ip_address >= 0x0A000000) && (ip_address <= 0x0AFFFFFF)) {
        return ESP_OK;
    }

    // 172.16.0.0 - 172.31.255.255 (Class B)
    if ((ip_address >= 0xAC100000) && (ip_address <= 0xAC1FFFFF)) {
        return ESP_OK;
    }

    // 192.168.0.0 - 192.168.255.255 (Class C)
    if ((ip_address >= 0xC0A80000) && (ip_address <= 0xC0A8FFFF)) {
        return ESP_OK;
    }

    return ESP_FAIL;
}

static uint32_t extract_origin_ip_addr(char *origin)
{
    char host_str[128];
    uint32_t origin_ip_addr = 0;

    // Find the start of the hostname in the Origin header
    const char *prefix = "http://";
    char *host_start = strstr(origin, prefix);
    if (host_start) {
        host_start += strlen(prefix); // Move past "http://"

        // Extract the hostname portion (up to the next '/')
        char *host_end = strchr(host_start, '/');
        size_t host_len = host_end ? (size_t)(host_end - host_start) : strlen(host_start);
        if (host_len < sizeof(host_str)) {
            strncpy(host_str, host_start, host_len);
            host_str[host_len] = '\0'; // Null-terminate the string

            // Check if it's an IP address or hostname
            struct in_addr addr;
            if (inet_pton(AF_INET, host_str, &addr) == 1) {
                origin_ip_addr = addr.s_addr;
                ESP_LOGD(CORS_TAG, "Extracted IP address %lu", origin_ip_addr);
            } else {
                ESP_LOGD(CORS_TAG, "Origin contains hostname: %s (not an IP)", host_str);
                // For hostnames, return 0 to indicate it's not an IP address
                origin_ip_addr = 0;
            }
        } else {
            ESP_LOGW(CORS_TAG, "Hostname string is too long: %s", host_start);
        }
    }

    return origin_ip_addr;
}

// Helper function to normalize hostname by stripping ".local" suffix if present
// This prevents Avahi from creating duplicate ".local.local" hostnames
static void normalize_hostname(char *hostname, size_t max_len) {
    if (hostname == NULL || strlen(hostname) == 0) {
        return;
    }

    size_t len = strlen(hostname);
    const char *suffix = ".local";
    size_t suffix_len = strlen(suffix);

    // Check if hostname ends with ".local" (case-insensitive)
    if (len > suffix_len &&
        strcasecmp(hostname + len - suffix_len, suffix) == 0) {
        // Strip the ".local" suffix
        hostname[len - suffix_len] = '\0';
        ESP_LOGD(TAG, "Normalized hostname from '%s.local' to '%s'", hostname, hostname);
    }
}

// Helper function to check if a hostname is a local network or reserved private domain
static bool is_local_network_hostname(const char *host_str) {
    if (host_str == NULL || *host_str == '\0') {
        return false;
    }

    // Bare hostname (no dots, only resolvable on local network)
    if (strchr(host_str, '.') == NULL) {
        return true;
    }

    // Reserved / non-routable private local domain suffixes
    static const char *local_suffixes[] = {
        ".local",       // RFC 6762 (mDNS)
        ".lan",         // Common router private LAN domain
        ".home.arpa",   // RFC 8375 (IETF Home Network)
        ".internal",    // ICANN-reserved private use
        ".localdomain", // RFC 6761
        ".home",        // Common router default
        ".localhost"    // RFC 6761
    };

    // A trailing dot is legal DNS syntax (pool.local.), ignore it for the suffix match
    size_t host_len = strlen(host_str);
    if (host_str[host_len - 1] == '.') {
        host_len--;
    }

    for (size_t i = 0; i < sizeof(local_suffixes) / sizeof(local_suffixes[0]); i++) {
        size_t suffix_len = strlen(local_suffixes[i]);
        if (host_len > suffix_len && strncasecmp(host_str + host_len - suffix_len, local_suffixes[i], suffix_len) == 0) {
            return true;
        }
    }

    return false;
}

// A host on the user's own network: private, loopback or link-local address, or a local-only name
bool is_local_network_host(const char *host)
{
    if (host == NULL) {
        return false;
    }

    // Strip brackets from an IPv6 literal like [fe80::1]
    char unbracketed[INET6_ADDRSTRLEN];
    size_t len = strlen(host);
    if (len > 2 && host[0] == '[' && host[len - 1] == ']' && len - 2 < sizeof(unbracketed)) {
        memcpy(unbracketed, host + 1, len - 2);
        unbracketed[len - 2] = '\0';
        host = unbracketed;
    }

    struct in_addr addr;
    bool is_ipv4 = inet_pton(AF_INET, host, &addr) == 1;

    struct in6_addr addr6;
    if (!is_ipv4 && inet_pton(AF_INET6, host, &addr6) == 1) {
        static const uint8_t loopback[16] = { [15] = 1 };
        static const uint8_t v4_mapped[12] = { [10] = 0xFF, [11] = 0xFF };
        const uint8_t *b = (const uint8_t *)&addr6;
        if (memcmp(b, v4_mapped, sizeof(v4_mapped)) != 0) {
            return memcmp(b, loopback, sizeof(loopback)) == 0 ||
                   (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) || // fe80::/10 link-local
                   (b[0] & 0xFE) == 0xFC;                     // fc00::/7 unique local
        }
        // IPv4-mapped (::ffff:192.168.1.1) follows the IPv4 rules
        memcpy(&addr.s_addr, b + 12, sizeof(addr.s_addr));
        is_ipv4 = true;
    }

    if (is_ipv4) {
        uint32_t ip = ntohl(addr.s_addr);
        return ip_in_private_range(addr.s_addr) == ESP_OK ||
               (ip >> 24) == 127 ||    // 127.0.0.0/8 loopback
               (ip >> 16) == 0xA9FE;   // 169.254.0.0/16 link-local
    }

    return is_local_network_hostname(host);
}

esp_err_t is_network_allowed(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);
    if (!GLOBAL_STATE) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    if (GLOBAL_STATE->SYSTEM_MODULE.ap_enabled == true) {
        ESP_LOGI(CORS_TAG, "Device in AP mode. Allowing CORS.");
        return ESP_OK;
    }

    int sockfd = httpd_req_to_sockfd(req);
    char ipstr[INET6_ADDRSTRLEN];
    struct sockaddr_in6 addr;   // esp_http_server uses IPv6 addressing
    socklen_t addr_size = sizeof(addr);

    if (getpeername(sockfd, (struct sockaddr *)&addr, &addr_size) < 0) {
        ESP_LOGE(CORS_TAG, "Error getting client IP");
        return ESP_FAIL;
    }

    uint32_t request_ip_addr = addr.sin6_addr.un.u32_addr[3];

    // // Convert to IPv6 string
    // inet_ntop(AF_INET, &addr.sin6_addr, ipstr, sizeof(ipstr));

    // Convert to IPv4 string
    inet_ntop(AF_INET, &request_ip_addr, ipstr, sizeof(ipstr));

    // Attempt to get the Origin header.
    char origin[128];
    uint32_t origin_ip_addr;
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) == ESP_OK) {
        ESP_LOGD(CORS_TAG, "Origin header: %s", origin);
        origin_ip_addr = extract_origin_ip_addr(origin);
    } else {
        ESP_LOGD(CORS_TAG, "No origin header found.");
        origin_ip_addr = request_ip_addr;
    }

    if (origin_ip_addr != 0 && ip_in_private_range(origin_ip_addr) == ESP_OK && ip_in_private_range(request_ip_addr) == ESP_OK) {
        ESP_LOGD(CORS_TAG, "Origin and IP both in private range. Allowing.");
        return ESP_OK;
    }
    
    // If origin contains hostname (origin_ip_addr == 0), proceed to hostname validation
    if (origin_ip_addr == 0) {
        ESP_LOGD(CORS_TAG, "Origin contains hostname, proceeding to hostname validation");
    }

    // Check if Origin header matches the avahi hostname or is a local-network hostname
    if (httpd_req_get_hdr_value_len(req, "Origin") > 0) {
        httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
        ESP_LOGD(CORS_TAG, "Origin header: %s", origin);

        // Extract the host portion from the origin for local-hostname validation
        char host_str[128] = {0};
        const char *prefix = "http://";
        char *host_start = strstr(origin, prefix);
        bool is_local_hostname = false;
        if (host_start) {
            host_start += strlen(prefix);
            // Strip port if present
            char *colon = strchr(host_start, ':');
            char *slash = strchr(host_start, '/');
            size_t host_len = 0;
            if (colon) {
                host_len = colon - host_start;
            } else if (slash) {
                host_len = slash - host_start;
            } else {
                host_len = strlen(host_start);
            }
            if (host_len > 0 && host_len < sizeof(host_str)) {
                strncpy(host_str, host_start, host_len);
                host_str[host_len] = '\0';

                // Allow local network hostnames (bare, .local, .lan, .home.arpa, .internal, etc.)
                if (is_local_network_hostname(host_str)) {
                    is_local_hostname = true;
                    ESP_LOGD(CORS_TAG, "Origin host '%s' is a local network hostname - allowing", host_str);
                }
            }
        }

        if (is_local_hostname) {
            ESP_LOGD(CORS_TAG, "Request from local hostname - allowing access");
            return ESP_OK;
        }

        // Fall back to exact match against this device's configured hostname
        char *hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
        ESP_LOGD(CORS_TAG, "Configured hostname: %s", hostname);
        // Match origin as http://<hostname>.local[:port] or http://<hostname>[:port]
        const char *patterns[] = { "http://%s.local", "http://%s" };
        bool matched = false;
        for (int i = 0; i < 2 && !matched; i++) {
            char expected[256];
            snprintf(expected, sizeof(expected), patterns[i], hostname);
            size_t len = strlen(expected);
            // Origin must start with expected, followed by end-of-string or ':port'
            if (strncmp(origin, expected, len) == 0 &&
                (origin[len] == '\0' || origin[len] == ':')) {
                matched = true;
            }
        }
        free(hostname);
        if (matched) {
            ESP_LOGD(CORS_TAG, "Request from hostname - allowing access");
            return ESP_OK;
        }
    } else {
        ESP_LOGD(CORS_TAG, "No Origin header found");
    }

    ESP_LOGI(CORS_TAG, "Client is NOT in the private ip ranges or same range as server.");
    return ESP_FAIL;
}

/* Set HTTP response content type according to file extension */
static esp_err_t set_content_type_from_file(httpd_req_t * req, const char * filepath)
{
    const char * type = "text/plain";
    if (CHECK_FILE_EXTENSION(filepath, ".html")) {
        type = "text/html";
    } else if (CHECK_FILE_EXTENSION(filepath, ".js")) {
        type = "application/javascript";
    } else if (CHECK_FILE_EXTENSION(filepath, ".css")) {
        type = "text/css";
    } else if (CHECK_FILE_EXTENSION(filepath, ".png")) {
        type = "image/png";
    } else if (CHECK_FILE_EXTENSION(filepath, ".ico")) {
        type = "image/x-icon";
    } else if (CHECK_FILE_EXTENSION(filepath, ".svg")) {
        type = "image/svg+xml";
    } else if (CHECK_FILE_EXTENSION(filepath, ".pdf")) {
        type = "application/pdf";
    } else if (CHECK_FILE_EXTENSION(filepath, ".woff2")) {
        type = "font/woff2";
    }
    return httpd_resp_set_type(req, type);
}

esp_err_t set_cors_headers(httpd_req_t * req)
{
    esp_err_t err;

    err = httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    if (err != ESP_OK) {
        return ESP_FAIL;
    }

    err = httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, PUT, PATCH, DELETE, OPTIONS");
    if (err != ESP_OK) {
        return ESP_FAIL;
    }

    err = httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type, Authorization, X-Requested-With");
    if (err != ESP_OK) {
        return ESP_FAIL;
    }

    return ESP_OK;
}

typedef enum {
    ROUTE_FLAG_NONE                    = 0,
    ROUTE_FLAG_AUTH_PUBLIC             = 1 << 0,
    ROUTE_FLAG_AUTH_RECOVERY           = 1 << 1,
    ROUTE_FLAG_REQUIRE_PHYSICAL_UNLOCK = 1 << 2,
} route_flags_t;

typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *);
    uint8_t flags;
    bool is_websocket;
    esp_err_t (*ws_pre_handshake_cb)(httpd_req_t *);
    esp_err_t (*ws_post_handshake_cb)(httpd_req_t *);
} api_route_t;

static esp_err_t rest_api_wrapper(httpd_req_t * req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    if (set_cors_headers(req) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_OK;
    }

    const api_route_t *route = (const api_route_t *)req->user_ctx;
    bool skip_auth = (route->flags & ROUTE_FLAG_AUTH_PUBLIC) ||
                     ((route->flags & ROUTE_FLAG_AUTH_RECOVERY) && !nvs_config_get_bool(NVS_CONFIG_AUTH_READ_REQUIRED));
    if (!skip_auth) {
        if (http_auth_validate(req) != ESP_OK) {
            return req->content_len > 0 ? ESP_FAIL : ESP_OK;
        }
    }

    if ((route->flags & ROUTE_FLAG_REQUIRE_PHYSICAL_UNLOCK) && !ota_security_is_update_allowed()) {
        httpd_resp_set_hdr(req, "Connection", "close");
        HTTP_send_json_error(req, "403 Forbidden", "Physical unlock required. Press the BOOT button or use a recovery PIN.");
        return ESP_FAIL;
    }

    return route->handler(req);
}

esp_err_t HTTP_send_json_error(httpd_req_t * req, const char * status, const char * message)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");

    cJSON * root = cJSON_CreateObject();
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(root, "message", message);

    int prebuffer_len = 128;
    esp_err_t res = HTTP_send_json(req, root, &prebuffer_len);
    cJSON_Delete(root);
    return res;
}

/* Recovery handler */
static esp_err_t rest_recovery_handler(httpd_req_t * req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    if (http_auth_validate(req) != ESP_OK) {
        return req->content_len > 0 ? ESP_FAIL : ESP_OK;
    }

    extern const unsigned char recovery_page_start[] asm("_binary_recovery_page_html_start");
    extern const unsigned char recovery_page_end[] asm("_binary_recovery_page_html_end");
    const size_t recovery_page_size = (recovery_page_end - recovery_page_start);
    httpd_resp_send_chunk(req, (const char*)recovery_page_start, recovery_page_size);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

/* Send a 404 as JSON for unhandled api routes */
static esp_err_t rest_api_common_handler(httpd_req_t * req)
{
    httpd_resp_set_status(req, "404 Not Found");

    httpd_resp_set_type(req, "application/json");

    cJSON * root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "error", "unknown route");

    esp_err_t res = HTTP_send_json(req, root, &api_common_prebuffer_len);

    cJSON_Delete(root);

    return res;
}

static bool file_exists(const char *path) {
    struct stat buffer;
    return (stat(path, &buffer) == 0);
}

/* Send HTTP response with the contents of the requested file from SPIFFS */
static esp_err_t serve_spiffs_file(httpd_req_t * req)
{
    char filepath[FILE_PATH_MAX];
    char gz_file[FILE_PATH_MAX];
    uint8_t filePathLength = sizeof(filepath);

    filepath[0] = '\0';
    if (req->uri[strlen(req->uri) - 1] == '/') {
        strlcat(filepath, "/index.html", filePathLength);
    } else {
        strlcat(filepath, req->uri, filePathLength);
    }
    set_content_type_from_file(req, filepath);

    strlcpy(gz_file, filepath, filePathLength);
    strlcat(gz_file, ".gz", filePathLength);

    bool serve_gz = file_exists(gz_file);
    const char *file_to_open = serve_gz ? gz_file : filepath;

    int fd = open(file_to_open, O_RDONLY, 0);
    if (fd == -1) {
        // Set status
        httpd_resp_set_status(req, "302 Temporary Redirect");
        // Redirect to the "/" root directory
        httpd_resp_set_hdr(req, "Location", "/");
        // iOS requires content in the response to detect a captive portal, simply redirecting is not sufficient.
        httpd_resp_send(req, "Redirect to the captive portal", HTTPD_RESP_USE_STRLEN);

        ESP_LOGI(TAG, "Redirecting to root");
        return ESP_OK;
    }
    if (req->uri[strlen(req->uri) - 1] != '/') {
        httpd_resp_set_hdr(req, "Cache-Control", "max-age=2592000");
    }

    if (serve_gz) {
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    }

    char * chunk = (char *)malloc(4096);
    if (!chunk) {
        close(fd);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    ssize_t read_bytes;
    do {
        /* Read file in chunks into the buffer */
        read_bytes = read(fd, chunk, 4096);
        if (read_bytes == -1) {
            ESP_LOGE(TAG, "Failed to read file : %s", file_to_open);
        } else if (read_bytes > 0) {
            /* Send the buffer contents as HTTP response chunk */
            if (httpd_resp_send_chunk(req, chunk, read_bytes) != ESP_OK) {
                free(chunk);
                close(fd);
                ESP_LOGE(TAG, "File sending failed!");
                /* Abort sending file */
                httpd_resp_sendstr_chunk(req, NULL);
                /* Respond with 500 Internal Server Error */
                httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to send file");
                return ESP_OK;
            }
        }
    } while (read_bytes > 0);
    /* Close file after sending complete */
    free(chunk);
    close(fd);
    ESP_LOGI(TAG, "File sending complete");
    /* Respond with an empty chunk to signal HTTP response completion */
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;   
}

/* Send HTTP response with the contents of the requested file from embedded flash */
static esp_err_t serve_embedded_file(httpd_req_t * req)
{
    char rel_path[FILE_PATH_MAX];
    if (req->uri[strlen(req->uri) - 1] == '/') {
        strlcpy(rel_path, "/index.html", sizeof(rel_path));
    } else {
        strlcpy(rel_path, req->uri, sizeof(rel_path));
    }

    const EmbeddedFile *ef = get_embedded_file(rel_path);
    if (ef != NULL) {
        set_content_type_from_file(req, rel_path);
        if (req->uri[strlen(req->uri) - 1] != '/') {
            httpd_resp_set_hdr(req, "Cache-Control", "max-age=2592000");
        }
        if (ef->is_gzipped) {
            httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
        }
        return httpd_resp_send(req, (const char *)ef->data, ef->size);
    }

    // Redirect to the "/" root directory if not found in embedded
    httpd_resp_set_status(req, "302 Temporary Redirect");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, "Redirect to the captive portal", HTTPD_RESP_USE_STRLEN);

    ESP_LOGI(TAG, "Redirecting to root");
    return ESP_OK;
}

/* Common GET handler for static Web UI files (dispatches to SPIFFS or embedded) */
static esp_err_t web_ui_get_handler(httpd_req_t * req)
{
    if (http_auth_validate(req) != ESP_OK) {
        return req->content_len > 0 ? ESP_FAIL : ESP_OK;
    }

    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);
    bool use_custom = nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW) && GLOBAL_STATE->filesystem_is_available;
    return use_custom ? serve_spiffs_file(req) : serve_embedded_file(req);
}

static esp_err_t handle_options_request(httpd_req_t * req)
{
    httpd_resp_send(req, NULL, 0);

    return ESP_OK;
}

static bool validate_string_field(const cJSON *item, const char *field, size_t max_len, int i) {
    if (item) {
        if (!cJSON_IsString(item)) {
            ESP_LOGW(TAG, "Pool %d: %s must be string", i, field);
            return false;
        }
        if (strlen(item->valuestring) > max_len) {
            ESP_LOGW(TAG, "Pool %d: %s too long", i, field);
            return false;
        }
    }
    return true;
}

static bool validate_number_range(const cJSON *item, const char *field, double min, double max, int i) {
    if (item) {
        if (!cJSON_IsNumber(item)) {
            ESP_LOGW(TAG, "Pool %d: %s must be number", i, field);
            return false;
        }
        if (item->valuedouble < min || item->valuedouble > max) {
            ESP_LOGW(TAG, "Pool %d: %s out of range: %.0f", i, field, item->valuedouble);
            return false;
        }
    }
    return true;
}

static bool validate_bool_or_num(const cJSON *item, const char *field, int i) {
    if (item && !cJSON_IsBool(item) && !cJSON_IsNumber(item)) {
        ESP_LOGW(TAG, "Pool %d: %s must be bool or number", i, field);
        return false;
    }
    return true;
}

static void add_string_field_default(cJSON *obj, const cJSON *pool_item, const char *field, const char *default_val) {
    cJSON *item = cJSON_GetObjectItem(pool_item, field);
    cJSON_AddStringToObject(obj, field, item && cJSON_IsString(item) ? item->valuestring : default_val);
}

static void add_number_field_default(cJSON *obj, const cJSON *pool_item, const char *field, double default_val) {
    cJSON *item = cJSON_GetObjectItem(pool_item, field);
    cJSON_AddNumberToObject(obj, field, item && cJSON_IsNumber(item) ? item->valuedouble : default_val);
}

static void add_bool_field_default(cJSON *obj, const cJSON *pool_item, const char *field, bool default_val) {
    cJSON *item = cJSON_GetObjectItem(pool_item, field);
    cJSON_AddBoolToObject(obj, field, item ? (cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0)) : default_val);
}

static bool validate_pool_json(const cJSON *pool_item, int i) {
    if (!cJSON_IsObject(pool_item)) {
        ESP_LOGW(TAG, "Pool index %d is not an object", i);
        return false;
    }

    cJSON *url = cJSON_GetObjectItem(pool_item, "stratumURL");
    if (!url || !cJSON_IsString(url) || strlen(url->valuestring) == 0) {
        ESP_LOGW(TAG, "Pool %d: stratumURL is required and cannot be empty", i);
        return false;
    }

    cJSON *port = cJSON_GetObjectItem(pool_item, "stratumPort");
    if (!port || !cJSON_IsNumber(port)) {
        ESP_LOGW(TAG, "Pool %d: stratumPort is required", i);
        return false;
    }

    cJSON *user = cJSON_GetObjectItem(pool_item, "stratumUser");
    if (!user || !cJSON_IsString(user) || strlen(user->valuestring) == 0) {
        ESP_LOGW(TAG, "Pool %d: stratumUser is required and cannot be empty", i);
        return false;
    }

    cJSON *proto = cJSON_GetObjectItem(pool_item, "stratumProtocol");
    if (proto) {
        if (!validate_string_field(proto, "stratumProtocol", 255, i)) return false;
        if (stratum_protocol_from_string(proto->valuestring) == STRATUM_PROTOCOL_UNKNOWN) {
            ESP_LOGW(TAG, "Pool %d: invalid stratumProtocol: '%s'", i, proto->valuestring);
            return false;
        }
    }

    if (!validate_string_field(url, "stratumURL", 255, i)) return false;
    if (!validate_number_range(port, "stratumPort", 1, 65535, i)) return false;
    if (!validate_string_field(user, "stratumUser", 255, i)) return false;
    if (!validate_string_field(cJSON_GetObjectItem(pool_item, "stratumPassword"), "stratumPassword", 255, i)) return false;
    if (!validate_number_range(cJSON_GetObjectItem(pool_item, "stratumSuggestedDifficulty"), "stratumSuggestedDifficulty", 0, 1e18, i)) return false;
    if (!validate_bool_or_num(cJSON_GetObjectItem(pool_item, "stratumExtranonceSubscribe"), "stratumExtranonceSubscribe", i)) return false;
    if (!validate_number_range(cJSON_GetObjectItem(pool_item, "stratumTLS"), "stratumTLS", 0, 2, i)) return false;
    if (!validate_string_field(cJSON_GetObjectItem(pool_item, "stratumCert"), "stratumCert", 3000, i)) return false;
    if (!validate_bool_or_num(cJSON_GetObjectItem(pool_item, "stratumDecodeCoinbase"), "stratumDecodeCoinbase", i)) return false;
    if (!validate_bool_or_num(cJSON_GetObjectItem(pool_item, "stratumShareWarning"), "stratumShareWarning", i)) return false;

    cJSON *v2chan = cJSON_GetObjectItem(pool_item, "stratumV2ChannelType");
    if (v2chan) {
        if (!validate_string_field(v2chan, "stratumV2ChannelType", 255, i)) return false;
        if (sv2_channel_type_from_string(v2chan->valuestring) == SV2_CHANNEL_UNKNOWN) {
            ESP_LOGW(TAG, "Pool %d: invalid stratumV2ChannelType: '%s'", i, v2chan->valuestring);
            return false;
        }
    }

    if (!validate_string_field(cJSON_GetObjectItem(pool_item, "stratumV2AuthorityPubkey"), "stratumV2AuthorityPubkey", 128, i)) return false;
    if (!validate_bool_or_num(cJSON_GetObjectItem(pool_item, "stratumV2RequireAuth"), "stratumV2RequireAuth", i)) return false;

    return true;
}

static void update_pool_nvs(const cJSON *pool_item, int i, GlobalState *GLOBAL_STATE, bool *reconnect_required)
{
    if (reconnect_required) {
        *reconnect_required = false;
    }
    cJSON *p_obj = cJSON_CreateObject();
    
    char *old_json_str = nvs_config_get_string_indexed(NVS_CONFIG_POOL, i);
    cJSON *new_pass = cJSON_GetObjectItem(pool_item, "stratumPassword");
    const char *pass_to_save = NULL;
    char *old_pass = NULL;
    
    if (new_pass && cJSON_IsString(new_pass) && strcmp(new_pass->valuestring, "*****") == 0) {
        if (old_json_str && strlen(old_json_str) > 0) {
            cJSON *old_json = cJSON_Parse(old_json_str);
            if (old_json) {
                cJSON *old_pass_item = cJSON_GetObjectItem(old_json, "stratumPassword");
                if (old_pass_item && cJSON_IsString(old_pass_item)) {
                    old_pass = strdup(old_pass_item->valuestring);
                }
                cJSON_Delete(old_json);
            }
        }
        pass_to_save = old_pass ? old_pass : "x";
    } else if (new_pass && cJSON_IsString(new_pass)) {
        pass_to_save = new_pass->valuestring;
    } else {
        pass_to_save = "x";
    }

    add_string_field_default(p_obj, pool_item, "stratumProtocol", STRATUM_V1);
    add_string_field_default(p_obj, pool_item, "stratumURL", "");
    add_number_field_default(p_obj, pool_item, "stratumPort", 3333);
    add_string_field_default(p_obj, pool_item, "stratumUser", "");
    cJSON_AddStringToObject(p_obj, "stratumPassword", pass_to_save);
    add_number_field_default(p_obj, pool_item, "stratumSuggestedDifficulty", 0);
    add_bool_field_default(p_obj, pool_item, "stratumExtranonceSubscribe", false);
    add_number_field_default(p_obj, pool_item, "stratumTLS", 0);
    add_string_field_default(p_obj, pool_item, "stratumCert", "");
    add_bool_field_default(p_obj, pool_item, "stratumDecodeCoinbase", true);
    add_bool_field_default(p_obj, pool_item, "stratumShareWarning", true);
    add_string_field_default(p_obj, pool_item, "stratumV2ChannelType", sv2_channel_type_to_string(SV2_CHANNEL_EXTENDED));
    add_string_field_default(p_obj, pool_item, "stratumV2AuthorityPubkey", "");
    add_bool_field_default(p_obj, pool_item, "stratumV2RequireAuth", false);

    char *json_str = cJSON_PrintUnformatted(p_obj);
    bool modified = true;
    if (json_str) {
        if (old_json_str && strcmp(old_json_str, json_str) == 0) {
            modified = false;
        } else {
            nvs_config_set_string_indexed(NVS_CONFIG_POOL, i, json_str);
        }
        free(json_str);
    }
    cJSON_Delete(p_obj);
    if (old_pass) free(old_pass);
    if (old_json_str) free(old_json_str);

    if (modified) {
        SYSTEM_load_pool_from_nvs(GLOBAL_STATE, i, reconnect_required);
    }
}

bool check_settings_and_update(const cJSON * const root, char **redirect_url, GlobalState * GLOBAL_STATE)
{
    bool result = true;
    char *old_hostname = NULL;
    bool hostname_changed = false;

    // Check for hostname change first
    cJSON *hostname_item = cJSON_GetObjectItem(root, "hostname");
    if (hostname_item && cJSON_IsString(hostname_item)) {
        old_hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
        char normalized_new_hostname[64];
        strlcpy(normalized_new_hostname, hostname_item->valuestring, sizeof(normalized_new_hostname));
        normalize_hostname(normalized_new_hostname, sizeof(normalized_new_hostname));
        if (strcmp(old_hostname, normalized_new_hostname) != 0) {
            hostname_changed = true;
            ESP_LOGI(TAG, "Hostname change detected: %s -> %s", old_hostname, hostname_item->valuestring);
        }
    }

    for (NvsConfigKey key = 0; key < NVS_CONFIG_COUNT; key++) {
        Settings *setting = nvs_config_get_settings(key);
        if (!setting->rest_name) continue;
        if (key == NVS_CONFIG_POOL) continue;

        cJSON * item = cJSON_GetObjectItem(root, setting->rest_name);
        if (!item) continue;

        switch (setting->type) {
            case TYPE_STR: {
                if (!cJSON_IsString(item)) {
                    ESP_LOGW(TAG, "Invalid type for '%s', expected string", setting->rest_name);                            
                    result = false;
                } else {
                    const size_t str_value_len = strlen(item->valuestring);
                    if ((str_value_len < setting->min) || (str_value_len > setting->max)) {
                        if (key == NVS_CONFIG_AXEOS_PASSWORD || key == NVS_CONFIG_WIFI_PASS) {
                            ESP_LOGW(TAG, "Value for '%s' is out of length (%d-%d)", setting->rest_name, setting->min, setting->max);
                        } else {
                            ESP_LOGW(TAG, "Value '%s' for '%s' is out of length (%d-%d)", item->valuestring, setting->rest_name, setting->min, setting->max);
                        }
                        result = false;
                    }
                }
                break;
            }
            case TYPE_U16:
            case TYPE_I32: {
                if (!cJSON_IsNumber(item)) {
                    ESP_LOGW(TAG, "Invalid type for '%s', expected number", setting->rest_name);                            
                    result = false;
                } else if ((item->valueint < setting->min) || (item->valueint > setting->max)) {
                    ESP_LOGW(TAG, "Value '%d' for '%s' is out of range", item->valueint, setting->rest_name);
                    result = false;
                }
                break;
            }
            case TYPE_U64: {
                if (!cJSON_IsNumber(item)) {
                    ESP_LOGW(TAG, "Invalid type for '%s', expected number", setting->rest_name);                            
                    result = false;
                } else if ((item->valuedouble < setting->min) || (item->valuedouble > setting->max)) {
                    ESP_LOGW(TAG, "Value '%lld' for '%s' is out of range", (long long)item->valuedouble, setting->rest_name);
                    result = false;
                }
                break;
            }
            case TYPE_FLOAT: {
                if (!cJSON_IsNumber(item)) {
                    ESP_LOGW(TAG, "Invalid type for '%s', expected number", setting->rest_name);                            
                    result = false;
                } else if ((item->valuedouble < setting->min) || (item->valuedouble > setting->max)) {
                    ESP_LOGW(TAG, "Value '%f' for '%s' is out of range", item->valuedouble, setting->rest_name);
                    result = false;
                }
                break;
            }
            case TYPE_BOOL: {
                if (!cJSON_IsNumber(item) && !cJSON_IsBool(item) && !cJSON_IsTrue(item) && !cJSON_IsFalse(item)) {
                    ESP_LOGW(TAG, "Invalid type for '%s', expected bool", setting->rest_name);                            
                    result = false;
                } else if ((item->valueint < setting->min) || (item->valueint > setting->max)) {
                    ESP_LOGW(TAG, "Value '%d' for '%s' is out of range", item->valueint, setting->rest_name);
                    result = false;
                }
                break;
            }
        }

        if (key == NVS_CONFIG_DISPLAY && cJSON_IsString(item) && get_display_config(item->valuestring) == NULL) {
            ESP_LOGW(TAG, "Invalid display config: '%s'", item->valuestring);
            result = false;
        }
        if (key == NVS_CONFIG_ROTATION && item->valueint != 0 && item->valueint != 90 && item->valueint != 180 && item->valueint != 270) {
            ESP_LOGW(TAG, "Invalid display rotation: '%d'", item->valueint);
            result = false;
        }
    }

    // Validate pools array separately
    cJSON *pools_item = cJSON_GetObjectItem(root, "pools");
    if (pools_item) {
        if (!cJSON_IsArray(pools_item)) {
            ESP_LOGW(TAG, "Invalid type for 'pools', expected array");
            result = false;
        } else {
            int size = cJSON_GetArraySize(pools_item);
            for (int i = 0; i < size; i++) {
                cJSON *pool_item = cJSON_GetArrayItem(pools_item, i);
                cJSON *id_item = cJSON_GetObjectItem(pool_item, "id");
                if (!id_item || !cJSON_IsNumber(id_item)) {
                    ESP_LOGW(TAG, "Pool item at index %d is missing required 'id' number", i);
                    result = false;
                    break;
                }
                int idx = id_item->valueint;
                if (idx < 0 || idx >= MAX_POOLS) {
                    ESP_LOGW(TAG, "Pool item has invalid 'id': %d", idx);
                    result = false;
                    break;
                }
                if (!validate_pool_json(pool_item, idx)) {
                    result = false;
                    break;
                }
            }
        }
    }

    if (result) {
        bool auth_settings_changed = false;
        // update NVS (if result is okay) and clean up    
        for (NvsConfigKey key = 0; key < NVS_CONFIG_COUNT; key++) {
            Settings *setting = nvs_config_get_settings(key);
            if (!setting || !setting->rest_name) continue;
            if (key == NVS_CONFIG_POOL) continue;
            if (key == NVS_CONFIG_DISPLAY && GLOBAL_STATE->DEVICE_CONFIG.pins.i80 != NULL) continue;

            cJSON * item = cJSON_GetObjectItem(root, setting->rest_name);
            if (!item) continue;

            switch(setting->type) {
                case TYPE_STR:

                    if (key == NVS_CONFIG_HOSTNAME)
                    {
                        char normalized_hostname[64];
                        strlcpy(normalized_hostname, item->valuestring, sizeof(normalized_hostname));
                        normalize_hostname(normalized_hostname, sizeof(normalized_hostname));
                        if (!nvs_config_set_string(key, normalized_hostname)) {
                            result = false;
                        } else {
                            update_mdns_hostname(normalized_hostname, GLOBAL_STATE);
                            ESP_LOGI(TAG, "Updated hostname to: %s", normalized_hostname);
                        }
                    }
                    else if ((key == NVS_CONFIG_AXEOS_PASSWORD || key == NVS_CONFIG_WIFI_PASS) &&
                             strcmp(item->valuestring, "*****") == 0)
                    {
                        // Ignore masked password placeholder
                    }
                    else
                    {
                        if (!nvs_config_set_string(key, item->valuestring)) {
                            result = false;
                        } else if (key == NVS_CONFIG_AXEOS_PASSWORD) {
                            auth_settings_changed = true;
                        }
                    }

                    break;
                case TYPE_U16:
                    nvs_config_set_u16(key, (uint16_t)item->valueint);
                    break;
                case TYPE_I32:
                    nvs_config_set_i32(key, item->valueint);
                    break;
                case TYPE_U64:
                    nvs_config_set_u64(key, (uint64_t)item->valuedouble);
                    break;
                case TYPE_BOOL: {
                    bool enable = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
                    if (key == NVS_CONFIG_OTA_BUTTON_REQUIRED && enable &&
                        !nvs_config_get_bool(NVS_CONFIG_OTA_BUTTON_REQUIRED)) {
                        ota_security_lock();
                    }
                    if (key == NVS_CONFIG_AUTH_READ_REQUIRED &&
                        enable != nvs_config_get_bool(NVS_CONFIG_AUTH_READ_REQUIRED)) {
                        auth_settings_changed = true;
                    }
                    nvs_config_set_bool(key, enable);
                    break;
                }
                case TYPE_FLOAT:
                    nvs_config_set_float(key, (float)item->valuedouble);
                    break;
            }
        }

        if (auth_settings_changed) {
            websocket_close_all_clients();
        }

        bool pool_reconnect_required[MAX_POOLS] = {false};
        // Save pools array to NVS
        if (pools_item && cJSON_IsArray(pools_item)) {
            int size = cJSON_GetArraySize(pools_item);
            for (int i = 0; i < size; i++) {
                cJSON *pool_item = cJSON_GetArrayItem(pools_item, i);
                cJSON *id_item = cJSON_GetObjectItem(pool_item, "id");
                if (id_item && cJSON_IsNumber(id_item)) {
                    int idx = id_item->valueint;
                    if (idx >= 0 && idx < MAX_POOLS) {
                        update_pool_nvs(pool_item, idx, GLOBAL_STATE, &pool_reconnect_required[idx]);
                    }
                }
            }
        }

        cJSON *use_fallback_item = cJSON_GetObjectItem(root, "useFallbackStratum");
        if (pools_item != NULL || use_fallback_item != NULL) {
            bool old_use_fallback = GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum;

            SYSTEM_reload_pool_config(GLOBAL_STATE);

            bool pool_selection_changed = (GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum != old_use_fallback) ||
                                          (use_fallback_item != NULL);

            if (pool_selection_changed) {
                uint16_t sec_idx = GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index;
                GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback =
                    GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum &&
                    stratum_is_pool_configured(GLOBAL_STATE, sec_idx);
                stratum_notify_pool_selection_changed(GLOBAL_STATE);
            } else {
                for (int i = 0; i < MAX_POOLS; i++) {
                    if (pool_reconnect_required[i]) {
                        stratum_notify_pool_modified(GLOBAL_STATE, i);
                    }
                }
            }
        }
    }

    // Set redirect URL if hostname changed
    if (hostname_changed && redirect_url) {
        char *current_hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
        if (current_hostname) {
            *redirect_url = malloc(256);
            if (*redirect_url) {
                snprintf(*redirect_url, 256, "http://%s.local", current_hostname);
                ESP_LOGI(TAG, "Hostname redirect URL set: %s", *redirect_url);
            }
            free(current_hostname);
        }
    }

    if (old_hostname) {
        free(old_hostname);
    }

    return result;
}

static esp_err_t PATCH_update_settings(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    int total_len = req->content_len;
    if (total_len <= 0 || total_len > MAX_REST_PAYLOAD_SIZE) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Content length invalid or too large");
        return ESP_OK;
    }

    char * buf = (char *)malloc(total_len + 1);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    int cur_len = 0;
    while (cur_len < total_len) {
        int received = httpd_req_recv(req, buf + cur_len, total_len - cur_len);
        if (received <= 0) {
            free(buf);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive update payload");
            return ESP_FAIL;
        }
        cur_len += received;
    }
    buf[total_len] = '\0';

    cJSON * root = cJSON_Parse(buf);
    free(buf);
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_OK;
    }

    cJSON *ota_button_item = cJSON_GetObjectItem(root, "otaButtonRequired");
    bool ota_button_required = cJSON_IsTrue(ota_button_item) ||
                               (cJSON_IsNumber(ota_button_item) && ota_button_item->valueint != 0);
    if (ota_button_item && (cJSON_IsBool(ota_button_item) || cJSON_IsNumber(ota_button_item)) &&
        !ota_button_required && !ota_security_is_update_allowed()) {
        cJSON_Delete(root);
        HTTP_send_json_error(req, "403 Forbidden", "Press the BOOT button before disabling OTA protection");
        return ESP_OK;
    }

    cJSON *hostname_item = cJSON_GetObjectItem(root, "hostname");
    char *current_hostname = cJSON_IsString(hostname_item) ? nvs_config_get_string(NVS_CONFIG_HOSTNAME) : NULL;
    bool hostname_changed = cJSON_IsString(hostname_item) &&
                            (current_hostname == NULL || strcmp(current_hostname, hostname_item->valuestring) != 0);
    free(current_hostname);

    char *redirect_url = NULL;
    if (!check_settings_and_update(root, &redirect_url, GLOBAL_STATE)) {
        cJSON_Delete(root);
        if (redirect_url) {
            free(redirect_url);
        }
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Wrong API input");
        return ESP_OK;
    }

    if (hostname_changed) {
        esp_err_t err = wifi_apply_hostname(hostname_item->valuestring);
        if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_IF_NOT_READY) {
            ESP_LOGW(TAG, "Failed to apply hostname live: %s", esp_err_to_name(err));
        }
    }

    if (redirect_url) {
        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "status", "success");
        cJSON *redirect = cJSON_CreateObject();
        cJSON_AddStringToObject(redirect, "url", redirect_url);
        cJSON_AddNumberToObject(redirect, "delay", 2000);
        cJSON_AddStringToObject(redirect, "message", "Hostname updated. Redirecting to new address...");
        cJSON_AddItemToObject(response, "redirect", redirect);
        
        ESP_LOGI(TAG, "Sending hostname change redirect response");
        esp_err_t res = HTTP_send_json(req, response, &api_common_prebuffer_len);
        cJSON_Delete(response);
        free(redirect_url);
        cJSON_Delete(root);
        return res;
    } else {
        cJSON_Delete(root);
        httpd_resp_send_chunk(req, NULL, 0);
        return ESP_OK;
    }
}

static esp_err_t POST_identify(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    ESP_LOGI(TAG, "Identify mode enabled for 30s");

    httpd_resp_set_type(req, "application/json");

    cJSON * root = cJSON_CreateObject();
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
        return ESP_OK;
    }

    if (GLOBAL_STATE->SYSTEM_MODULE.identify_mode_time_ms > 0) {
        GLOBAL_STATE->SYSTEM_MODULE.identify_mode_time_ms = 0;
        cJSON_AddStringToObject(root, "message", "The device no longer says \"Hi!\".");
    } else {
        GLOBAL_STATE->SYSTEM_MODULE.identify_mode_time_ms = 30000;
         cJSON_AddStringToObject(root, "message", "The device says \"Hi!\" for 30 seconds.");
    }

    esp_err_t res = HTTP_send_json(req, root, &api_common_prebuffer_len);

    cJSON_Delete(root);

    return res;
}

static esp_err_t POST_restart(httpd_req_t * req)
{
    ESP_LOGI(TAG, "Restarting System because of API Request");

    httpd_resp_set_type(req, "application/json");

    cJSON * root = cJSON_CreateObject();
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
        return ESP_OK;
    }

    cJSON_AddStringToObject(root, "message", "System will restart shortly.");

    // Send HTTP response before restarting
    esp_err_t res = HTTP_send_json(req, root, &api_common_prebuffer_len);

    cJSON_Delete(root);

    // Delay to ensure the response is sent
    vTaskDelay(1000 / portTICK_PERIOD_MS);

    // Restart the system
    esp_restart();

    // This return statement will never be reached, but it's good practice to include it
    return res;
}

static esp_err_t POST_dismiss_block_found(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    ESP_LOGI(TAG, "Dismissing block found notification");

    httpd_resp_set_type(req, "application/json");

    cJSON * root = cJSON_CreateObject();
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
        return ESP_OK;
    }

    GLOBAL_STATE->SYSTEM_MODULE.show_new_block = false;

    cJSON_AddNumberToObject(root, "blockFound", GLOBAL_STATE->SYSTEM_MODULE.block_found);
    cJSON_AddBoolToObject(root, "showNewBlock", GLOBAL_STATE->SYSTEM_MODULE.show_new_block);
    cJSON_AddStringToObject(root, "message", "Block found notification dismissed");

    esp_err_t res = HTTP_send_json(req, root, &api_common_prebuffer_len);

    cJSON_Delete(root);

    return res;
}

static esp_err_t PUT_system_pool(httpd_req_t *req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    const char *last_slash = strrchr(req->uri, '/');
    if (!last_slash) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing pool index");
    }
    int idx = atoi(last_slash + 1);
    if (idx < 0 || idx >= MAX_POOLS) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid pool index");
    }

    int total_len = req->content_len;
    if (total_len <= 0 || total_len > MAX_REST_PAYLOAD_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request length");
    }

    char *buf = (char *)malloc(total_len + 1);
    if (!buf) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    }

    int received = httpd_req_recv(req, buf, total_len);
    if (received <= 0) {
        free(buf);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive request data");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
    }

    if (!validate_pool_json(root, idx)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid pool configuration payload");
    }

    bool reconnect_required = false;
    update_pool_nvs(root, idx, GLOBAL_STATE, &reconnect_required);
    cJSON_Delete(root);

    SYSTEM_reload_pool_config(GLOBAL_STATE);
    if (reconnect_required) {
        stratum_notify_pool_modified(GLOBAL_STATE, idx);
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "message", "Pool updated successfully");
    httpd_resp_set_type(req, "application/json");
    esp_err_t send_res = HTTP_send_json(req, resp, &api_common_prebuffer_len);
    cJSON_Delete(resp);

    return send_res;
}

static esp_err_t DELETE_system_pool(httpd_req_t *req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    const char *last_slash = strrchr(req->uri, '/');
    if (!last_slash) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing pool index");
    }
    int idx = atoi(last_slash + 1);
    if (idx < 0 || idx >= MAX_POOLS) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid pool index");
    }

    // Check if the index is selected as primary or fallback
    if (idx == 0 || idx == 1) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Cannot delete a pool that is currently selected as primary or fallback");
    }

    // Clear the slot in NVS
    nvs_config_set_string_indexed(NVS_CONFIG_POOL, idx, "");

    // Reload in global state memory
    SYSTEM_load_pool_from_nvs(GLOBAL_STATE, idx, NULL);
    SYSTEM_reload_pool_config(GLOBAL_STATE);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "message", "Pool cleared successfully");
    httpd_resp_set_type(req, "application/json");
    esp_err_t send_res = HTTP_send_json(req, resp, &api_common_prebuffer_len);
    cJSON_Delete(resp);

    return send_res;
}

static esp_err_t POST_mining_pause(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    GLOBAL_STATE->SYSTEM_MODULE.mining_paused = true;
    ESP_LOGI(TAG, "Mining paused by API request");

    httpd_resp_set_type(req, "application/json");
    cJSON * resp = cJSON_CreateObject();
    if (resp == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Internal error");
        return ESP_OK;
    }
    cJSON_AddStringToObject(resp, "message", "Mining paused");
    esp_err_t res = HTTP_send_json(req, resp, &api_common_prebuffer_len);
    cJSON_Delete(resp);
    return res;
}

static esp_err_t POST_mining_resume(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    GLOBAL_STATE->SYSTEM_MODULE.mining_paused = false;
    ESP_LOGI(TAG, "Mining resumed by API request");

    httpd_resp_set_type(req, "application/json");
    cJSON * resp = cJSON_CreateObject();
    if (resp == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Internal error");
        return ESP_OK;
    }
    cJSON_AddStringToObject(resp, "message", "Mining resumed");
    esp_err_t res = HTTP_send_json(req, resp, &api_common_prebuffer_len);
    cJSON_Delete(resp);
    return res;
}

/* Simple handler for getting system handler */
static esp_err_t GET_system_info(httpd_req_t *req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    httpd_resp_set_type(req, "application/json");

    const yyjson_alc *alc = yyjson_psram_alc();
    yyjson_mut_doc *root_doc = system_api_get_full_doc(GLOBAL_STATE, alc);
    if (!root_doc) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    yyjson_mut_val *root = yyjson_mut_doc_get_root(root_doc);

    // Add mDNS-specific fields on top of the base system info
    char * hostname_base = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    char * mdns_hostname = GLOBAL_STATE->SYSTEM_MODULE.mdns_hostname;
    char full_hostname[72]; // 64 (mdns_hostname max) + 6 (".local") + 2 (margin)
    
    if (mdns_hostname != NULL && strlen(mdns_hostname) > 0) {
        snprintf(full_hostname, sizeof(full_hostname), "%s.local", mdns_hostname);
    } else {
        snprintf(full_hostname, sizeof(full_hostname), "%s.local", hostname_base ? hostname_base : "unknown");
    }

    yyjson_mut_obj_add_strcpy(root_doc, root, "fullHostname", full_hostname);
    if (mdns_hostname != NULL && strlen(mdns_hostname) > 0) {
        yyjson_mut_obj_add_strcpy(root_doc, root, "mdnsHostname", mdns_hostname);
    }

    free(hostname_base);

    size_t len = 0;
    yyjson_write_err err = {0};
    char *json_str = yyjson_mut_write_opts(root_doc, YYJSON_WRITE_INF_AND_NAN_AS_NULL | YYJSON_WRITE_ALLOW_INVALID_UNICODE, alc, &len, &err);
    esp_err_t res = ESP_FAIL;
    if (json_str) {
        httpd_resp_set_type(req, "application/json");
        res = httpd_resp_send(req, json_str, len);
        yyjson_alc_free(alc, json_str);
    } else {
        ESP_LOGE(TAG, "GET_system_info yyjson_mut_write_opts failed: code %u, %s", err.code, err.msg ? err.msg : "unknown");
        httpd_resp_send_500(req);
    }

    yyjson_mut_doc_free(root_doc);

    return res;
}

static esp_err_t POST_system_boot(httpd_req_t *req)
{
    if (!ota_security_is_update_allowed()) {
        httpd_resp_set_hdr(req, "Connection", "close");
        HTTP_send_json_error(req, "403 Forbidden", "Press the BOOT button to unlock firmware activation for 120 seconds");
        return ESP_FAIL;
    }

    int total_len = req->content_len;
    if (total_len <= 0 || total_len > MAX_REST_PAYLOAD_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Content length invalid or too large");
    }

    char *buf = malloc(total_len + 1);
    if (!buf) {
        return httpd_resp_send_500(req);
    }

    int ret = httpd_req_recv(req, buf, total_len);
    if (ret <= 0) {
        free(buf);
        return httpd_resp_send_500(req);
    }
    buf[ret] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
    }

    cJSON *p_label = cJSON_GetObjectItem(root, "partition");
    if (!cJSON_IsString(p_label)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing partition label");
    }

    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, p_label->valuestring);
    if (p == NULL) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Partition not found");
    }

    esp_app_desc_t app_desc;
    if (esp_ota_get_partition_description(p, &app_desc) != ESP_OK) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No valid firmware found on partition");
    }

    esp_err_t err = esp_ota_set_boot_partition(p);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to set boot partition");
    }

    // Reset custom WWW so the booted partition defaults to its matching embedded Web UI
    SYSTEM_reset_custom_www();

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "message", "Next boot partition set successfully. Rebooting...");
    httpd_resp_set_type(req, "application/json");
    esp_err_t send_res = HTTP_send_json(req, resp, &api_common_prebuffer_len);
    cJSON_Delete(resp);

    // Delay to ensure the response is sent
    vTaskDelay(1000 / portTICK_PERIOD_MS);

    // Restart the system
    esp_restart();

    return send_res;
}

static esp_err_t send_yyjson_response(httpd_req_t *req, yyjson_mut_doc *doc, const yyjson_alc *alc)
{
    size_t len = 0;
    char *json_str = yyjson_mut_write_opts(doc, YYJSON_WRITE_NOFLAG, alc, &len, NULL);
    if (!json_str) {
        return httpd_resp_send_500(req);
    }
    httpd_resp_set_type(req, "application/json");
    esp_err_t res = httpd_resp_send(req, json_str, len);
    yyjson_alc_free(alc, json_str);
    return res;
}

static esp_err_t GET_security_pin(httpd_req_t *req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);
    ota_security_status_t status = {0};
    ota_security_get_status(&status);

    const yyjson_alc *alc = yyjson_psram_alc();
    yyjson_mut_doc *doc = yyjson_mut_doc_new(alc);
    if (!doc) {
        return httpd_resp_send_500(req);
    }
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "pending", status.pending_remaining_s > 0);
    yyjson_mut_obj_add_uint(doc, root, "pendingRemaining", status.pending_remaining_s);
    yyjson_mut_obj_add_bool(doc, root, "active", status.active_remaining_s > 0);
    yyjson_mut_obj_add_uint(doc, root, "activeRemaining", status.active_remaining_s);
    yyjson_mut_obj_add_uint(doc, root, "attemptsLeft", status.attempts_left);
    yyjson_mut_obj_add_bool(doc, root, "unlocked", status.unlock_remaining_s > 0);
    yyjson_mut_obj_add_uint(doc, root, "unlockRemaining", status.unlock_remaining_s);
    yyjson_mut_obj_add_bool(doc, root, "displayActive", GLOBAL_STATE->SYSTEM_MODULE.is_screen_active);

    esp_err_t res = send_yyjson_response(req, doc, alc);
    yyjson_mut_doc_free(doc);
    return res;
}

static esp_err_t POST_security_pin(httpd_req_t *req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);
    uint32_t pending_remaining = 0;
    ota_pin_request_result_t result = ota_security_request_pin(GLOBAL_STATE->SYSTEM_MODULE.is_screen_active, &pending_remaining);

    switch (result) {
        case OTA_PIN_REQ_NO_DISPLAY:
            return HTTP_send_json_error(req, "409 Conflict", "No active display available to show recovery PIN");
        case OTA_PIN_REQ_ALREADY_UNLOCKED:
            return HTTP_send_json_error(req, "409 Conflict", "Device is already physically unlocked");
        case OTA_PIN_REQ_ALREADY_ACTIVE:
            return HTTP_send_json_error(req, "409 Conflict", "A recovery PIN is already active");
        case OTA_PIN_REQ_STORAGE_ERROR:
            return HTTP_send_json_error(req, "500 Internal Server Error", "Failed to persist recovery PIN request");
        case OTA_PIN_REQ_OK:
        case OTA_PIN_REQ_ALREADY_PENDING:
            break;
    }

    const yyjson_alc *alc = yyjson_psram_alc();
    yyjson_mut_doc *doc = yyjson_mut_doc_new(alc);
    if (!doc) {
        return httpd_resp_send_500(req);
    }
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "pending", true);
    yyjson_mut_obj_add_uint(doc, root, "pendingRemaining", pending_remaining);
    yyjson_mut_obj_add_str(doc, root, "message", "Recovery PIN requested. Power-cycle the device to display the PIN.");

    esp_err_t res = send_yyjson_response(req, doc, alc);
    yyjson_mut_doc_free(doc);
    return res;
}

static esp_err_t POST_security_unlock(httpd_req_t *req)
{
    int total_len = req->content_len;
    if (total_len <= 0 || total_len > 128) {
        if (total_len > 0) {
            httpd_resp_set_hdr(req, "Connection", "close");
        }
        HTTP_send_json_error(req, "400 Bad Request", "Invalid request payload");
        return total_len > 0 ? ESP_FAIL : ESP_OK;
    }

    char buf[128 + YYJSON_PADDING_SIZE];
    int cur_len = 0;
    while (cur_len < total_len) {
        int received = httpd_req_recv(req, buf + cur_len, total_len - cur_len);
        if (received <= 0) {
            memset(buf, 0, sizeof(buf));
            if (received == HTTPD_SOCK_ERR_TIMEOUT) {
                httpd_resp_set_hdr(req, "Connection", "close");
                HTTP_send_json_error(req, "408 Request Timeout", "Request timeout");
                return ESP_FAIL;
            }
            return httpd_resp_send_500(req);
        }
        cur_len += received;
    }
    memset(buf + total_len, 0, YYJSON_PADDING_SIZE);

    yyjson_doc *req_doc = yyjson_read(buf, (size_t)total_len, YYJSON_READ_INSITU);
    if (!req_doc) {
        memset(buf, 0, sizeof(buf));
        return HTTP_send_json_error(req, "400 Bad Request", "Invalid JSON");
    }

    yyjson_val *pin_item = yyjson_obj_get(yyjson_doc_get_root(req_doc), "pin");
    const char *pin_str = yyjson_is_str(pin_item) ? yyjson_get_str(pin_item) : NULL;
    bool valid_format = (pin_str != NULL && yyjson_get_len(pin_item) == OTA_PIN_LENGTH);
    for (size_t i = 0; valid_format && i < OTA_PIN_LENGTH; i++) {
        if (pin_str[i] < '0' || pin_str[i] > '9') {
            valid_format = false;
        }
    }
    if (!valid_format) {
        yyjson_doc_free(req_doc);
        memset(buf, 0, sizeof(buf));
        return HTTP_send_json_error(req, "400 Bad Request", "PIN must be 6 digits");
    }

    uint32_t attempts_left = 0;
    ota_pin_verify_result_t result = ota_security_verify_pin(pin_str, &attempts_left);
    yyjson_doc_free(req_doc);
    memset(buf, 0, sizeof(buf));

    if (result == OTA_PIN_VERIFY_INACTIVE) {
        return HTTP_send_json_error(req, "409 Conflict", "No active recovery PIN");
    }

    const yyjson_alc *alc = yyjson_psram_alc();
    yyjson_mut_doc *doc = yyjson_mut_doc_new(alc);
    if (!doc) {
        return httpd_resp_send_500(req);
    }
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    if (result == OTA_PIN_VERIFY_OK) {
        yyjson_mut_obj_add_str(doc, root, "message", "OTA unlocked");
        yyjson_mut_obj_add_uint(doc, root, "otaUnlockRemaining", ota_security_remaining_seconds());
    } else if (result == OTA_PIN_VERIFY_EXHAUSTED) {
        httpd_resp_set_status(req, "403 Forbidden");
        yyjson_mut_obj_add_str(doc, root, "message", "Too many failed attempts. Request a new recovery PIN and power-cycle the device.");
        yyjson_mut_obj_add_uint(doc, root, "attemptsLeft", 0);
    } else {
        httpd_resp_set_status(req, "403 Forbidden");
        char msg[64];
        snprintf(msg, sizeof(msg), "Invalid PIN (%" PRIu32 " %s remaining)",
                 attempts_left, attempts_left == 1 ? "attempt" : "attempts");
        yyjson_mut_obj_add_strcpy(doc, root, "message", msg);
        yyjson_mut_obj_add_uint(doc, root, "attemptsLeft", attempts_left);
    }

    esp_err_t res = send_yyjson_response(req, doc, alc);
    yyjson_mut_doc_free(doc);
    return res;
}

static esp_err_t GET_system_firmware_checksum(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");

    const esp_partition_t *running = esp_ota_get_running_partition();
    const char *sha256_hex = NULL;
    uint32_t image_len = 0;
    if (running == NULL || firmware_checksum_get_running(&sha256_hex, &image_len) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to compute firmware checksum");
    }

    const esp_app_desc_t *app_desc = esp_app_get_description();

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "partition", running->label);
    cJSON_AddStringToObject(root, "version", app_desc->version);
    cJSON_AddNumberToObject(root, "size", image_len);
    cJSON_AddStringToObject(root, "sha256", sha256_hex);

    esp_err_t res = HTTP_send_json(req, root, &api_common_prebuffer_len);
    cJSON_Delete(root);

    return res;
}

struct StatsSerializeContext {
    yyjson_mut_doc *doc;
    yyjson_mut_val *statsArray;
    const int *active_cols;
    int num_active;
    const yyjson_alc *alc;
    char *json_str;
    size_t len;
};

static void serialize_stats_cb(const struct StatisticsData *rows, uint16_t count, void *ctx)
{
    struct StatsSerializeContext *sc = (struct StatsSerializeContext *)ctx;
    for (uint16_t i = 0; i < count; i++) {
        const struct StatisticsData *row = &rows[i];
        yyjson_mut_val *valueArray = yyjson_mut_arr_add_arr(sc->doc, sc->statsArray);
        for (int c = 0; c < sc->num_active; c++) {
            yyjson_mut_val *v = yyjson_mut_raw(sc->doc, row->tokens[sc->active_cols[c]]);
            yyjson_mut_arr_add_val(valueArray, v);
        }
        yyjson_mut_arr_add_uint(sc->doc, valueArray, row->timestamp);
    }
    sc->json_str = yyjson_mut_write_opts(sc->doc, YYJSON_WRITE_NOFLAG, sc->alc, &sc->len, NULL);
}

static esp_err_t GET_system_statistics(httpd_req_t * req)
{
    httpd_resp_set_type(req, "application/json");

    size_t bufLen = httpd_req_get_url_query_len(req) + 1;
    bool dataSelection[SRC_NONE] = {false};
    bool selectionCheck = false;

    // Check query parameters
    if (1 < bufLen) {
        char buf[bufLen];
        if (httpd_req_get_url_query_str(req, buf, bufLen) == ESP_OK) {
            char columns_enc[bufLen];
            if (httpd_query_key_value(buf, "columns", columns_enc, bufLen) == ESP_OK) {
                char columns[bufLen];
                url_decode(columns, columns_enc);
                char * param = strtok(columns, ",");
                while (NULL != param) {
                    DataSource sourceParam = strToDataSource(param);
                    if (SRC_NONE != sourceParam) {
                        dataSelection[sourceParam] = true;
                        selectionCheck = true;
                    }
                    param = strtok(NULL, ",");
                }
            }
        }
    }

    if (!selectionCheck) {
        // Enable all
        for (int i = 0; i < SRC_NONE; i++) {
            dataSelection[i] = true;
        }
    }

    // Optimize TCP socket latency
    int sockfd = httpd_req_to_sockfd(req);
    if (sockfd >= 0) {
        int enable = 1;
        setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable));
    }

    const yyjson_alc *alc = yyjson_psram_alc();
    yyjson_mut_doc *doc = yyjson_mut_doc_new(alc);
    if (!doc) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    yyjson_mut_obj_add_uint(doc, root, "currentTimestamp", (uint64_t)(esp_timer_get_time() / 1000));

    yyjson_mut_val *labelArray = yyjson_mut_obj_add_arr(doc, root, "labels");
    int active_cols[SRC_NONE];
    int num_active = 0;
    for (int i = 0; i < SRC_NONE; i++) {
        if (dataSelection[i]) {
            active_cols[num_active++] = i;
            yyjson_mut_arr_add_str(doc, labelArray, STATS_LABELS[i]);
        }
    }
    yyjson_mut_arr_add_str(doc, labelArray, "timestamp");

    yyjson_mut_val *statsArray = yyjson_mut_obj_add_arr(doc, root, "statistics");

    struct StatsSerializeContext serialize_ctx = {
        .doc = doc,
        .statsArray = statsArray,
        .active_cols = active_cols,
        .num_active = num_active,
        .alc = alc,
        .json_str = NULL,
        .len = 0,
    };

    withStatisticsData(serialize_stats_cb, &serialize_ctx);

    if (!serialize_ctx.json_str) {
        yyjson_mut_doc_free(doc);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    esp_err_t res = httpd_resp_send(req, serialize_ctx.json_str, serialize_ctx.len);

    yyjson_alc_free(alc, serialize_ctx.json_str);
    yyjson_mut_doc_free(doc);
    return res;
}

static esp_err_t GET_scoreboard(httpd_req_t * req)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)httpd_get_global_user_ctx(req->handle);

    httpd_resp_set_type(req, "application/json");

    Scoreboard *scoreboard = &GLOBAL_STATE->SYSTEM_MODULE.scoreboard;
    cJSON * root = cJSON_CreateArray();

    if (xSemaphoreTake(scoreboard->mutex, portMAX_DELAY) == pdTRUE) {
        for (int i = 0; i < MAX_SCOREBOARD; i++) {
            const ScoreboardEntry *e = &scoreboard->entries[i];
            if (e->difficulty <= 0.0) {
                break;
            }
            cJSON *entry = cJSON_CreateObject();

            char nonce_str[9], version_bits_str[9];
            snprintf(nonce_str, sizeof(nonce_str), "%08X", (unsigned int)e->nonce);
            snprintf(version_bits_str, sizeof(version_bits_str), "%08X", (unsigned int)e->version_bits);

            cJSON_AddNumberToObject(entry, "difficulty", e->difficulty);
            cJSON_AddStringToObject(entry, "job_id", e->job_id);
            cJSON_AddStringToObject(entry, "extranonce2", e->extranonce2);
            cJSON_AddNumberToObject(entry, "ntime", e->ntime);
            cJSON_AddStringToObject(entry, "nonce", nonce_str);
            cJSON_AddStringToObject(entry, "version_bits", version_bits_str);

            cJSON_AddItemToArray(root, entry);
        }
        xSemaphoreGive(scoreboard->mutex);
    } else {
        ESP_LOGE(TAG, "Failed to take mutex for JSON conversion");
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to take mutex for JSON conversion");
        return ESP_OK;
    }

    esp_err_t res = HTTP_send_json(req, root, &api_common_prebuffer_len);

    cJSON_Delete(root);

    return res;
}

// HTTP Error (404) Handler - Redirects all requests to the root page
esp_err_t http_404_error_handler(httpd_req_t * req, httpd_err_code_t err)
{
    if (http_auth_validate(req) != ESP_OK) {
        return req->content_len > 0 ? ESP_FAIL : ESP_OK;
    }

    // Set status
    httpd_resp_set_status(req, "302 Temporary Redirect");
    // Redirect to the "/" root directory
    httpd_resp_set_hdr(req, "Location", "/");
    // iOS requires content in the response to detect a captive portal, simply redirecting is not sufficient.
    httpd_resp_send(req, "Redirect to the captive portal", HTTPD_RESP_USE_STRLEN);

    ESP_LOGI(TAG, "Redirecting to root");
    return ESP_OK;
}

esp_err_t start_rest_server(GlobalState * GLOBAL_STATE)
{
    static const api_route_t routes[] = {
        // CORS preflight
        { .uri = "/api/*",                         .method = HTTP_OPTIONS, .handler = handle_options_request,     .flags = ROUTE_FLAG_AUTH_PUBLIC },

        // Security & physical recovery
        { .uri = "/api/security/pin",              .method = HTTP_GET,     .handler = GET_security_pin,           .flags = ROUTE_FLAG_AUTH_RECOVERY },
        { .uri = "/api/security/pin",              .method = HTTP_POST,    .handler = POST_security_pin,          .flags = ROUTE_FLAG_AUTH_RECOVERY },
        { .uri = "/api/security/unlock",           .method = HTTP_POST,    .handler = POST_security_unlock,       .flags = ROUTE_FLAG_AUTH_RECOVERY },

        // System queries & telemetry
        { .uri = "/api/system/asic",               .method = HTTP_GET,     .handler = GET_system_asic },
        { .uri = "/api/system/firmware/checksum",  .method = HTTP_GET,     .handler = GET_system_firmware_checksum },
        { .uri = "/api/system/info",               .method = HTTP_GET,     .handler = GET_system_info },
        { .uri = "/api/system/logs",               .method = HTTP_GET,     .handler = GET_system_logs },
        { .uri = "/api/system/metrics",               .method = HTTP_GET,     .handler = GET_system_metrics },
        { .uri = "/api/system/scoreboard",         .method = HTTP_GET,     .handler = GET_scoreboard },
        { .uri = "/api/system/statistics",         .method = HTTP_GET,     .handler = GET_system_statistics },
        { .uri = "/api/system/wifi/scan",          .method = HTTP_GET,     .handler = GET_wifi_scan },

        // Settings & pools
        { .uri = "/api/system",                    .method = HTTP_PATCH,   .handler = PATCH_update_settings },
        { .uri = "/api/system/pools/*",            .method = HTTP_PUT,     .handler = PUT_system_pool },
        { .uri = "/api/system/pools/*",            .method = HTTP_DELETE,  .handler = DELETE_system_pool },

        // System actions & OTA updates
        { .uri = "/api/system/blockFound/dismiss", .method = HTTP_POST,    .handler = POST_dismiss_block_found },
        { .uri = "/api/system/boot",               .method = HTTP_POST,    .handler = POST_system_boot,           .flags = ROUTE_FLAG_REQUIRE_PHYSICAL_UNLOCK },
        { .uri = "/api/system/identify",           .method = HTTP_POST,    .handler = POST_identify },
        { .uri = "/api/system/OTA",                .method = HTTP_POST,    .handler = POST_OTA_update,            .flags = ROUTE_FLAG_REQUIRE_PHYSICAL_UNLOCK },
        { .uri = "/api/system/OTAWWW",             .method = HTTP_POST,    .handler = POST_WWW_update,            .flags = ROUTE_FLAG_REQUIRE_PHYSICAL_UNLOCK },
        { .uri = "/api/system/pause",              .method = HTTP_POST,    .handler = POST_mining_pause },
        { .uri = "/api/system/restart",            .method = HTTP_POST,    .handler = POST_restart },
        { .uri = "/api/system/resume",             .method = HTTP_POST,    .handler = POST_mining_resume },

        // Theme configuration
        { .uri = "/api/theme",                     .method = HTTP_GET,     .handler = theme_get_handler },
        { .uri = "/api/theme",                     .method = HTTP_POST,    .handler = theme_post_handler },

        // WebSockets
        { .uri = "/api/ws",                        .method = HTTP_GET,     .handler = websocket_handler, .is_websocket = true, .ws_pre_handshake_cb = websocket_pre_handshake, .ws_post_handshake_cb = websocket_post_handshake_logs },
        { .uri = "/api/ws/live",                   .method = HTTP_GET,     .handler = websocket_handler, .is_websocket = true, .ws_pre_handshake_cb = websocket_pre_handshake, .ws_post_handshake_cb = websocket_post_handshake_api },

        // Standalone recovery page
        { .uri = "/recovery",                      .method = HTTP_GET,     .handler = rest_recovery_handler },

        // Fallbacks / Catch-alls (must remain last)
        { .uri = "/api/*",                         .method = HTTP_ANY,     .handler = rest_api_common_handler },
        { .uri = "/*",                             .method = HTTP_GET,     .handler = web_ui_get_handler },
    };
    size_t num_routes = sizeof(routes) / sizeof(routes[0]);

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.task_priority = 4;
    config.global_user_ctx = GLOBAL_STATE;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.stack_size = 8192;
    config.max_open_sockets = 20;
    config.max_uri_handlers = num_routes + 4;
    config.close_fn = websocket_close_fn;
    config.lru_purge_enable = true;
    config.keep_alive_enable = true;

    ESP_LOGI(TAG, "Starting HTTP Server (routes: %zu, max_uri_handlers: %u)", num_routes, config.max_uri_handlers);
    
    httpd_handle_t server = NULL;

    REST_CHECK(httpd_start(&server, &config) == ESP_OK, "Start server failed", err_start);

    // Initialize the WebSocket registry with the valid server handle
    websocket_init(server);

    for (size_t i = 0; i < num_routes; i++) {
        httpd_uri_t entry = {
            .uri = routes[i].uri,
            .method = routes[i].method,
            .handler = routes[i].handler,
            .is_websocket = routes[i].is_websocket,
            .ws_pre_handshake_cb = routes[i].ws_pre_handshake_cb,
            .ws_post_handshake_cb = routes[i].ws_post_handshake_cb,
        };
        if (strncmp(entry.uri, "/api/", 5) == 0 && !entry.is_websocket) {
            entry.user_ctx = (void *)&routes[i];
            entry.handler = rest_api_wrapper;
        }
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &entry));
    }

    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, http_404_error_handler);

    // Start websocket log handler thread
    TaskHandle_t ws_log_task_handle = NULL;
    if (xTaskCreateWithCaps(websocket_log_task, "ws_log_task", 8192, NULL, 2, &ws_log_task_handle, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Error creating websocket log task");
    }
    websocket_set_log_task_handle(ws_log_task_handle);

    // Start websocket API live data handler thread
    if (xTaskCreateWithCaps(websocket_api_task, "ws_api_task", 8192, GLOBAL_STATE, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Error creating ws api task");
    }

    // Start the DNS server that will redirect all queries to the softAP IP
    dns_server_config_t dns_config = DNS_SERVER_CONFIG_SINGLE("*" /* all A queries */, "WIFI_AP_DEF" /* softAP netif ID */);
    start_dns_server(&dns_config);

    return ESP_OK;
err_start:
    return ESP_FAIL;
}


// --- BEGIN PROMETHEUS METRICS ENDPOINT ---

static void prometheus_write_metric(httpd_req_t *req, const char *name, const char *help, const char *type, const char *labels, double value, int is_info) {
    char buf[384];
    int n;
    // HELP line
    n = snprintf(buf, sizeof(buf), "# HELP %s %s\n", name, help);
    if (n > 0 && n < (int)sizeof(buf)) httpd_resp_send_chunk(req, buf, n);
    // TYPE line
    n = snprintf(buf, sizeof(buf), "# TYPE %s %s\n", name, type);
    if (n > 0 && n < (int)sizeof(buf)) httpd_resp_send_chunk(req, buf, n);
    // Metric line
    if (labels && labels[0]) {
        if (is_info) {
            n = snprintf(buf, sizeof(buf), "%s%s 1\n", name, labels);
        } else {
            n = snprintf(buf, sizeof(buf), "%s%s %.*g\n", name, labels, 10, value);
        }
    } else {
        n = snprintf(buf, sizeof(buf), "%s %.*g\n", name, 10, value);
    }
    if (n > 0 && n < (int)sizeof(buf)) httpd_resp_send_chunk(req, buf, n);
}

static esp_err_t GET_system_metrics(httpd_req_t *req) {
    ESP_LOGI(TAG, "GET_system_metrics handler called");
    char label_buf[512];
    httpd_resp_set_type(req, "text/plain; version=0.0.4; charset=utf-8");

    // --- SYSTEM INFO ---
    const SystemModule *sys = &GLOBAL_STATE->SYSTEM_MODULE;
    const PowerManagementModule *pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    const HashrateMonitorModule *hm = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    const DeviceConfig *cfg = &GLOBAL_STATE->DEVICE_CONFIG;

    // Build info metric with labels
    char safe_hostname[64] = {0};
    char safe_version[32] = {0};
    char safe_axeos[32] = {0};
    char safe_idf[32] = {0};
    char safe_device_model[32] = {0};
    char safe_asic_model[32] = {0};
    char safe_board[32];
    memset(safe_board, 0, sizeof(safe_board));

    char *hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    strncpy(safe_hostname, hostname ? hostname : "", sizeof(safe_hostname) - 1);
    strncpy(safe_version, sys->version ? sys->version : "", sizeof(safe_version) - 1);
    strncpy(safe_axeos, sys->axeOSVersion ? sys->axeOSVersion : "", sizeof(safe_axeos) - 1);
    strncpy(safe_idf, esp_get_idf_version(), sizeof(safe_idf) - 1);
    strncpy(safe_device_model, cfg->family.name ? cfg->family.name : "", sizeof(safe_device_model) - 1);
    strncpy(safe_asic_model, cfg->family.asic.name ? cfg->family.asic.name : "", sizeof(safe_asic_model) - 1);

    // Defensive: ensure board_version is always a valid null-terminated string
    if (cfg->board_version) {
        size_t j = 0;
        for (size_t i = 0; i < sizeof(safe_board) - 1 && cfg->board_version[i]; ++i) {
            char c = cfg->board_version[i];
            if (c < 32 || c > 126) break; // Truncate at first non-printable
            safe_board[j++] = c;
        }
        safe_board[j] = '\0';
    } else {
        safe_board[0] = '\0';
    }

    // Sanitize: replace non-printable or non-ASCII with '_'
    for (size_t i = 0; i < sizeof(safe_hostname); ++i) if (safe_hostname[i] && (safe_hostname[i] < 32 || safe_hostname[i] > 126)) safe_hostname[i] = '_';
    for (size_t i = 0; i < sizeof(safe_version); ++i) if (safe_version[i] && (safe_version[i] < 32 || safe_version[i] > 126)) safe_version[i] = '_';
    for (size_t i = 0; i < sizeof(safe_axeos); ++i) if (safe_axeos[i] && (safe_axeos[i] < 32 || safe_axeos[i] > 126)) safe_axeos[i] = '_';
    for (size_t i = 0; i < sizeof(safe_idf); ++i) if (safe_idf[i] && (safe_idf[i] < 32 || safe_idf[i] > 126)) safe_idf[i] = '_';
    for (size_t i = 0; i < sizeof(safe_device_model); ++i) if (safe_device_model[i] && (safe_device_model[i] < 32 || safe_device_model[i] > 126)) safe_device_model[i] = '_';
    for (size_t i = 0; i < sizeof(safe_asic_model); ++i) if (safe_asic_model[i] && (safe_asic_model[i] < 32 || safe_asic_model[i] > 126)) safe_asic_model[i] = '_';
    for (size_t i = 0; i < sizeof(safe_board); ++i) if (safe_board[i] && (safe_board[i] < 32 || safe_board[i] > 126)) safe_board[i] = '_';

    // Format label list with escaping
    const char *keys[] = {"hostname","firmware","axeos","idf","device_model","asic_model","board"};
    const char *values[] = {safe_hostname, safe_version, safe_axeos, safe_idf, safe_device_model, safe_asic_model, safe_board};
    prometheus_format_labels(label_buf, sizeof(label_buf), keys, values, 7);
    prometheus_write_metric(req, "espminer_build_info", "Build and device info", "gauge", label_buf, 1, 1);
    if (hostname) free(hostname);

    // --- UPTIME ---
    double uptime = (esp_timer_get_time() / 1000000.0);
    prometheus_write_metric(req, "espminer_uptime_seconds", "Device uptime in seconds", "gauge", NULL, uptime, 0);

    // --- HEAP ---
    prometheus_write_metric(req, "espminer_heap_free_bytes", "Free heap in bytes", "gauge", NULL, (double)esp_get_free_heap_size(), 0);
    prometheus_write_metric(req, "espminer_heap_min_free_bytes", "Minimum free heap in bytes", "gauge", NULL, (double)esp_get_minimum_free_heap_size(), 0);
    prometheus_write_metric(req, "espminer_heap_free_internal_bytes", "Free internal heap in bytes", "gauge", NULL, (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), 0);
    prometheus_write_metric(req, "espminer_heap_free_spiram_bytes", "Free SPIRAM heap in bytes", "gauge", NULL, (double)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), 0);

    // --- WIFI/NETWORK ---
    int8_t wifi_rssi = -90;
    get_wifi_current_rssi(&wifi_rssi);
    prometheus_write_metric(req, "espminer_wifi_rssi_dbm", "WiFi RSSI in dBm", "gauge", NULL, (double)wifi_rssi, 0);
    prometheus_write_metric(req, "espminer_wifi_connected", "WiFi connected state (1=connected)", "gauge", NULL, sys->is_connected ? 1 : 0, 0);
    prometheus_write_metric(req, "espminer_is_using_fallback_stratum", "Using fallback stratum (1=yes)", "gauge", NULL, sys->is_using_fallback ? 1 : 0, 0);
    prometheus_write_metric(req, "espminer_psram_available", "PSRAM available (1=yes)", "gauge", NULL, GLOBAL_STATE->psram_is_available ? 1 : 0, 0);

    // Info/label metrics for network
    // MAC address: format as in GET_system_info
    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    char formattedMac[18];
    snprintf(formattedMac, sizeof(formattedMac), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    // WiFi info labels (escaped)
    const char *wifi_keys[] = {"ssid","status","mac","ipv4","ipv6"};
    const char *wifi_values[] = {
        sys->ssid ? sys->ssid : "",
        sys->wifi_status,
        formattedMac,
        sys->ip_addr_str,
        sys->ipv6_addr_str
    };
    prometheus_format_labels(label_buf, sizeof(label_buf), wifi_keys, wifi_values, 5);
    prometheus_write_metric(req, "espminer_wifi_info", "WiFi info labels", "gauge", label_buf, 1, 1);

    // --- MINING/POOL ---
    prometheus_write_metric(req, "espminer_hashrate_hashes_per_second", "Current hashrate", "gauge", NULL, (double)sys->current_hashrate, 0);
    prometheus_write_metric(req, "espminer_hashrate_1m", "Hashrate 1m avg", "gauge", NULL, (double)sys->hashrate_1m, 0);
    prometheus_write_metric(req, "espminer_hashrate_10m", "Hashrate 10m avg", "gauge", NULL, (double)sys->hashrate_10m, 0);
    prometheus_write_metric(req, "espminer_hashrate_1h", "Hashrate 1h avg", "gauge", NULL, (double)sys->hashrate_1h, 0);
    prometheus_write_metric(req, "espminer_error_percentage", "Hash error percentage", "gauge", NULL, (double)sys->error_percentage, 0);
    prometheus_write_metric(req, "espminer_shares_accepted_total", "Accepted shares", "counter", NULL, (double)sys->shares_accepted, 0);
    prometheus_write_metric(req, "espminer_shares_rejected_total", "Rejected shares", "counter", NULL, (double)sys->shares_rejected, 0);
    prometheus_write_metric(req, "espminer_jobs_received_total", "Jobs received", "counter", NULL, (double)sys->work_received, 0);
    prometheus_write_metric(req, "espminer_best_share", "Best share difficulty", "gauge", NULL, (double)sys->best_nonce_diff, 0);
    prometheus_write_metric(req, "espminer_best_session_share", "Best session share difficulty", "gauge", NULL, (double)sys->best_session_nonce_diff, 0);
    prometheus_write_metric(req, "espminer_block_found_total", "Blocks found", "counter", NULL, (double)sys->block_found, 0);
    prometheus_write_metric(req, "espminer_block_height", "Current block height", "gauge", NULL, (double)GLOBAL_STATE->block_height, 0);
    prometheus_write_metric(req, "espminer_network_difficulty", "Network difficulty", "gauge", NULL, (double)GLOBAL_STATE->network_nonce_diff, 0);
    prometheus_write_metric(req, "espminer_pool_difficulty", "Pool difficulty", "gauge", NULL, (double)GLOBAL_STATE->pool_difficulty, 0);
    prometheus_write_metric(req, "espminer_pool_connected", "Pool connected state (1=connected)", "gauge", NULL, sys->is_connected ? 1 : 0, 0);
    prometheus_write_metric(req, "espminer_mining_enabled", "Mining enabled state (1=enabled)", "gauge", NULL, sys->mining_paused ? 0 : 1, 0);

    // Mining paused state
    prometheus_write_metric(req, "espminer_mining_paused", "Mining paused (1=paused)", "gauge", NULL, sys->mining_paused ? 1 : 0, 0);

    // Shares rejected by reason
    for (int i = 0; i < sys->rejected_reason_stats_count; i++) {
        const char *rej_keys[] = {"reason"};
        const char *rej_values[] = {sys->rejected_reason_stats[i].message};
        prometheus_format_labels(label_buf, sizeof(label_buf), rej_keys, rej_values, 1);
        prometheus_write_metric(req, "espminer_shares_rejected_reasons", "Rejected shares by reason", "counter", label_buf, (double)sys->rejected_reason_stats[i].count, 0);
    }

    // --- POWER/FAN/HARDWARE ---
    prometheus_write_metric(req, "espminer_fan_rpm", "Fan RPM", "gauge", NULL, (double)pm->fan_rpm, 0);
    prometheus_write_metric(req, "espminer_fan2_rpm", "Fan2 RPM", "gauge", NULL, (double)pm->fan2_rpm, 0);
    prometheus_write_metric(req, "espminer_fan_speed_percent", "Fan speed percent", "gauge", NULL, (double)pm->fan_perc, 0);
    prometheus_write_metric(req, "espminer_manual_fan_speed_percent", "Manual fan speed percent", "gauge", NULL, (double)nvs_config_get_u16(NVS_CONFIG_MANUAL_FAN_SPEED), 0);
    prometheus_write_metric(req, "espminer_chip_temp_celsius", "Average chip temperature (C)", "gauge", NULL, (double)pm->chip_temp_avg, 0);
    prometheus_write_metric(req, "espminer_chip_temp2_celsius", "Second chip temperature (C)", "gauge", NULL, (double)pm->chip_temp2_avg, 0);
    prometheus_write_metric(req, "espminer_vr_temp_celsius", "VRM temperature (C)", "gauge", NULL, (double)pm->vr_temp, 0);
    prometheus_write_metric(req, "espminer_voltage_volts", "Voltage (V)", "gauge", NULL, (double)pm->voltage, 0);
    prometheus_write_metric(req, "espminer_core_voltage_mv", "ASIC core voltage (configured, mV)", "gauge", NULL, (double)nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE), 0);
    prometheus_write_metric(req, "espminer_core_voltage_actual_mv", "ASIC core voltage (measured, mV)", "gauge", NULL, (double)pm->core_voltage, 0);
    prometheus_write_metric(req, "espminer_frequency_hz", "Frequency (Hz)", "gauge", NULL, (double)pm->actual_frequency, 0);
    prometheus_write_metric(req, "espminer_expected_hashrate", "Expected hashrate (MH/s)", "gauge", NULL, (double)pm->expected_hashrate, 0);
    prometheus_write_metric(req, "espminer_power_watts", "Power (W)", "gauge", NULL, (double)pm->power, 0);
    prometheus_write_metric(req, "espminer_current_amps", "Current (A)", "gauge", NULL, (double)pm->current, 0);

    // --- SYSTEM/DEVICE ---
    prometheus_write_metric(req, "espminer_cpu_usage_percent", "CPU usage percent", "gauge", NULL, (double)sys->cpu_usage, 0);
    prometheus_write_metric(req, "espminer_display_timeout_seconds", "Display timeout (s)", "gauge", NULL, (double)nvs_config_get_i32(NVS_CONFIG_DISPLAY_TIMEOUT), 0);
    prometheus_write_metric(req, "espminer_stats_frequency_seconds", "Stats frequency (s)", "gauge", NULL, (double)nvs_config_get_u16(NVS_CONFIG_STATISTICS_FREQUENCY), 0);

    // Info/label metrics for reset reason, running partition
    const char *reset_keys[] = {"reason"};
    const char *reset_values[] = {prometheus_reset_reason_string(esp_reset_reason())};
    prometheus_format_labels(label_buf, sizeof(label_buf), reset_keys, reset_values, 1);
    prometheus_write_metric(req, "espminer_reset_reason_info", "Reset reason info", "gauge", label_buf, 1, 1);
    const char *part_keys[] = {"partition"};
    const char *part_values[] = {esp_ota_get_running_partition()->label};
    prometheus_format_labels(label_buf, sizeof(label_buf), part_keys, part_values, 1);
    prometheus_write_metric(req, "espminer_running_partition_info", "Running partition info", "gauge", label_buf, 1, 1);

    // --- BLOCK/COINBASE ---
    prometheus_write_metric(req, "espminer_coinbase_value_total_satoshis", "Coinbase value total (satoshis)", "gauge", NULL, (double)GLOBAL_STATE->coinbase_value_total_satoshis, 0);
    prometheus_write_metric(req, "espminer_coinbase_value_user_satoshis", "Coinbase value user (satoshis)", "gauge", NULL, (double)GLOBAL_STATE->coinbase_value_user_satoshis, 0);
    // Coinbase outputs as label metrics
    for (int i = 0; i < GLOBAL_STATE->coinbase_output_count; i++) {
        const char *cb_keys[] = {"address"};
        const char *cb_values[] = {GLOBAL_STATE->coinbase_outputs[i].address};
        prometheus_format_labels(label_buf, sizeof(label_buf), cb_keys, cb_values, 1);
        prometheus_write_metric(req, "espminer_coinbase_outputs", "Coinbase output value (satoshis)", "gauge", label_buf, (double)GLOBAL_STATE->coinbase_outputs[i].value_satoshis, 0);
    }

    // --- PER-ASIC AND DOMAIN METRICS ---
    if (hm && hm->is_initialized) {
        int asic_count = cfg->family.asic_count;
        int hash_domains = cfg->family.asic.hash_domains;
        for (int asic_nr = 0; asic_nr < asic_count; asic_nr++) {
            char asic_str[16];
            snprintf(asic_str, sizeof(asic_str), "%d", asic_nr);
            const char *asic_keys[] = {"asic"};
            const char *asic_values[] = {asic_str};
            prometheus_format_labels(label_buf, sizeof(label_buf), asic_keys, asic_values, 1);
            prometheus_write_metric(req, "espminer_asic_hashrate", "ASIC hashrate (GH/s)", "gauge", label_buf, (double)hm->total_measurement[asic_nr].hashrate, 0);
            prometheus_write_metric(req, "espminer_asic_error_count", "ASIC error count", "gauge", label_buf, (double)hm->error_measurement[asic_nr].value, 0);
            // Per-domain hashrate
            for (int domain_nr = 0; domain_nr < hash_domains; domain_nr++) {
                char domain_str[16];
                snprintf(domain_str, sizeof(domain_str), "%d", domain_nr);
                const char *ad_keys[] = {"asic","domain"};
                const char *ad_values[] = {asic_str, domain_str};
                prometheus_format_labels(label_buf, sizeof(label_buf), ad_keys, ad_values, 2);
                prometheus_write_metric(req, "espminer_asic_domain_hashrate", "ASIC domain hashrate (GH/s)", "gauge", label_buf, (double)hm->domain_measurements[asic_nr][domain_nr].hashrate, 0);
            }
        }
    }

    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}
// --- END PROMETHEUS METRICS ENDPOINT ---
