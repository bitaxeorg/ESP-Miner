#include "stratum_socket.h"

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
#include "esp_crt_bundle.h"
#include "lwip/dns.h"
#include "lwip/ip_addr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "stratum_socket";

typedef struct {
    ip_addr_t ip;
    volatile int status; // 0 = pending, 1 = success, -1 = failed, 2 = abandoned
} dns_resolve_ctx_t;

static void dns_found_cb(const char *name, const ip_addr_t *ipaddr, void *callback_arg)
{
    dns_resolve_ctx_t *ctx = (dns_resolve_ctx_t *)callback_arg;
    if (!ctx) return;

    if (ctx->status == 2) {
        // Context abandoned due to timeout, clean up memory
        free(ctx);
        return;
    }

    if (ipaddr) {
        ctx->ip = *ipaddr;
        ctx->status = 1;
    } else {
        ctx->status = -1;
    }
}

// Not static so the unit test can reach it; not part of the public header.
const char *stratum_socket_strip_brackets(const char *hostname, char *buf, size_t buf_len)
{
    size_t len = strlen(hostname);
    if (len < 3 || hostname[0] != '[' || hostname[len - 1] != ']' || len - 2 >= buf_len) {
        return hostname;
    }
    memcpy(buf, hostname + 1, len - 2);
    buf[len - 2] = '\0';
    return buf;
}

const char *stratum_socket_format_host(const char *hostname, char *buf, size_t buf_len)
{
    if (!hostname || !strchr(hostname, ':') || hostname[0] == '[') {
        return hostname;
    }
    int n = snprintf(buf, buf_len, "[%s]", hostname);
    if (n < 0 || (size_t)n >= buf_len) {
        return hostname;
    }
    return buf;
}

const char *stratum_socket_format_connection_info(int addr_family, tls_mode tls)
{
    bool v6 = (addr_family == AF_INET6);
    if (tls == BUNDLED_CRT) return v6 ? "IPv6 (TLS)" : "IPv4 (TLS)";
    if (tls == CUSTOM_CRT) return v6 ? "IPv6 (TLS Cert)" : "IPv4 (TLS Cert)";
    return v6 ? "IPv6" : "IPv4";
}

static bool is_ip_literal(const char *hostname)
{
    if (hostname == NULL) {
        return false;
    }
    char buf[INET6_ADDRSTRLEN + 16];
    ip_addr_t addr;
    return ipaddr_aton(stratum_socket_strip_brackets(hostname, buf, sizeof(buf)), &addr) != 0;
}

// A unique local source only reaches unique local destinations, the same rule
// RFC 6724 address selection applies, so a ULA-only LAN keeps using IPv4 for
// pools on the Internet.
// Not static so the unit test can reach it; not part of the public header.
bool stratum_socket_ipv6_source_for(const struct in6_addr *dest, bool has_global, bool has_unique_local)
{
    if ((dest->s6_addr[0] & 0xfe) == 0xfc) {
        return has_unique_local;
    }
    return has_global;
}

static void ipv6_sources(bool *has_global, bool *has_unique_local)
{
    *has_global = false;
    *has_unique_local = false;
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!netif) {
        return;
    }

    esp_ip6_addr_t addrs[LWIP_IPV6_NUM_ADDRESSES];
    int count = esp_netif_get_all_preferred_ip6(netif, addrs);
    for (int i = 0; i < count; i++) {
        esp_ip6_addr_type_t type = esp_netif_ip6_get_addr_type(&addrs[i]);
        *has_global |= (type == ESP_IP6_ADDR_IS_GLOBAL);
        *has_unique_local |= (type == ESP_IP6_ADDR_IS_UNIQUE_LOCAL);
    }
}

