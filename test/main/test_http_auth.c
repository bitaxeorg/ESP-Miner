#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "unity.h"
#include "esp_http_server.h"
#include "nvs_config.h"
#include "global_state.h"
#include "utils.h"

/* ---- Test state & stubs ---- */
static const char *s_stored_hash = "";
static bool s_nvs_fail = false;
static bool s_read_auth_required = false;
static uint32_t s_physical_unlock_remaining = 0;
static bool s_sha256_fail = false;
static GlobalState s_global_state;

static const char *s_req_auth_hdr = NULL;
static const char *s_req_xhr_hdr = NULL;
static const char *s_req_query = NULL;

static int s_last_err_code = 0;
static const char *s_last_status = NULL;
static char s_last_www_auth[128] = {0};
static char s_last_conn_hdr[32] = {0};
static int s_resp_send_count = 0;

static void reset_auth_test_state(void)
{
    s_stored_hash = "";
    s_nvs_fail = false;
    s_read_auth_required = false;
    s_physical_unlock_remaining = 0;
    s_sha256_fail = false;
    memset(&s_global_state, 0, sizeof(s_global_state));

    s_req_auth_hdr = NULL;
    s_req_xhr_hdr = NULL;
    s_req_query = NULL;

    s_last_err_code = 0;
    s_last_status = NULL;
    s_last_www_auth[0] = '\0';
    s_last_conn_hdr[0] = '\0';
    s_resp_send_count = 0;
}

static char *test_nvs_get_string(NvsConfigKey key)
{
    TEST_ASSERT_EQUAL(NVS_CONFIG_AXEOS_PASSWORD, key);
    if (s_nvs_fail) {
        return NULL;
    }
    return strdup(s_stored_hash);
}

static bool test_nvs_get_bool(NvsConfigKey key)
{
    TEST_ASSERT_EQUAL(NVS_CONFIG_AUTH_READ_REQUIRED, key);
    return s_read_auth_required;
}

static void *test_httpd_get_global_user_ctx(httpd_handle_t handle)
{
    (void)handle;
    return &s_global_state;
}

static esp_err_t test_httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t val_size)
{
    (void)r;
    const char *src = NULL;
    if (strcmp(field, "Authorization") == 0) {
        src = s_req_auth_hdr;
    } else if (strcmp(field, "X-Requested-With") == 0) {
        src = s_req_xhr_hdr;
    }
    if (!src) {
        return ESP_ERR_NOT_FOUND;
    }
    strncpy(val, src, val_size - 1);
    val[val_size - 1] = '\0';
    return ESP_OK;
}

static size_t test_httpd_req_get_url_query_len(httpd_req_t *r)
{
    (void)r;
    return s_req_query ? strlen(s_req_query) : 0;
}

static esp_err_t test_httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    if (!s_req_query) {
        return ESP_ERR_NOT_FOUND;
    }
    strncpy(buf, s_req_query, buf_len - 1);
    buf[buf_len - 1] = '\0';
    return ESP_OK;
}

static esp_err_t test_httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
    (void)r;
    if (strcmp(field, "WWW-Authenticate") == 0) {
        strncpy(s_last_www_auth, value, sizeof(s_last_www_auth) - 1);
        s_last_www_auth[sizeof(s_last_www_auth) - 1] = '\0';
    } else if (strcmp(field, "Connection") == 0) {
        strncpy(s_last_conn_hdr, value, sizeof(s_last_conn_hdr) - 1);
        s_last_conn_hdr[sizeof(s_last_conn_hdr) - 1] = '\0';
    }
    return ESP_OK;
}

static esp_err_t test_httpd_resp_set_type(httpd_req_t *r, const char *type)
{
    (void)r;
    (void)type;
    return ESP_OK;
}

static esp_err_t test_httpd_resp_set_status(httpd_req_t *r, const char *status)
{
    (void)r;
    s_last_status = status;
    return ESP_OK;
}

