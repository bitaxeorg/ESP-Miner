idf_component_register(SRCS "unit_test_all.c" "../../test/main/test_nvs_helper.c" "../../test/main/test_nvs_config.c" "../../test/main/test_ota_security.c" "../../test/main/test_headless_boot.c" "../../test/main/test_http_auth.c" "../../test/main/test_device_config.c"
                    INCLUDE_DIRS "."
                    PRIV_INCLUDE_DIRS "../../test/main" "../../main" "../../main/tasks" "../../main/http_server" "../../main/power"
                    WHOLE_ARCHIVE)
