#ifndef HTTP_SERVER_H_
#define HTTP_SERVER_H_

#include <esp_http_server.h>

#include "cJSON.h"

#define MAX_REST_PAYLOAD_SIZE (16384)

typedef struct GlobalState GlobalState;

esp_err_t is_network_allowed(httpd_req_t * req);
bool is_local_network_host(const char * host);
esp_err_t set_cors_headers(httpd_req_t * req);
esp_err_t start_rest_server(GlobalState * GLOBAL_STATE);
esp_err_t HTTP_send_json(httpd_req_t * req, const cJSON * item, int * prebuffer_len);
esp_err_t HTTP_send_json_error(httpd_req_t * req, const char * status, const char * message);

#endif /* HTTP_SERVER_H_ */
