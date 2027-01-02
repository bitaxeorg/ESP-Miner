#include "unity.h"
#include "stratum_socket.h"
#include "esp_heap_caps.h"

// Internal to stratum_socket.c, declared here for testing.
bool stratum_socket_ipv6_source_for(const struct in6_addr *dest, bool has_global, bool has_unique_local);
const char *stratum_socket_strip_brackets(const char *hostname, char *buf, size_t buf_len);

TEST_CASE("stratum_socket resolves IP literals as given", "[stratum_socket]")
{
    stratum_connection_info_t info;
    bool ipv6_preferred = true;

    TEST_ASSERT_EQUAL(ESP_OK, stratum_socket_resolve_preferred("192.0.2.10", 3333, true, &info, &ipv6_preferred));
    TEST_ASSERT_EQUAL(AF_INET, info.addr_family);
    TEST_ASSERT_FALSE(ipv6_preferred);

    ipv6_preferred = true;
    TEST_ASSERT_EQUAL(ESP_OK, stratum_socket_resolve_preferred("[2001:db8::1]", 3333, true, &info, &ipv6_preferred));
    TEST_ASSERT_EQUAL(AF_INET6, info.addr_family);
    TEST_ASSERT_FALSE(ipv6_preferred);
}

TEST_CASE("stratum_socket strips brackets from IPv6 literals", "[stratum_socket]")
{
    char buf[INET6_ADDRSTRLEN + 16];
    TEST_ASSERT_EQUAL_STRING("2001:db8::1", stratum_socket_strip_brackets("[2001:db8::1]", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("2001:db8::1", stratum_socket_strip_brackets("2001:db8::1", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("pool.example.com", stratum_socket_strip_brackets("pool.example.com", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("[]", stratum_socket_strip_brackets("[]", buf, sizeof(buf)));
}

TEST_CASE("stratum_socket resolves IP literals without DNS", "[stratum_socket]")
{
    stratum_connection_info_t info;

    TEST_ASSERT_EQUAL(ESP_OK, stratum_socket_resolve("192.0.2.10", 3333, AF_UNSPEC, &info));
    TEST_ASSERT_EQUAL(AF_INET, info.addr_family);
    TEST_ASSERT_EQUAL_STRING("192.0.2.10", info.host_ip);

    const uint8_t expected[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01};
    const char *ipv6_literals[] = {"2001:db8::1", "[2001:db8::1]"};
    for (size_t i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL(ESP_OK, stratum_socket_resolve(ipv6_literals[i], 3333, AF_UNSPEC, &info));
        TEST_ASSERT_EQUAL(AF_INET6, info.addr_family);
        const struct sockaddr_in6 *addr6 = (const struct sockaddr_in6 *)&info.dest_addr;
        TEST_ASSERT_EQUAL_UINT16(htons(3333), addr6->sin6_port);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, &addr6->sin6_addr, sizeof(expected));
        TEST_ASSERT_NULL(strchr(info.host_ip, '['));
    }
}

TEST_CASE("stratum_socket uses a unique local source only for unique local pools", "[stratum_socket]")
{
    struct in6_addr global_pool = {0};
    struct in6_addr ula_pool = {0};
    inet_pton(AF_INET6, "2001:db8::1", &global_pool);
    inet_pton(AF_INET6, "fd12:3456:789a::1", &ula_pool);

    // Unique local address only, IPv4-only Internet
    TEST_ASSERT_FALSE(stratum_socket_ipv6_source_for(&global_pool, false, true));
    TEST_ASSERT_TRUE(stratum_socket_ipv6_source_for(&ula_pool, false, true));

    // Global address
    TEST_ASSERT_TRUE(stratum_socket_ipv6_source_for(&global_pool, true, false));
    TEST_ASSERT_TRUE(stratum_socket_ipv6_source_for(&global_pool, true, true));
    TEST_ASSERT_TRUE(stratum_socket_ipv6_source_for(&ula_pool, true, true));
    TEST_ASSERT_FALSE(stratum_socket_ipv6_source_for(&ula_pool, true, false));
}

TEST_CASE("stratum_socket formats hostnames and connection info", "[stratum_socket]")
{
    char buf[INET6_ADDRSTRLEN + 18];
    TEST_ASSERT_EQUAL_STRING("[2001:db8::1]", stratum_socket_format_host("2001:db8::1", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("[2001:db8::1]", stratum_socket_format_host("[2001:db8::1]", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("pool.example.com", stratum_socket_format_host("pool.example.com", buf, sizeof(buf)));

    TEST_ASSERT_EQUAL_STRING("IPv4", stratum_socket_format_connection_info(AF_INET, DISABLED));
    TEST_ASSERT_EQUAL_STRING("IPv6 (TLS)", stratum_socket_format_connection_info(AF_INET6, BUNDLED_CRT));
    TEST_ASSERT_EQUAL_STRING("IPv4 (TLS Cert)", stratum_socket_format_connection_info(AF_INET, CUSTOM_CRT));
}

TEST_CASE("stratum_socket validates open args and handles NULL teardown", "[stratum_socket]")
{
    stratum_connection_info_t addr = {0};
    esp_transport_handle_t transport = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_socket_open(NULL, 3333, &addr, DISABLED, NULL, 100, NULL, &transport));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_socket_open("pool", 0, &addr, DISABLED, NULL, 100, NULL, &transport));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_socket_open("pool", 3333, NULL, DISABLED, NULL, 100, NULL, &transport));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_socket_open("pool", 3333, &addr, CUSTOM_CRT, "", 100, NULL, &transport));
    TEST_ASSERT_NULL(transport);

    stratum_socket_abort(NULL);
    stratum_socket_close(NULL);
    stratum_socket_close(&transport);
}

// A custom-cert TLS pool with no certificate must fail without leaking an SSL transport.
TEST_CASE("Custom cert transport init without a cert does not leak", "[stratum_socket]")
{
    stratum_connection_info_t addr = {0};
    esp_transport_handle_t transport = NULL;
    // First call can allocate one-time SDK state, so measure after it.
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_socket_open("pool", 3333, &addr, CUSTOM_CRT, NULL, 100, NULL, &transport));

    size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    for (int i = 0; i < 20; i++) {
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_socket_open("pool", 3333, &addr, CUSTOM_CRT, NULL, 100, NULL, &transport));
    }
    size_t after = heap_caps_get_free_size(MALLOC_CAP_8BIT);

    TEST_ASSERT_EQUAL_UINT32(before, after);
}
