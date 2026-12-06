#ifndef ESP_TRANSPORT_H_STUB
#define ESP_TRANSPORT_H_STUB

#include <stddef.h>
#include <stdint.h>

typedef struct esp_transport_item_t *esp_transport_handle_t;

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t offset;
    size_t max_chunk;
} fuzz_transport_ctx_t;

#define ERR_TCP_TRANSPORT_NO_MEM                    (-1)
#define ERR_TCP_TRANSPORT_CONNECTION_FAILED         (-2)
#define ERR_TCP_TRANSPORT_CONNECTION_CLOSED_BY_FIN  (-3)
#define ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT        (0)

int esp_transport_read(esp_transport_handle_t t, char *buffer, int len, int timeout_ms);
int esp_transport_write(esp_transport_handle_t t, const char *buffer, int len, int timeout_ms);
int esp_transport_poll_read(esp_transport_handle_t t, int timeout_ms);
int esp_transport_get_errno(esp_transport_handle_t t);
int esp_transport_destroy(esp_transport_handle_t t);

#endif
