#ifndef STRATUM_SOCKET_H_
#define STRATUM_SOCKET_H_

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_transport.h"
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
// Returns hostname without the brackets of an "[IPv6 literal]", using buf as
// storage. Anything else is returned unchanged.
const char *stratum_socket_strip_brackets(const char *hostname, char *buf, size_t buf_len);

// Apply the common pool-socket options (timeouts, TCP_NODELAY, keepalive) used
// by both the SV1 and SV2 stratum tasks.
void stratum_socket_set_options(esp_transport_handle_t transport);

// Establishes an asynchronous TCP connection with a shutdown check callback.
// Returns ESP_OK on success, ESP_ERR_INVALID_STATE if should_shutdown_fn returns true,
// or ESP_FAIL on connection error.
esp_err_t stratum_socket_connect_async(esp_transport_handle_t transport,
                                      const char *host_ip,
                                      uint16_t port,
                                      int timeout_ms,
                                      bool (*should_shutdown_fn)(void));

// Write the whole buffer, looping over partial writes. Shared by the SV1 and
// SV2 send paths. Returns len on success, -1 on error or if the peer stopped
// accepting data.
int stratum_socket_send_all(esp_transport_handle_t transport, const void *buf, int len);

#endif /* STRATUM_SOCKET_H_ */
