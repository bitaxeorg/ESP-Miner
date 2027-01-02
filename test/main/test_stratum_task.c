#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "global_state.h"
#include "pool.h"
#include "stratum_socket.h"
#include "stratum_driver.h"
#include "stratum_task.h"

/* ---- Test state & stubs ---- */
static GlobalState *s_test_gs = NULL;
static int s_dummy_transport_a;
static int s_dummy_transport_b;

static int64_t s_now_us;
static int s_open_count;
static int s_open_result_idx;
static esp_err_t s_open_results[4];
static tls_mode s_last_open_tls;
static bool s_last_open_had_cert;
static bool s_abort_on_open;

static int s_close_count;
static esp_transport_handle_t s_last_closed;
static int s_abort_count;
static esp_transport_handle_t s_last_aborted;

static int s_run_count;
static esp_transport_handle_t s_last_run_transport;
static char s_last_run_conn_info[64];
static char s_last_run_user[64];
static esp_err_t s_run_results[4];
static bool s_run_adds_work[4];
static bool s_abort_inside_run;
static esp_transport_handle_t s_abort_seen_inside_run;
static bool s_mutate_pool_on_open;

static int s_error_count;
static char s_last_error[64];

static esp_err_t s_resolve_pref_err;
static int s_resolve_pref_family;
static bool s_resolve_pref_ipv6;
static int s_resolve_v4_count;
static esp_err_t s_resolve_v4_err;

static const stratum_driver_t *s_active_driver;

static void reset_stratum_task_test_state(void)
{
    if (!s_test_gs) {
        s_test_gs = calloc(1, sizeof(*s_test_gs));
        TEST_ASSERT_NOT_NULL(s_test_gs);
    }
    memset(s_test_gs, 0, sizeof(*s_test_gs));
    s_now_us = 1000;
    s_open_count = 0;
    s_open_result_idx = 0;
    memset(s_open_results, 0, sizeof(s_open_results));
    s_last_open_tls = DISABLED;
    s_last_open_had_cert = false;
    s_abort_on_open = false;

    s_close_count = 0;
    s_last_closed = NULL;
    s_abort_count = 0;
    s_last_aborted = NULL;

    s_run_count = 0;
    s_last_run_transport = NULL;
    s_last_run_conn_info[0] = '\0';
    s_last_run_user[0] = '\0';
    memset(s_run_results, 0, sizeof(s_run_results));
    memset(s_run_adds_work, 0, sizeof(s_run_adds_work));
    s_abort_inside_run = false;
    s_abort_seen_inside_run = NULL;
    s_mutate_pool_on_open = false;

    s_error_count = 0;
    s_last_error[0] = '\0';

    s_resolve_pref_err = ESP_OK;
    s_resolve_pref_family = AF_INET;
    s_resolve_pref_ipv6 = false;
    s_resolve_v4_count = 0;
    s_resolve_v4_err = ESP_OK;

    s_active_driver = NULL;
}

static int64_t test_esp_timer_get_time(void)
{
    return s_now_us;
}

static void test_POOL_set_error(GlobalState *gs, uint16_t pool_idx, const char *err)
{
    (void)gs; (void)pool_idx;
    s_error_count++;
    if (err) {
        strlcpy(s_last_error, err, sizeof(s_last_error));
    } else {
        s_last_error[0] = '\0';
    }
}

static void test_POOL_reset_session(GlobalState *gs, uint16_t pool_idx)
{
    (void)gs; (void)pool_idx;
}

static void test_POOL_clear_status(GlobalState *gs, uint16_t pool_idx)
{
    (void)gs; (void)pool_idx;
}

static void test_SYSTEM_pool_config_lock(void)
{
}

static void test_SYSTEM_pool_config_unlock(void)
{
}

static esp_err_t test_stratum_socket_resolve_preferred(const char *hostname, uint16_t port, bool try_ipv6,
                                                       stratum_connection_info_t *conn_info, bool *ipv6_preferred)
{
    (void)hostname; (void)port; (void)try_ipv6;
    if (s_resolve_pref_err != ESP_OK) {
        return s_resolve_pref_err;
    }
    memset(conn_info, 0, sizeof(*conn_info));
    conn_info->addr_family = s_resolve_pref_family;
    strlcpy(conn_info->host_ip, s_resolve_pref_family == AF_INET6 ? "2001:db8::1" : "192.0.2.1", sizeof(conn_info->host_ip));
    *ipv6_preferred = s_resolve_pref_ipv6;
    return ESP_OK;
}

