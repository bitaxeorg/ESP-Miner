#ifndef PROMETHEUS_METRICS_H_
#define PROMETHEUS_METRICS_H_

#include "esp_http_server.h"

esp_err_t GET_system_metrics(httpd_req_t *req);

#endif
