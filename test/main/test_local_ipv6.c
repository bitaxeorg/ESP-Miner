#include "unity.h"
#include "../../main/http_server/local_ipv6.h"

static bool same_network(const uint8_t peer_bytes[16], const uint8_t local_bytes[16])
{
    struct in6_addr peer;
    struct in6_addr local;
    memcpy(&peer, peer_bytes, 16);
    memcpy(&local, local_bytes, 16);
    return ipv6_same_local_network(&peer, &local);
}

TEST_CASE("IPv6 clients must share the device's network prefix", "[http]")
{
    const uint8_t global1[16] = {0x26, 0x03, 0x60, 0x80, 0xd2, 0x3d, 0xa7, 0, [15] = 1};
    const uint8_t global2[16] = {0x26, 0x03, 0x60, 0x80, 0xd2, 0x3d, 0xa7, 0, [15] = 2};
    const uint8_t remote[16] = {0x26, 0x03, 0x60, 0x80, 0xd2, 0x3d, 0xa7, 1, [15] = 1};
    const uint8_t link1[16] = {0xfe, 0x80, [15] = 1};
    const uint8_t link2[16] = {0xfe, 0x80, [15] = 2};
    const uint8_t mapped1[16] = {[10] = 0xff, [11] = 0xff, [12] = 192, [13] = 168, [14] = 1, [15] = 1};
    const uint8_t mapped2[16] = {[10] = 0xff, [11] = 0xff, [12] = 192, [13] = 168, [14] = 1, [15] = 2};
    const uint8_t unspecified[16] = {0};
    const uint8_t loopback[16] = {[15] = 1};
    const uint8_t multicast1[16] = {0xff, 0x02, [15] = 1};
    const uint8_t multicast2[16] = {0xff, 0x02, [15] = 2};

    TEST_ASSERT_TRUE(same_network(global1, global2));
    TEST_ASSERT_TRUE(same_network(link1, link2));
    TEST_ASSERT_FALSE(same_network(remote, global2));
    TEST_ASSERT_FALSE(same_network(mapped1, mapped2));
    TEST_ASSERT_FALSE(same_network(unspecified, loopback));
    TEST_ASSERT_FALSE(same_network(multicast1, multicast2));
}