static esp_err_t test_stratum_socket_resolve(const char *hostname, uint16_t port, int addr_family,
                                             stratum_connection_info_t *conn_info)
{
    (void)hostname; (void)port;
    s_resolve_v4_count++;
    if (s_resolve_v4_err != ESP_OK) {
        return s_resolve_v4_err;
    }
    memset(conn_info, 0, sizeof(*conn_info));
    conn_info->addr_family = addr_family;
    strlcpy(conn_info->host_ip, "192.0.2.1", sizeof(conn_info->host_ip));
    return ESP_OK;
}

void stratum_abort_pool(uint16_t pool_idx);

static esp_err_t test_stratum_socket_open(const char *hostname, uint16_t port, const stratum_connection_info_t *addr,
                                          tls_mode tls, const char *cert, int timeout_ms,
                                          bool (*should_shutdown_fn)(void), esp_transport_handle_t *out_transport)
{
    (void)hostname; (void)port; (void)addr; (void)timeout_ms; (void)should_shutdown_fn;
    int idx = s_open_result_idx < 4 ? s_open_result_idx++ : 3;
    s_open_count++;
    s_last_open_tls = tls;
    s_last_open_had_cert = (cert != NULL && cert[0] != '\0');
    *out_transport = NULL;

    if (s_open_results[idx] != ESP_OK) {
        return s_open_results[idx];
    }
    *out_transport = (s_open_count == 1)
        ? (esp_transport_handle_t)&s_dummy_transport_a
        : (esp_transport_handle_t)&s_dummy_transport_b;

    if (s_abort_on_open) {
        stratum_abort_pool(0);
    }
    if (s_mutate_pool_on_open) {
        static char new_user[] = "new_user";
        s_test_gs->SYSTEM_MODULE.pools[0].user = new_user;
    }
    return ESP_OK;
}

static void test_stratum_socket_abort(esp_transport_handle_t transport)
{
    s_abort_count++;
    s_last_aborted = transport;
}

static void test_stratum_socket_close(esp_transport_handle_t *transport)
{
    if (!transport || !*transport) {
        return;
    }
    s_close_count++;
    s_last_closed = *transport;
    *transport = NULL;
}

static const stratum_driver_t *test_stratum_get_driver(stratum_protocol_t protocol)
{
    (void)protocol;
    return s_active_driver;
}

static const stratum_driver_t *test_stratum_get_driver_for_job(const asic_job_t *job)
{
    (void)job;
    return s_active_driver;
}

static esp_err_t fake_driver_run(GlobalState *gs, uint16_t pool_idx, const PoolConfig *pool,
                                 esp_transport_handle_t transport, const char *conn_info)
{
    int idx = s_run_count < 4 ? s_run_count : 3;
    s_run_count++;
    s_last_run_transport = transport;
    strlcpy(s_last_run_conn_info, conn_info ? conn_info : "", sizeof(s_last_run_conn_info));
    strlcpy(s_last_run_user, (pool && pool->user) ? pool->user : "", sizeof(s_last_run_user));
    if (s_run_adds_work[idx]) {
        gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received++;
    }
    if (s_abort_inside_run) {
        stratum_abort_pool(pool_idx);
        s_abort_seen_inside_run = s_last_aborted;
    }
    return s_run_results[idx];
}

static const stratum_driver_t s_fake_tls_driver = {
    .protocol = STRATUM_PROTOCOL_V1,
    .name = "Fake TLS",
    .uses_tls = true,
    .run = fake_driver_run,
    .submit_share = NULL,
};

static const stratum_driver_t s_fake_plain_driver = {
    .protocol = STRATUM_PROTOCOL_V2,
    .name = "Fake Plain",
    .uses_tls = false,
    .run = fake_driver_run,
    .submit_share = NULL,
};

#define esp_timer_get_time                test_esp_timer_get_time
#define POOL_set_error                    test_POOL_set_error
#define POOL_reset_session                test_POOL_reset_session
#define POOL_clear_status                 test_POOL_clear_status
#define SYSTEM_pool_config_lock           test_SYSTEM_pool_config_lock
#define SYSTEM_pool_config_unlock         test_SYSTEM_pool_config_unlock
#define stratum_socket_resolve_preferred  test_stratum_socket_resolve_preferred
#define stratum_socket_resolve            test_stratum_socket_resolve
#define stratum_socket_open               test_stratum_socket_open
#define stratum_socket_abort              test_stratum_socket_abort
#define stratum_socket_close              test_stratum_socket_close
#define stratum_get_driver                test_stratum_get_driver
#define stratum_get_driver_for_job        test_stratum_get_driver_for_job
#include "../../main/tasks/stratum_task.c"
#undef esp_timer_get_time
#undef POOL_set_error
#undef POOL_reset_session
#undef POOL_clear_status
#undef SYSTEM_pool_config_lock
#undef SYSTEM_pool_config_unlock
#undef stratum_socket_resolve_preferred
#undef stratum_socket_resolve
#undef stratum_socket_open
#undef stratum_socket_abort
#undef stratum_socket_close
#undef stratum_get_driver
#undef stratum_get_driver_for_job

