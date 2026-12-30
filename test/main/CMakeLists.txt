idf_component_register(SRCS "test_nvs_helper.c" "test_nvs_config.c" "test_device_config.c" "unit_test_all.c" "test_ota_security.c" "test_headless_boot.c" "test_http_auth.c"
                    INCLUDE_DIRS "."
                    PRIV_INCLUDE_DIRS "../../main" "../../main/tasks" "../../main/http_server" "../../main/power"
                    WHOLE_ARCHIVE)
