#ifndef REGISTER_LAB_H_
#define REGISTER_LAB_H_

#include <esp_http_server.h>

// Runs a script of ASIC commands sent in the body, answers with what was sent and received, see register_lab.c
esp_err_t POST_lab_run(httpd_req_t * req);

#endif /* REGISTER_LAB_H_ */
