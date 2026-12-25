#ifndef ESP_TRANSPORT_SSL_H_STUB
#define ESP_TRANSPORT_SSL_H_STUB

#include "esp_transport.h"
#include "esp_err.h"

static inline esp_transport_handle_t esp_transport_ssl_init(void) { return NULL; }
static inline void esp_transport_ssl_set_cert_data(esp_transport_handle_t t, const char *data, int len) { (void)t; (void)data; (void)len; }
static inline void esp_transport_ssl_crt_bundle_attach(esp_transport_handle_t t, esp_err_t (*crt_bundle_attach)(void *conf)) { (void)t; (void)crt_bundle_attach; }
static inline void esp_transport_ssl_skip_common_name_check(esp_transport_handle_t t) { (void)t; }

#endif
