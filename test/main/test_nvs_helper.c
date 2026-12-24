#include <stdlib.h>

#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "test_nvs_helper.h"

static BaseType_t test_nvs_create_task(TaskFunction_t fn, const char * name, uint32_t stack,
                                       void * arg, UBaseType_t prio, TaskHandle_t * out)
{
    if (out) {
        *out = NULL;
    }
    return pdPASS;
}

#define TAG test_nvs_config_tag
#define xTaskCreate test_nvs_create_task
#include "../../main/nvs_config.c"
#undef xTaskCreate
#undef TAG

nvs_handle_t nvs_test_begin(void)
{
    nvs_flash_deinit();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase());
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_init());

    nvs_handle_t seed_handle = 0;
    TEST_ASSERT_EQUAL(ESP_OK, nvs_open(NVS_CONFIG_NAMESPACE, NVS_READWRITE, &seed_handle));
    return seed_handle;
}

void nvs_test_load(nvs_handle_t seed_handle)
{
    TEST_ASSERT_EQUAL(ESP_OK, nvs_commit(seed_handle));
    nvs_close(seed_handle);
    TEST_ASSERT_EQUAL(ESP_OK, nvs_config_init());
}

void nvs_test_end(void)
{
    for (NvsConfigKey key = 0; key < NVS_CONFIG_COUNT; key++) {
        Settings * setting = &settings[key];
        if (setting->value) {
            if (setting->type == TYPE_STR) {
                int count = get_array_size(setting);
                for (int i = 0; i < count; i++) {
                    free(setting->value[i].str);
                }
            }
            free(setting->value);
            setting->value = NULL;
        }
        setting->is_set = false;
    }

    if (nvs_save_queue) {
        vQueueDelete(nvs_save_queue);
        nvs_save_queue = NULL;
    }
    if (nvs_cache_mutex) {
        vSemaphoreDelete(nvs_cache_mutex);
        nvs_cache_mutex = NULL;
    }
    if (nvs_update_mutex) {
        vSemaphoreDelete(nvs_update_mutex);
        nvs_update_mutex = NULL;
    }
    if (handle) {
        nvs_close(handle);
        handle = 0;
    }
    nvs_flash_deinit();
}