static void init_task_globals(void)
{
    s_global_state = s_test_gs;
    s_primary_task_handle = xTaskGetCurrentTaskHandle();
    s_fallback_task_handle = NULL;
    memset((void *)s_should_reconnect, 0, sizeof(s_should_reconnect));
    memset(s_ipv6_retry_after_us, 0, sizeof(s_ipv6_retry_after_us));
    memset(s_pool_transports, 0, sizeof(s_pool_transports));
}

static void configure_pool0(stratum_protocol_t proto, tls_mode tls, char *cert)
{
    static char url[] = "pool.example.com";
    static char user[] = "old_user";
    PoolConfig *p = &s_test_gs->SYSTEM_MODULE.pools[0];
    p->url = url;
    p->user = user;
    p->port = 3333;
    p->protocol = proto;
    p->tls = tls;
    p->cert = cert;
    s_test_gs->SYSTEM_MODULE.primary_pool_index = 0;
    s_test_gs->SYSTEM_MODULE.secondary_pool_index = 1;
}

TEST_CASE("open_and_run_driver gates TLS, forwards conn_info, and closes transport", "[stratum_task]")
{
    static char cert[] = "-----BEGIN CERTIFICATE-----\n";
    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, BUNDLED_CRT, cert);

    stratum_connection_info_t addr6 = {.addr_family = AF_INET6};
    strlcpy(addr6.host_ip, "2001:db8::1", sizeof(addr6.host_ip));

    TEST_ASSERT_EQUAL(ESP_OK, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr6));
    TEST_ASSERT_EQUAL(BUNDLED_CRT, s_last_open_tls);
    TEST_ASSERT_TRUE(s_last_open_had_cert);
    TEST_ASSERT_EQUAL_PTR(&s_dummy_transport_a, s_last_run_transport);
    TEST_ASSERT_EQUAL_STRING("IPv6 (TLS)", s_last_run_conn_info);
    TEST_ASSERT_EQUAL(1, s_close_count);
    TEST_ASSERT_EQUAL_PTR(&s_dummy_transport_a, s_last_closed);
    TEST_ASSERT_NULL(s_pool_transports[0]);

    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V2, CUSTOM_CRT, cert);

    stratum_connection_info_t addr4 = {.addr_family = AF_INET};
    strlcpy(addr4.host_ip, "192.0.2.1", sizeof(addr4.host_ip));

    TEST_ASSERT_EQUAL(ESP_OK, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_plain_driver, &addr4));
    TEST_ASSERT_EQUAL(DISABLED, s_last_open_tls);
    TEST_ASSERT_FALSE(s_last_open_had_cert);
    TEST_ASSERT_EQUAL_STRING("IPv4", s_last_run_conn_info);
}

TEST_CASE("open_and_run_driver skips driver and closes transport if aborted during connect", "[stratum_task]")
{
    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_abort_on_open = true;

    stratum_connection_info_t addr = {.addr_family = AF_INET};
    strlcpy(addr.host_ip, "192.0.2.1", sizeof(addr.host_ip));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr));
    TEST_ASSERT_EQUAL(0, s_run_count);
    TEST_ASSERT_EQUAL(1, s_close_count);
    TEST_ASSERT_NULL(s_pool_transports[0]);

    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_test_gs->SYSTEM_MODULE.mining_paused = true;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr));
    TEST_ASSERT_EQUAL(0, s_run_count);
    TEST_ASSERT_EQUAL(1, s_close_count);
    TEST_ASSERT_NULL(s_pool_transports[0]);
}

