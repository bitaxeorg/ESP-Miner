#include "esp_transport.h"
#include <errno.h>
#include <string.h>

int esp_transport_read(esp_transport_handle_t t, char *buffer, int len, int timeout_ms)
{
    (void)timeout_ms;
    if (!t || !buffer || len <= 0) {
        return -1;
    }
    fuzz_transport_ctx_t *ctx = (fuzz_transport_ctx_t *)(void *)t;
    if (ctx->offset >= ctx->len) {
        return ERR_TCP_TRANSPORT_CONNECTION_CLOSED_BY_FIN; // EOF
    }
    size_t avail = ctx->len - ctx->offset;
    size_t n = (size_t)len;
    if (ctx->max_chunk > 0 && n > ctx->max_chunk) {
        n = ctx->max_chunk;
    }
    if (n > avail) {
        n = avail;
    }
    memcpy(buffer, ctx->data + ctx->offset, n);
    ctx->offset += n;
    return (int)n;
}

int esp_transport_write(esp_transport_handle_t t, const char *buffer, int len, int timeout_ms)
{
    (void)t;
    (void)buffer;
    (void)timeout_ms;
    return len;
}

int esp_transport_poll_read(esp_transport_handle_t t, int timeout_ms)
{
    (void)timeout_ms;
    if (!t) {
        return -1;
    }
    fuzz_transport_ctx_t *ctx = (fuzz_transport_ctx_t *)(void *)t;
    return (ctx->offset < ctx->len) ? 1 : 0;
}

int esp_transport_get_errno(esp_transport_handle_t t)
{
    (void)t;
    return 0;
}

int esp_transport_destroy(esp_transport_handle_t t)
{
    (void)t;
    return 0;
}

// Helper declared in stratum_socket.h
int stratum_transport_read(esp_transport_handle_t t, void *buf, size_t len, int timeout_ms)
{
    return esp_transport_read(t, (char *)buf, (int)len, timeout_ms);
}

int stratum_transport_write(esp_transport_handle_t t, const void *buf, size_t len, int timeout_ms)
{
    return esp_transport_write(t, (const char *)buf, (int)len, timeout_ms);
}

int stratum_socket_send_all(esp_transport_handle_t transport, const void *buf, int len)
{
    (void)transport;
    (void)buf;
    return len;
}
