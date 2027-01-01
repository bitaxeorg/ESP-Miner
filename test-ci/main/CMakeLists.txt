idf_component_register(SRCS "unit_test_all.c" "../../test/main/test_ota_security.c" "../../test/main/test_headless_boot.c" "../../test/main/test_http_auth.c"
                         "../../test/main/test_self_test_cooling.c"
                    INCLUDE_DIRS "."
                    PRIV_INCLUDE_DIRS "../../main" "../../main/tasks" "../../main/http_server"
                    WHOLE_ARCHIVE)