TEST_CASE("open_and_run_driver maps open errors cleanly", "[stratum_task]")
{
    stratum_connection_info_t addr = {.addr_family = AF_INET};
    strlcpy(addr.host_ip, "192.0.2.1", sizeof(addr.host_ip));

    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_open_results[0] = ESP_FAIL;
    TEST_ASSERT_EQUAL(ESP_FAIL, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr));
    TEST_ASSERT_EQUAL_STRING("Connection failed", s_last_error);

    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_open_results[0] = ESP_ERR_NO_MEM;
    TEST_ASSERT_EQUAL(ESP_FAIL, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr));
    TEST_ASSERT_EQUAL_STRING("Internal error", s_last_error);

    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_open_results[0] = ESP_ERR_INVALID_STATE;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr));
    TEST_ASSERT_EQUAL(0, s_error_count);
}

TEST_CASE("stratum_abort_pool targets active transport only while driver runs", "[stratum_task]")
{
    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_abort_inside_run = true;

    stratum_connection_info_t addr = {.addr_family = AF_INET};
    strlcpy(addr.host_ip, "192.0.2.1", sizeof(addr.host_ip));

    TEST_ASSERT_EQUAL(ESP_OK, open_and_run_driver(s_test_gs, 0, &s_test_gs->SYSTEM_MODULE.pools[0], &s_fake_tls_driver, &addr));
    TEST_ASSERT_EQUAL_PTR(&s_dummy_transport_a, s_abort_seen_inside_run);

    stratum_abort_pool(0);
    TEST_ASSERT_NULL(s_last_aborted);
}

TEST_CASE("run_pool_session snapshots pool config before dialing", "[stratum_task]")
{
    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_active_driver = &s_fake_tls_driver;
    s_mutate_pool_on_open = true;

    TEST_ASSERT_EQUAL(ESP_OK, run_pool_session(s_test_gs, 0));
    TEST_ASSERT_EQUAL(1, s_run_count);
    TEST_ASSERT_EQUAL_STRING("old_user", s_last_run_user);
}

TEST_CASE("run_pool_session falls back to IPv4 when IPv6 fails without work", "[stratum_task]")
{
    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_active_driver = &s_fake_tls_driver;
    s_resolve_pref_family = AF_INET6;
    s_resolve_pref_ipv6 = true;
    s_run_results[0] = ESP_FAIL;
    s_run_results[1] = ESP_OK;
    s_run_adds_work[1] = true;

    TEST_ASSERT_EQUAL(ESP_OK, run_pool_session(s_test_gs, 0));
    TEST_ASSERT_EQUAL(2, s_open_count);
    TEST_ASSERT_EQUAL(2, s_run_count);
    TEST_ASSERT_EQUAL(1, s_resolve_v4_count);
    TEST_ASSERT_TRUE(s_ipv6_retry_after_us[0] > s_now_us);
}

TEST_CASE("run_pool_session skips IPv4 fallback after work or abort", "[stratum_task]")
{
    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_active_driver = &s_fake_tls_driver;
    s_resolve_pref_family = AF_INET6;
    s_resolve_pref_ipv6 = true;
    s_run_adds_work[0] = true;
    s_run_results[0] = ESP_FAIL;

    TEST_ASSERT_EQUAL(ESP_FAIL, run_pool_session(s_test_gs, 0));
    TEST_ASSERT_EQUAL(1, s_open_count);
    TEST_ASSERT_EQUAL(0, s_resolve_v4_count);

    reset_stratum_task_test_state();
    init_task_globals();
    configure_pool0(STRATUM_PROTOCOL_V1, DISABLED, NULL);
    s_active_driver = &s_fake_tls_driver;
    s_resolve_pref_family = AF_INET6;
    s_resolve_pref_ipv6 = true;
    s_run_results[0] = ESP_ERR_INVALID_STATE;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, run_pool_session(s_test_gs, 0));
    TEST_ASSERT_EQUAL(1, s_open_count);
    TEST_ASSERT_EQUAL(0, s_resolve_v4_count);
}

TEST_CASE("stratum_should_stop checks reconnect, pause, and hardware fault", "[stratum_task]")
{
    reset_stratum_task_test_state();
    init_task_globals();
    TEST_ASSERT_FALSE(stratum_should_stop(s_test_gs));

    s_test_gs->SYSTEM_MODULE.mining_paused = true;
    TEST_ASSERT_TRUE(stratum_should_stop(s_test_gs));
    s_test_gs->SYSTEM_MODULE.mining_paused = false;

    s_test_gs->SYSTEM_MODULE.hardware_fault = true;
    TEST_ASSERT_TRUE(stratum_should_stop(s_test_gs));
    s_test_gs->SYSTEM_MODULE.hardware_fault = false;

    stratum_abort_pool(0);
    TEST_ASSERT_TRUE(stratum_should_stop(s_test_gs));
}