static esp_err_t test_httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t buf_len)
{
    (void)r;
    (void)buf;
    (void)buf_len;
    s_resp_send_count++;
    return ESP_OK;
}

static esp_err_t test_httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    (void)r;
    (void)msg;
    s_last_err_code = (int)error;
    s_resp_send_count++;
    return ESP_OK;
}

static bool test_sha256_bin(const uint8_t *data, const size_t data_len, uint8_t dest[32])
{
    if (s_sha256_fail) {
        return false;
    }
    return sha256_bin(data, data_len, dest);
}

static uint32_t test_ota_security_remaining_seconds(void)
{
    return s_physical_unlock_remaining;
}

static void set_test_password(const char *plain, char hash_hex_out[65])
{
    uint8_t digest[32];
    TEST_ASSERT_TRUE(sha256_bin((const uint8_t *)plain, strlen(plain), digest));
    bin2hex(digest, sizeof(digest), hash_hex_out, 65);
    s_stored_hash = hash_hex_out;
}

#define nvs_config_get_string           test_nvs_get_string
#define nvs_config_get_bool             test_nvs_get_bool
#define ota_security_remaining_seconds  test_ota_security_remaining_seconds
#define httpd_get_global_user_ctx       test_httpd_get_global_user_ctx
#define httpd_req_get_hdr_value_str  test_httpd_req_get_hdr_value_str
#define httpd_req_get_url_query_len  test_httpd_req_get_url_query_len
#define httpd_req_get_url_query_str  test_httpd_req_get_url_query_str
#define httpd_resp_set_hdr           test_httpd_resp_set_hdr
#define httpd_resp_set_type          test_httpd_resp_set_type
#define httpd_resp_set_status        test_httpd_resp_set_status
#define httpd_resp_send              test_httpd_resp_send
#define httpd_resp_send_err          test_httpd_resp_send_err
#define sha256_bin                   test_sha256_bin
#include "../../main/http_server/http_auth.c"
#undef nvs_config_get_string
#undef nvs_config_get_bool
#undef ota_security_remaining_seconds
#undef httpd_get_global_user_ctx
#undef httpd_req_get_hdr_value_str
#undef httpd_req_get_url_query_len
#undef httpd_req_get_url_query_str
#undef httpd_resp_set_hdr
#undef httpd_resp_set_type
#undef httpd_resp_set_status
#undef httpd_resp_send
#undef httpd_resp_send_err
#undef sha256_bin

TEST_CASE("Empty password disables HTTP auth", "[http_auth]")
{
    reset_auth_test_state();
    httpd_req_t req = { .method = HTTP_POST };
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));
    TEST_ASSERT_EQUAL(0, s_resp_send_count);
}

TEST_CASE("NVS lookup failure fails closed with 500", "[http_auth]")
{
    reset_auth_test_state();
    s_nvs_fail = true;
    httpd_req_t req = { .method = HTTP_POST, .content_len = 128 };
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
    TEST_ASSERT_EQUAL(HTTPD_500_INTERNAL_SERVER_ERROR, s_last_err_code);
    TEST_ASSERT_EQUAL_STRING("close", s_last_conn_hdr);

    /* Physical button AP mode still allows recovery even when NVS lookup fails */
    s_global_state.SYSTEM_MODULE.ap_enabled = true;
    s_global_state.SYSTEM_MODULE.ap_enabled_by_button = true;
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));
}

