#define __APPLE_USE_RFC_3542
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "udp.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#ifdef IP_RECVPKTINFO
#define RECEIVE_PKTINFO4 IP_RECVPKTINFO /* macOS */
#else
#define RECEIVE_PKTINFO4 IP_PKTINFO /* Linux */
#endif

union control {
    struct cmsghdr align;
    char bytes[CMSG_SPACE(sizeof(struct in6_pktinfo))];
};

static int open_socket(int family, uint16_t *port)
{
    int on = 1;
    int fd = socket(family, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct udp_path any;
    memset(&any, 0, sizeof(any));
    any.peer.any.sa_family = (sa_family_t) family;
    socklen_t size;
    int ok = fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
    if (family == AF_INET6) {
        any.peer.v6.sin6_port = htons(*port);
        size = sizeof(any.peer.v6);
        ok = ok && setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on)) == 0 &&
             setsockopt(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, &on, sizeof(on)) == 0;
    } else {
        any.peer.v4.sin_port = htons(*port);
        size = sizeof(any.peer.v4);
        ok = ok && setsockopt(fd, IPPROTO_IP, RECEIVE_PKTINFO4, &on, sizeof(on)) == 0;
    }
    if (!ok || bind(fd, &any.peer.any, size) != 0 || getsockname(fd, &any.peer.any, &size) != 0) {
        close(fd);
        return -1;
    }
    *port = ntohs(family == AF_INET6 ? any.peer.v6.sin6_port : any.peer.v4.sin_port);
    return fd;
}

int udp_open(struct udp *udp, uint16_t port)
{
    /* A random free IPv6 port can be taken on IPv4, so allow a few tries. */
    for (int attempt = 0; attempt < 8; attempt++) {
        udp->port = port;
        udp->fd6 = open_socket(AF_INET6, &udp->port);
        udp->fd4 = open_socket(AF_INET, &udp->port);
        if (udp->fd4 >= 0) {
            return 0;
        }
        udp_close(udp);
    }
    return -1;
}

void udp_close(struct udp *udp)
{
    if (udp->fd4 >= 0) {
        close(udp->fd4);
    }
    if (udp->fd6 >= 0) {
        close(udp->fd6);
    }
    udp->fd4 = udp->fd6 = -1;
}

static ssize_t receive_from(int fd, uint8_t *buf, size_t cap, struct udp_path *path)
{
    union control control;
    struct iovec data = {.iov_base = buf, .iov_len = cap};
    struct msghdr msg = {.msg_name = &path->peer,
                         .msg_namelen = sizeof(path->peer),
                         .msg_iov = &data,
                         .msg_iovlen = 1,
                         .msg_control = &control,
                         .msg_controllen = sizeof(control)};
    memset(path, 0, sizeof(*path));
    if (fd < 0) {
        return -1;
    }
    ssize_t n = recvmsg(fd, &msg, 0);
    if (n < 0 || (msg.msg_flags & MSG_TRUNC)) {
        return -1;
    }
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c != NULL; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_PKTINFO) {
            struct in6_pktinfo info;
            memcpy(&info, CMSG_DATA(c), sizeof(info));
            path->local6 = info.ipi6_addr;
            path->interface = info.ipi6_ifindex;
        } else if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            struct in_pktinfo info;
            memcpy(&info, CMSG_DATA(c), sizeof(info));
            path->local4 = info.ipi_addr;
            path->interface = (unsigned) info.ipi_ifindex;
        }
    }
    return n;
}

ssize_t udp_receive(const struct udp *udp, uint8_t *buf, size_t cap, struct udp_path *path)
{
    ssize_t n = receive_from(udp->fd6, buf, cap, path);
    return n >= 0 ? n : receive_from(udp->fd4, buf, cap, path);
}

int udp_send(const struct udp *udp, const struct udp_path *path, const uint8_t *buf, size_t len)
{
    bool v6 = path->peer.any.sa_family == AF_INET6;
    union control control;
    memset(&control, 0, sizeof(control));
    struct iovec data = {.iov_base = (void *) buf, .iov_len = len};
    struct msghdr msg = {.msg_name = (void *) &path->peer,
                         .msg_namelen = v6 ? sizeof(path->peer.v6) : sizeof(path->peer.v4),
                         .msg_iov = &data,
                         .msg_iovlen = 1,
                         .msg_control = &control,
                         .msg_controllen = v6 ? CMSG_SPACE(sizeof(struct in6_pktinfo))
                                              : CMSG_SPACE(sizeof(struct in_pktinfo))};
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    if (v6) {
        struct in6_pktinfo info = {.ipi6_addr = path->local6, .ipi6_ifindex = path->interface};
        c->cmsg_level = IPPROTO_IPV6;
        c->cmsg_type = IPV6_PKTINFO;
        c->cmsg_len = CMSG_LEN(sizeof(info));
        memcpy(CMSG_DATA(c), &info, sizeof(info));
    } else {
        struct in_pktinfo info;
        memset(&info, 0, sizeof(info));
        info.ipi_spec_dst = path->local4;
        c->cmsg_level = IPPROTO_IP;
        c->cmsg_type = IP_PKTINFO;
        c->cmsg_len = CMSG_LEN(sizeof(info));
        memcpy(CMSG_DATA(c), &info, sizeof(info));
    }
    return sendmsg(v6 ? udp->fd6 : udp->fd4, &msg, 0) == (ssize_t) len ? 0 : -1;
}

size_t udp_peer_id(const struct udp_path *path, uint8_t out[18])
{
    bool v6 = path->peer.any.sa_family == AF_INET6;
    size_t n = v6 ? 16 : 4;
    memcpy(out, v6 ? (const void *) &path->peer.v6.sin6_addr : (const void *) &path->peer.v4.sin_addr, n);
    memcpy(out + n, v6 ? &path->peer.v6.sin6_port : &path->peer.v4.sin_port, 2);
    return n + 2;
}

bool udp_same_peer(const struct udp_path *a, const struct udp_path *b)
{
    uint8_t id_a[18], id_b[18];
    size_t n = udp_peer_id(a, id_a);
    return n == udp_peer_id(b, id_b) && memcmp(id_a, id_b, n) == 0;
}

bool udp_same_address(const struct udp_path *a, const struct udp_path *b)
{
    uint8_t id_a[18], id_b[18];
    size_t n = udp_peer_id(a, id_a);
    return n == udp_peer_id(b, id_b) && memcmp(id_a, id_b, n - 2) == 0;
}
