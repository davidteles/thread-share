/* UDP on IPv4 and IPv6 at one port. Replies leave from the address the request came in on:
 * a computer has several IPv6 addresses, and the other side ignores a reply from the wrong one. */
#ifndef UDP_H
#define UDP_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

struct udp {
    int fd4, fd6; /* -1 when that IP version isn't available */
    uint16_t port;
};

struct udp_path {
    union {
        struct sockaddr any;
        struct sockaddr_in v4;
        struct sockaddr_in6 v6;
    } peer;
    struct in_addr local4;
    struct in6_addr local6;
    unsigned interface;
};

/* Port 0 picks a free one. Returns 0 on success. */
int udp_open(struct udp *udp, uint16_t port);
void udp_close(struct udp *udp);

/* Returns the size of the next datagram, or -1 when there is none. */
ssize_t udp_receive(const struct udp *udp, uint8_t *buf, size_t cap, struct udp_path *path);
int udp_send(const struct udp *udp, const struct udp_path *path, const uint8_t *buf, size_t len);
bool udp_same_peer(const struct udp_path *a, const struct udp_path *b);
bool udp_same_address(const struct udp_path *a, const struct udp_path *b); /* any port */

/* The peer's address and port as bytes. Returns the length. */
size_t udp_peer_id(const struct udp_path *path, uint8_t out[18]);

#endif
