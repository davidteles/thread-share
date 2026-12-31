/* thread-fetch: the other side of thread-share, for tests. Uses a code to read a Thread network.
 *
 *   thread-fetch ADDRESS PORT [options]      reads the 9-digit code from standard input
 *
 *   --reveal       shows the keys too
 *   --only-read    doesn't ask to become the network's commissioner first
 *   --no-goodbye   leaves without closing the connection, as SmartThings does
 *
 * Prints the fields of the network, and those of a change that is waiting to happen, if there is one. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/timing.h>

#include "../src/dataset.h"

#define EXIT_REFUSED 3

struct client {
    mbedtls_net_context net;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
    mbedtls_ssl_config config;
    mbedtls_ssl_context ssl;
    mbedtls_timing_delay_context timer;
    uint16_t message_id;
};

static int check(int result, const char *what)
{
    if (result < 0) {
        fprintf(stderr, "thread-fetch: %s failed (-0x%04x)\n", what, (unsigned) -result);
        exit(EXIT_REFUSED);
    }
    return result;
}

static void connect_with_code(struct client *c, const char *address, const char *port, const char *code)
{
    static const int ciphersuites[] = {MBEDTLS_TLS_ECJPAKE_WITH_AES_128_CCM_8, 0};
    mbedtls_net_init(&c->net);
    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->rng);
    mbedtls_ssl_config_init(&c->config);
    mbedtls_ssl_init(&c->ssl);
    check(mbedtls_ctr_drbg_seed(&c->rng, mbedtls_entropy_func, &c->entropy, NULL, 0), "random numbers");
    check(mbedtls_net_connect(&c->net, address, port, MBEDTLS_NET_PROTO_UDP), "connecting");
    check(mbedtls_ssl_config_defaults(&c->config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT),
          "setup");
    mbedtls_ssl_conf_rng(&c->config, mbedtls_ctr_drbg_random, &c->rng);
    mbedtls_ssl_conf_authmode(&c->config, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_ciphersuites(&c->config, ciphersuites);
    mbedtls_ssl_conf_max_tls_version(&c->config, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_handshake_timeout(&c->config, 500, 2000);
    mbedtls_ssl_conf_read_timeout(&c->config, 5000);
    check(mbedtls_ssl_setup(&c->ssl, &c->config), "setup");
    check(mbedtls_ssl_set_hs_ecjpake_password(&c->ssl, (const unsigned char *) code, strlen(code)), "the code");
    mbedtls_ssl_set_bio(&c->ssl, &c->net, mbedtls_net_send, NULL, mbedtls_net_recv_timeout);
    mbedtls_ssl_set_timer_cb(&c->ssl, &c->timer, mbedtls_timing_set_delay, mbedtls_timing_get_delay);
    int error;
    do {
        error = mbedtls_ssl_handshake(&c->ssl);
    } while (error == MBEDTLS_ERR_SSL_WANT_READ); /* a repeated datagram was skipped */
    check(error, "the handshake (wrong or used code?)");
}

/* Sends a POST to c/<name> and returns the reply's payload. */
static size_t request(struct client *c, const char *name, const uint8_t *payload, size_t n, uint8_t *reply, size_t cap)
{
    uint8_t message[128] = {0x41, 0x02, (uint8_t) (c->message_id >> 8), (uint8_t) c->message_id, 0x5a, 0xb1, 'c', 0x02};
    size_t len = 8;
    c->message_id++;
    memcpy(message + len, name, 2);
    len += 2;
    if (n > 0) {
        message[len++] = 0xff;
        memcpy(message + len, payload, n);
        len += n;
    }
    check(mbedtls_ssl_write(&c->ssl, message, len), "sending");
    int got;
    do {
        got = mbedtls_ssl_read(&c->ssl, reply, cap);
    } while (got == MBEDTLS_ERR_SSL_WANT_READ);
    check(got, "reading the reply");
    if (got < 5 || reply[1] != 0x44 || reply[4] != 0x5a) {
        fprintf(stderr, "thread-fetch: c/%s was refused\n", name);
        exit(EXIT_REFUSED);
    }
    size_t used = got > 6 && reply[5] == 0xff ? (size_t) got - 6 : 0;
    memmove(reply, reply + 6, used);
    return used;
}

static void print_fields(const char *prefix, const uint8_t *data, size_t len, bool reveal)
{
    for (size_t i = 0; i + 2 <= len && i + 2 + data[i + 1] <= len; i += 2 + (size_t) data[i + 1]) {
        bool secret = data[i] == TLV_NETWORK_KEY || data[i] == TLV_PSKC;
        printf("%sfield %u (%u bytes): ", prefix, data[i], data[i + 1]);
        for (size_t k = 0; k < data[i + 1]; k++) {
            if (secret && !reveal) {
                fputs("**", stdout);
            } else {
                printf("%02x", data[i + 2 + k]);
            }
        }
        putchar('\n');
    }
}

int main(int argc, char **argv)
{
    static struct client c;
    bool reveal = false, only_read = false, goodbye = true, understood = argc >= 3;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--reveal") == 0) {
            reveal = true;
        } else if (strcmp(argv[i], "--only-read") == 0) {
            only_read = true;
        } else if (strcmp(argv[i], "--no-goodbye") == 0) {
            goodbye = false;
        } else {
            understood = false;
        }
    }
    char code[32] = "";
    if (!understood || fgets(code, sizeof(code), stdin) == NULL) {
        fputs("Usage: echo CODE | thread-fetch ADDRESS PORT [--reveal] [--only-read] [--no-goodbye]\n", stderr);
        return 2;
    }
    code[strcspn(code, "\r\n")] = '\0';

    uint8_t reply[1024];
    size_t n = 0;
    const uint8_t petition[] = {TLV_COMMISSIONER_ID, 12, 't', 'h', 'r', 'e', 'a', 'd', '-', 'f', 'e', 't', 'c', 'h'};
    connect_with_code(&c, argv[1], argv[2], code);
    size_t len;
    if (!only_read) {
        len = request(&c, "cp", petition, sizeof(petition), reply, sizeof(reply));
        const uint8_t *state = tlv_find(reply, len, TLV_STATE, &n);
        if (state == NULL || n != 1 || *state != 1) {
            fputs("thread-fetch: not accepted as commissioner\n", stderr);
            return EXIT_REFUSED;
        }
    }
    len = request(&c, "ag", NULL, 0, reply, sizeof(reply));
    print_fields("", reply, len, reveal);
    size_t waiting = request(&c, "pg", NULL, 0, reply, sizeof(reply));
    print_fields("waiting ", reply, waiting, reveal);
    if (goodbye) {
        mbedtls_ssl_close_notify(&c.ssl);
    }
    return len > 0 ? 0 : EXIT_REFUSED;
}