TEST_CASE("Configured password enforces Basic Auth and XHR/Connection headers", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];
    set_test_password("secret", hash_hex);

    httpd_req_t req = { .method = HTTP_POST, .content_len = 64 };
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
    TEST_ASSERT_EQUAL_STRING("401 Unauthorized", s_last_status);
    TEST_ASSERT_EQUAL_STRING("Basic realm=\"Requires password\"", s_last_www_auth);
    TEST_ASSERT_EQUAL_STRING("close", s_last_conn_hdr);

    /* XHR omits WWW-Authenticate */
    reset_auth_test_state();
    set_test_password("secret", hash_hex);
    s_req_xhr_hdr = "XMLHttpRequest";
    req.content_len = 0;
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
    TEST_ASSERT_EQUAL_STRING("", s_last_www_auth);
    TEST_ASSERT_EQUAL_STRING("", s_last_conn_hdr);

    /* Valid Basic Auth: "admin:secret" -> YWRtaW46c2VjcmV0 */
    s_req_auth_hdr = "Basic YWRtaW46c2VjcmV0";
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));

    /* Valid Basic Auth with empty username: ":secret" -> OnNlY3JldA== */
    s_req_auth_hdr = "Basic OnNlY3JldA==";
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));

    /* Wrong password rejected */
    s_req_auth_hdr = "Basic YWRtaW46d3Jvbmc=";
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
}

TEST_CASE("Colon and UTF-8 characters work in passwords", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];

    /* Password with colons: "a:b:c" -> "admin:a:b:c" = YWRtaW46YTpiOmM= */
    set_test_password("a:b:c", hash_hex);
    httpd_req_t req = { .method = HTTP_PATCH };
    s_req_auth_hdr = "Basic YWRtaW46YTpiOmM=";
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));

    /* UTF-8 password: "pä$$" -> "admin:p\xc3\xa4$$" = YWRtaW46cMOkJCQ= */
    set_test_password("p\xc3\xa4$$", hash_hex);
    s_req_auth_hdr = "Basic YWRtaW46cMOkJCQ=";
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));
}

TEST_CASE("AP bypass applies only when enabled by physical button", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];
    set_test_password("secret", hash_hex);
    httpd_req_t req = { .method = HTTP_POST };

    /* Automatic AP on Wi-Fi drop must NOT bypass auth */
    s_global_state.SYSTEM_MODULE.ap_enabled = true;
    s_global_state.SYSTEM_MODULE.ap_enabled_by_button = false;
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));

    /* Physical button AP bypasses auth */
    s_global_state.SYSTEM_MODULE.ap_enabled_by_button = true;
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));
}

TEST_CASE("Physical unlock window bypasses HTTP auth for recovery", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];
    set_test_password("secret", hash_hex);
    httpd_req_t req = { .method = HTTP_PATCH };

    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));

    s_physical_unlock_remaining = 120;
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));

    s_physical_unlock_remaining = 0;
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
}

TEST_CASE("Read-only GET auth follows NVS_CONFIG_AUTH_READ_REQUIRED", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];
    set_test_password("secret", hash_hex);
    httpd_req_t req = { .method = HTTP_GET };

    s_read_auth_required = false;
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_validate(&req));

    s_read_auth_required = true;
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
}

TEST_CASE("WebSocket auth returns ESP_FAIL on 401 and accepts query token", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];
    set_test_password("secret", hash_hex);
    s_read_auth_required = true;

    httpd_req_t req = { .method = HTTP_GET };
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_websocket_validate(&req));
    TEST_ASSERT_EQUAL(HTTPD_401_UNAUTHORIZED, s_last_err_code);

    /* Raw base64 query param */
    s_req_query = "auth=OnNlY3JldA==";
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_websocket_validate(&req));

    /* Percent-encoded base64 query param */
    s_req_query = "auth=OnNlY3JldA%3D%3D";
    TEST_ASSERT_EQUAL(ESP_OK, http_auth_websocket_validate(&req));
}

TEST_CASE("SHA-256 failure rejects credentials", "[http_auth]")
{
    reset_auth_test_state();
    char hash_hex[65];
    set_test_password("secret", hash_hex);
    s_sha256_fail = true;
    s_req_auth_hdr = "Basic YWRtaW46c2VjcmV0";

    httpd_req_t req = { .method = HTTP_POST };
    TEST_ASSERT_EQUAL(ESP_FAIL, http_auth_validate(&req));
}
