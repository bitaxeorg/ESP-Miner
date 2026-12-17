#ifndef STRATUM_SOCKET_H_
#define STRATUM_SOCKET_H_

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_transport.h"
#include "stratum_api.h"
#include <lwip/sockets.h>
#include <lwip/netdb.h>

#define TRANSPORT_TIMEOUT_MS 5000

// Resolved pool address, including the textual host_ip (with IPv6 zone id when
// applicable) used for connecting and logging.
typedef struct {
    struct sockaddr_storage dest_addr;  // IPv4 or IPv6 address (with scope_id for IPv6)
    socklen_t addrlen;
    int addr_family;
    int ip_protocol;
    char host_ip[INET6_ADDRSTRLEN + 16];  // IPv6 address + zone identifier (e.g., "fe80::1%wlan0")
} stratum_connection_info_t;

esp_err_t stratum_socket_resolve(const char *hostname, uint16_t port, int addr_family, stratum_connection_info_t *conn_info);
// Resolve a pool address for a new session. A hostname resolves to IPv6 when
// try_ipv6 is set, it has an AAAA record and the device has a source address
// that can reach it, otherwise to IPv4 (or IPv6 if the host has no A record).
// IP literals resolve as given. ipv6_preferred reports whether IPv6 was chosen
// over IPv4 for a hostname, so the caller knows an IPv4 retry is possible.
esp_err_t stratum_socket_resolve_preferred(const char *hostname, uint16_t port, bool try_ipv6,
                                          stratum_connection_info_t *conn_info, bool *ipv6_preferred);
// Returns hostname wrapped in brackets when it is a bare IPv6 literal, using
// buf as storage. Anything else is returned unchanged.
const char *stratum_socket_format_host(const char *hostname, char *buf, size_t buf_len);
// Returns connection status such as "IPv4", "IPv6 (TLS)", or "IPv6 (TLS Cert)".
const char *stratum_socket_format_connection_info(int addr_family, tls_mode tls);

// Initialize a transport, configure TLS SNI/CN (stripping IPv6 brackets),
// connect asynchronously, and apply standard socket options. Returns ESP_OK,
// ESP_ERR_INVALID_STATE if should_shutdown_fn triggered, ESP_FAIL on connect
// error/timeout, or ESP_ERR_INVALID_ARG / ESP_ERR_NO_MEM on setup failure.
esp_err_t stratum_socket_open(const char *hostname,
                              uint16_t port,
                              const stratum_connection_info_t *addr,
                              tls_mode tls,
                              const char *cert,
                              int timeout_ms,
                              bool (*should_shutdown_fn)(void),
                              esp_transport_handle_t *out_transport);

// Shut down the underlying socket for an active transport (safe on NULL).
void stratum_socket_abort(esp_transport_handle_t transport);

// Close and destroy a transport handle and clear the pointer (safe on NULL).
void stratum_socket_close(esp_transport_handle_t *transport);

// Write the whole buffer, looping over partial writes. Shared by the SV1 and
// SV2 send paths. Returns len on success, -1 on error or if the peer stopped
// accepting data.
int stratum_socket_send_all(esp_transport_handle_t transport, const void *buf, int len);

#endif /* STRATUM_SOCKET_H_ */
