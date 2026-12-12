#ifndef LOCAL_IPV6_H
#define LOCAL_IPV6_H

#include <stdbool.h>
#include <string.h>
#include <lwip/inet.h>

static inline bool ipv6_same_local_network(const struct in6_addr *peer, const struct in6_addr *local)
{
    if (IN6_IS_ADDR_V4MAPPED(peer) || IN6_IS_ADDR_V4MAPPED(local) ||
        IN6_IS_ADDR_UNSPECIFIED(peer) || IN6_IS_ADDR_UNSPECIFIED(local) ||
        IN6_IS_ADDR_MULTICAST(peer) || IN6_IS_ADDR_MULTICAST(local)) {
        return false;
    }

    // IPv6 LAN subnets normally use a /64 prefix.
    return memcmp(peer, local, 8) == 0;
}

#endif