esp_err_t stratum_socket_resolve(const char *hostname, uint16_t port, int addr_family, stratum_connection_info_t *conn_info)
{
    // Input validation
    if (hostname == NULL || conn_info == NULL || port == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    char literal[INET6_ADDRSTRLEN + 16];
    hostname = stratum_socket_strip_brackets(hostname, literal, sizeof(literal));

    u8_t dns_addrtype = LWIP_DNS_ADDRTYPE_DEFAULT;
    if (addr_family == AF_INET6) {
        dns_addrtype = LWIP_DNS_ADDRTYPE_IPV6;
    } else if (addr_family == AF_INET) {
        dns_addrtype = LWIP_DNS_ADDRTYPE_IPV4;
    }

    ESP_LOGD(TAG, "Resolving address for %s:%u", hostname, port);

    dns_resolve_ctx_t *ctx = calloc(1, sizeof(dns_resolve_ctx_t));
    if (!ctx) {
        return ESP_ERR_NO_MEM;
    }

    err_t dns_err = dns_gethostbyname_addrtype(hostname, &ctx->ip, dns_found_cb, ctx, dns_addrtype);

    if (dns_err == ERR_OK) {
        ctx->status = 1;
    } else if (dns_err == ERR_INPROGRESS) {
        int elapsed_ms = 0;
        while (ctx->status == 0 && elapsed_ms < 10000) {
            vTaskDelay(pdMS_TO_TICKS(50));
            elapsed_ms += 50;
        }
    }

    if (ctx->status != 1) {
        if (dns_err == ERR_INPROGRESS && ctx->status == 0) {
            ctx->status = 2; // Mark abandoned for callback cleanup
            ESP_LOGE(TAG, "DNS resolution timed out for %s", hostname);
            return ESP_ERR_TIMEOUT;
        }

        free(ctx);
        if (addr_family == AF_INET6) {
            ESP_LOGD(TAG, "No IPv6 address for %s", hostname);
        } else {
            ESP_LOGE(TAG, "DNS resolution failed for %s (err %d)", hostname, (int)dns_err);
        }
        return ESP_ERR_NOT_FOUND;
    }

    ip_addr_t resolved_ip = ctx->ip;
    free(ctx);

    // Initialize connection info from resolved_ip
    memset(conn_info, 0, sizeof(*conn_info));
    if (IP_IS_V4(&resolved_ip)) {
        struct sockaddr_in *addr4 = (struct sockaddr_in *)&conn_info->dest_addr;
        addr4->sin_family = AF_INET;
        addr4->sin_port = htons(port);
        addr4->sin_addr.s_addr = ip_2_ip4(&resolved_ip)->addr;
        conn_info->addrlen = sizeof(struct sockaddr_in);
        conn_info->addr_family = AF_INET;
        conn_info->ip_protocol = IPPROTO_IP;
        if (inet_ntop(AF_INET, &addr4->sin_addr, conn_info->host_ip, sizeof(conn_info->host_ip)) == NULL) {
            snprintf(conn_info->host_ip, sizeof(conn_info->host_ip), "[invalid IPv4 addr]");
        }
    } else {
        struct sockaddr_in6 *addr6 = (struct sockaddr_in6 *)&conn_info->dest_addr;
        addr6->sin6_family = AF_INET6;
        addr6->sin6_port = htons(port);
        memcpy(&addr6->sin6_addr, ip_2_ip6(&resolved_ip)->addr, sizeof(addr6->sin6_addr));
        conn_info->addrlen = sizeof(struct sockaddr_in6);
        conn_info->addr_family = AF_INET6;
        conn_info->ip_protocol = IPPROTO_IPV6;

        // Handle IPv6 link-local scope ID if needed
        if (IN6_IS_ADDR_LINKLOCAL(&addr6->sin6_addr)) {
            if (addr6->sin6_scope_id == 0) {
                ESP_LOGW(TAG, "Link-local IPv6 address without scope ID - attempting to set from WiFi STA interface");

                esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
                if (netif) {
                    int index = esp_netif_get_netif_impl_index(netif);
                    if (index >= 0) {
                        addr6->sin6_scope_id = (uint32_t)index;
                        ESP_LOGI(TAG, "Set IPv6 scope_id to interface index: %lu", (unsigned long)addr6->sin6_scope_id);
                    } else {
                        ESP_LOGW(TAG, "Failed to get valid interface index for WIFI_STA_DEF");
                    }
                } else {
                    ESP_LOGW(TAG, "Could not get netif handle for WIFI_STA_DEF");
                }
            } else {
                ESP_LOGI(TAG, "Link-local IPv6 address with existing scope_id: %lu", (unsigned long)addr6->sin6_scope_id);
            }
        }

        if (inet_ntop(AF_INET6, &addr6->sin6_addr, conn_info->host_ip, sizeof(conn_info->host_ip)) == NULL) {
            snprintf(conn_info->host_ip, sizeof(conn_info->host_ip), "[invalid IPv6 addr]");
        } else if (IN6_IS_ADDR_LINKLOCAL(&addr6->sin6_addr) && addr6->sin6_scope_id != 0) {
            char zone[16];
            snprintf(zone, sizeof(zone), "%%%" PRIu32, addr6->sin6_scope_id);
            strncat(conn_info->host_ip, zone, sizeof(conn_info->host_ip) - strlen(conn_info->host_ip) - 1);
            conn_info->host_ip[sizeof(conn_info->host_ip) - 1] = '\0';
        }
    }

    ESP_LOGI(TAG, "Resolved %s:%u → %s", hostname, port, conn_info->host_ip);
    return ESP_OK;
}

esp_err_t stratum_socket_resolve_preferred(const char *hostname, uint16_t port, bool try_ipv6,
                                          stratum_connection_info_t *conn_info, bool *ipv6_preferred)
{
    *ipv6_preferred = false;
    if (is_ip_literal(hostname)) {
        return stratum_socket_resolve(hostname, port, AF_UNSPEC, conn_info);
    }

    bool has_global, has_unique_local;
    ipv6_sources(&has_global, &has_unique_local);
    if (try_ipv6 && (has_global || has_unique_local) &&
        stratum_socket_resolve(hostname, port, AF_INET6, conn_info) == ESP_OK) {
        const struct sockaddr_in6 *addr6 = (const struct sockaddr_in6 *)&conn_info->dest_addr;
        if (stratum_socket_ipv6_source_for(&addr6->sin6_addr, has_global, has_unique_local)) {
            *ipv6_preferred = true;
            return ESP_OK;
        }
    }

    // Ask for IPv4 explicitly. The default lookup returns a cached AAAA record
    // when no A record is cached.
    esp_err_t err = stratum_socket_resolve(hostname, port, AF_INET, conn_info);
    if (err == ESP_ERR_NOT_FOUND) {
        err = stratum_socket_resolve(hostname, port, AF_UNSPEC, conn_info);
    }
    return err;
}

static void stratum_socket_set_options(esp_transport_handle_t transport)
{
    int sock = esp_transport_get_socket(transport);
    if (sock < 0) {
        ESP_LOGE(TAG, "Failed to get socket from transport");
        return;
    }

    // Send and receive timeouts
    struct timeval snd_timeout = { .tv_sec = 5, .tv_usec = 0 };
    struct timeval rcv_timeout = { .tv_sec = 60 * 3, .tv_usec = 0 };
    if (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &snd_timeout, sizeof(snd_timeout)) < 0) {
        ESP_LOGE(TAG, "Failed to set SO_SNDTIMEO");
    }
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcv_timeout, sizeof(rcv_timeout)) < 0) {
        ESP_LOGE(TAG, "Failed to set SO_RCVTIMEO");
    }

    // Disable Nagle's algorithm so share submits are sent immediately. Stratum
    // frames can be written in more than one segment; with Nagle on, later
    // segments are held until earlier ones are ACKed, which collides with the
    // pool's delayed-ACK and adds latency per submit.
    int nodelay = 1;
    if (setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_NODELAY");
    }

    // Mark Stratum traffic with DSCP EF (Expedited Forwarding, 0xB8) so Wi-Fi
    // WMM classifies frames into a high-priority hardware TX queue ahead of
    // best-effort HTTP/WebSocket traffic.
    int tos = 0xB8;
    if (setsockopt(sock, IPPROTO_IP, IP_TOS, &tos, sizeof(tos)) < 0) {
        ESP_LOGE(TAG, "Failed to set IP_TOS");
    }

    // Keepalive
    int keepalive = 1;
    if (setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive)) < 0) {
        ESP_LOGE(TAG, "Failed to set SO_KEEPALIVE");
    }
    int keepidle = 60;  // seconds before sending keepalive probes
    int keepintvl = 10; // seconds between keepalive probes
    int keepcnt = 3;    // number of keepalive probes before dropping
    if (setsockopt(sock, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_KEEPIDLE");
    }
    if (setsockopt(sock, IPPROTO_TCP, TCP_KEEPINTVL, &keepintvl, sizeof(keepintvl)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_KEEPINTVL");
    }
    if (setsockopt(sock, IPPROTO_TCP, TCP_KEEPCNT, &keepcnt, sizeof(keepcnt)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_KEEPCNT");
    }
}

static esp_err_t stratum_socket_connect_async(esp_transport_handle_t transport,
                                      const char *host_ip,
                                      uint16_t port,
                                      int timeout_ms,
                                      bool (*should_shutdown_fn)(void))
{
    if (!transport || !host_ip) {
        return ESP_ERR_INVALID_ARG;
    }

    if (should_shutdown_fn && should_shutdown_fn()) {
        return ESP_ERR_INVALID_STATE;
    }

    // esp-tls only re-arms its select() sets once, so a TLS connect that is still
    // pending after timeout_ms keeps returning 0 forever. Enforce the deadline here.
    TickType_t start = xTaskGetTickCount();
    int connect_ret;
    while ((connect_ret = esp_transport_connect_async(transport, host_ip, port, timeout_ms)) == 0) {
        if (should_shutdown_fn && should_shutdown_fn()) {
            return ESP_ERR_INVALID_STATE;
        }
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms)) {
            ESP_LOGW(TAG, "Connect to %s:%u timed out after %d ms", host_ip, port, timeout_ms);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (connect_ret == 1) {
        return ESP_OK;
    }

    return ESP_FAIL;
}

int stratum_socket_send_all(esp_transport_handle_t transport, const void *buf, int len)
{
    const char *p = buf;
    int sent = 0;
    while (sent < len) {
        int ret = esp_transport_write(transport, p + sent, len - sent, TRANSPORT_TIMEOUT_MS);
        if (ret <= 0) {
            ESP_LOGW(TAG, "send failed: ret=%d (sent %d/%d)", ret, sent, len);
            return -1;
        }
        sent += ret;
    }
    return len;
}

esp_err_t stratum_socket_open(const char *hostname,
                              uint16_t port,
                              const stratum_connection_info_t *addr,
                              tls_mode tls,
                              const char *cert,
                              int timeout_ms,
                              bool (*should_shutdown_fn)(void),
                              esp_transport_handle_t *out_transport)
{
    if (!hostname || !addr || !out_transport || port == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_transport = NULL;

    if (tls == CUSTOM_CRT && (!cert || cert[0] == '\0')) {
        ESP_LOGE(TAG, "Error: no TLS certificate");
        return ESP_ERR_INVALID_ARG;
    }
    if (tls != DISABLED && tls != BUNDLED_CRT && tls != CUSTOM_CRT) {
        ESP_LOGE(TAG, "Invalid TLS mode");
        return ESP_ERR_INVALID_ARG;
    }

    esp_transport_handle_t transport = (tls == DISABLED) ? esp_transport_tcp_init() : esp_transport_ssl_init();
    if (!transport) {
        ESP_LOGE(TAG, "Failed to initialize %s transport", (tls == DISABLED) ? "TCP" : "SSL");
        return ESP_ERR_NO_MEM;
    }

    char tls_host[INET6_ADDRSTRLEN + 16];
    if (tls == BUNDLED_CRT) {
        esp_transport_ssl_crt_bundle_attach(transport, esp_crt_bundle_attach);
    } else if (tls == CUSTOM_CRT) {
        esp_transport_ssl_set_cert_data(transport, cert, strlen(cert));
    }
    if (tls != DISABLED) {
        esp_transport_ssl_set_common_name(transport, stratum_socket_strip_brackets(hostname, tls_host, sizeof(tls_host)));
    }

    esp_err_t ret = stratum_socket_connect_async(transport, addr->host_ip, port, timeout_ms, should_shutdown_fn);
    if (ret != ESP_OK) {
        stratum_socket_close(&transport);
        return (ret == ESP_ERR_INVALID_STATE) ? ESP_ERR_INVALID_STATE : ESP_FAIL;
    }

    stratum_socket_set_options(transport);
    *out_transport = transport;
    return ESP_OK;
}

void stratum_socket_abort(esp_transport_handle_t transport)
{
    if (!transport) {
        return;
    }
    int sock = esp_transport_get_socket(transport);
    if (sock >= 0) {
        shutdown(sock, SHUT_RDWR);
    }
}

void stratum_socket_close(esp_transport_handle_t *transport)
{
    if (!transport || !*transport) {
        return;
    }
    esp_transport_close(*transport);
    esp_transport_destroy(*transport);
    *transport = NULL;
}
