#ifndef TEST_NVS_HELPER_H_
#define TEST_NVS_HELPER_H_

#include "nvs.h"

nvs_handle_t nvs_test_begin(void);
void nvs_test_load(nvs_handle_t seed_handle);
void nvs_test_end(void);

#endif /* TEST_NVS_HELPER_H_ */
