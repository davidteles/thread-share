#include "share.h"

#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/ssl_cookie.h>
#include <mbedtls/timing.h>

#include "agent.h"
#include "announce.h"
#include "passcode.h"
#include "udp.h"

#define DATAGRAM_MAX 1500
#define DTLS_MTU 1200
#define HANDSHAKE_MS 15000 /* a stuck device frees the line for the next one */
#define IDLE_MS 50000      /* same as OpenThread's border agent */
#define LEFT_MS 10000      /* it has the network, and some devices leave without a goodbye */

struct share {
    enum share_state state;
    struct dataset dataset;
    char code[PASSCODE_LEN + 1];
    int64_t expires_at, session_deadline;
    unsigned wrong_codes;

    void (*log)(void *context, const char *line);
    void *log_context;
    int64_t started_at;
    unsigned devices; /* how many connections were tried, to tell them apart in the log */

    struct udp udp;
    struct announce *announce;
    bool announced;
    struct agent agent;

    /* The device being talked to, and its datagram waiting to be read. */
    bool has_peer;
    struct udp_path peer;
    uint8_t datagram[DATAGRAM_MAX];
    size_t datagram_len;

    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
    mbedtls_ssl_cookie_ctx cookies;
    mbedtls_ssl_config config;
    mbedtls_ssl_context ssl;
    mbedtls_timing_delay_context timer;
};

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t earlier(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

__attribute__((format(printf, 2, 3))) static void note(struct share *share, const char *format, ...)
{
    if (share->log == NULL) {
        return;
    }
    char line[400];
    int64_t ms = now_ms() - share->started_at;
    int used = snprintf(line, sizeof(line), "%4d.%03d  ", (int) (ms / 1000), (int) (ms % 1000));
    va_list args;
    va_start(args, format);
    vsnprintf(line + used, sizeof(line) - (size_t) used, format, args);
    va_end(args);
    share->log(share->log_context, line);
}

static void note_datagram(struct share *share, const char *direction, const uint8_t *data, size_t len)
{
    /* The start of a DTLS record isn't secret: its kind, and before encryption also the step. */
    static const char *const steps[] = {[1] = "ClientHello", [2] = "ServerHello", [3] = "HelloVerifyRequest",
                                        [12] = "ServerKeyExchange", [14] = "ServerHelloDone",
                                        [16] = "ClientKeyExchange"};
    const char *what = "not DTLS";
    if (len > 13 && data[1] == 0xfe) {
        bool encrypted = data[3] != 0 || data[4] != 0;
        size_t step = data[13];
        what = data[0] == 20                                                             ? "ChangeCipherSpec"
               : data[0] == 21                                                           ? "alert"
               : data[0] == 23                                                           ? "message"
               : data[0] != 22                                                           ? "unknown record"
               : encrypted                                                               ? "Finished"
               : step < sizeof(steps) / sizeof(steps[0]) && steps[step] != NULL ? steps[step]
                                                                                         : "other handshake step";
    }
    note(share, "device %u: %s %zu bytes (%s)", share->devices, direction, len, what);
}

static int send_datagram(void *context, const unsigned char *buf, size_t len)
{
    struct share *share = context;
    note_datagram(share, "sent", buf, len);
    /* A lost datagram is normal on UDP: DTLS sends it again. */
    if (udp_send(&share->udp, &share->peer, buf, len) != 0) {
        note(share, "device %u: sending failed: %s", share->devices, strerror(errno));
    }
    return (int) len;
}

static int receive_datagram(void *context, unsigned char *buf, size_t cap)
{
    struct share *share = context;
    size_t n = share->datagram_len;
    if (n == 0) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    share->datagram_len = 0;
    if (n > cap) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    memcpy(buf, share->datagram, n);
    return (int) n;
}

/* Forgets the current device and gets ready for the next one. */
static int listen_again(struct share *share)
{
    share->has_peer = false;
    share->datagram_len = 0;
    int error = mbedtls_ssl_session_reset(&share->ssl);
    return error != 0 ? error
                      : mbedtls_ssl_set_hs_ecjpake_password(&share->ssl, (const unsigned char *) share->code,
                                                            PASSCODE_LEN);
}

static const char *set_up_dtls(struct share *share)
{
    static const int ciphersuites[] = {MBEDTLS_TLS_ECJPAKE_WITH_AES_128_CCM_8, 0};
    if (mbedtls_ssl_config_defaults(&share->config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0 ||
        mbedtls_ssl_cookie_setup(&share->cookies, mbedtls_ctr_drbg_random, &share->rng) != 0) {
        return "the encrypted connection could not be prepared";
    }
    mbedtls_ssl_conf_rng(&share->config, mbedtls_ctr_drbg_random, &share->rng);
    mbedtls_ssl_conf_ciphersuites(&share->config, ciphersuites);
    mbedtls_ssl_conf_min_tls_version(&share->config, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&share->config, MBEDTLS_SSL_VERSION_TLS1_2);
    /* Makes a device prove it can receive at its address before any real work is done for it. */
    mbedtls_ssl_conf_dtls_cookies(&share->config, mbedtls_ssl_cookie_write, mbedtls_ssl_cookie_check,
                                  &share->cookies);
    if (mbedtls_ssl_setup(&share->ssl, &share->config) != 0) {
        return "the encrypted connection could not be prepared";
    }
    mbedtls_ssl_set_mtu(&share->ssl, DTLS_MTU);
    mbedtls_ssl_set_bio(&share->ssl, share, send_datagram, receive_datagram, NULL);
    mbedtls_ssl_set_timer_cb(&share->ssl, &share->timer, mbedtls_timing_set_delay, mbedtls_timing_get_delay);
    return listen_again(share) != 0 ? "the encrypted connection could not be prepared" : NULL;
}

static const char *set_up(struct share *share, const struct share_options *options)
{
    unsigned char id[2];
    if (mbedtls_ctr_drbg_seed(&share->rng, mbedtls_entropy_func, &share->entropy, NULL, 0) != 0 ||
        mbedtls_ctr_drbg_random(&share->rng, id, sizeof(id)) != 0 ||
        passcode_generate(share->code, mbedtls_ctr_drbg_random, &share->rng) != 0) {
        return "no secure random numbers";
    }
    share->agent.dataset = &share->dataset;
    share->agent.session_id = (uint16_t) (id[0] << 8 | id[1]);

    const char *error = set_up_dtls(share);
    if (error != NULL) {
        return error;
    }
    if (options->port != 0 && udp_open(&share->udp, options->port) != 0) {
        return "that port is in use";
    }
    if (options->port == 0 && udp_open(&share->udp, SHARE_PORT) != 0 && udp_open(&share->udp, 0) != 0) {
        return "no network connection could be opened";
    }
    if (options->hidden) {
        return NULL;
    }
    char name[64]; /* the longest name mDNS allows is 63 bytes */
    if (options->service_name != NULL) {
        snprintf(name, sizeof(name), "%s", options->service_name);
    } else {
        char network[17];
        dataset_name(&share->dataset, network, sizeof(network));
        snprintf(name, sizeof(name), "%s (Thread Share)", network);
    }
    share->announce = announce_start(name, share->udp.port);
    return share->announce == NULL ? "the code could not be announced on the network (mDNS)" : NULL;
}

struct share *share_start(const struct dataset *ds, const struct share_options *options, const char **error)
{
    static const struct share_options defaults;
    options = options != NULL ? options : &defaults;
    unsigned seconds = options->seconds != 0 ? options->seconds : SHARE_DEFAULT_SECONDS;
    if (seconds > SHARE_MAX_SECONDS) {
        *error = "a code can work for 600 seconds at most";
        return NULL;
    }
    struct share *share = calloc(1, sizeof(*share));
    if (share == NULL) {
        *error = "out of memory";
        return NULL;
    }
    share->dataset = *ds;
    const uint64_t version = dataset_version(ds);
    if (options->renew) {
        dataset_renew(&share->dataset, (uint64_t) time(NULL));
    }
    share->log = options->log;
    share->log_context = options->log_context;
    share->started_at = now_ms();
    share->udp.fd4 = share->udp.fd6 = -1;
    mbedtls_entropy_init(&share->entropy);
    mbedtls_ctr_drbg_init(&share->rng);
    mbedtls_ssl_cookie_init(&share->cookies);
    mbedtls_ssl_config_init(&share->config);
    mbedtls_ssl_init(&share->ssl);
    *error = set_up(share, options);
    if (*error != NULL) {
        note(share, "can't start: %s", *error);
        share_stop(share);
        return NULL;
    }
    share->expires_at = now_ms() + (int64_t) seconds * 1000;
    note(share, "the network's version is %s%s", version == 0 ? "0" : version < 1000000000 ? "a number" : "a date",
         options->renew ? ", handed out with a new one" : "");
    note(share, "ready: %u seconds, port %u, IPv4 %s, IPv6 %s, announcement %s, network on channel %d with %zu bytes",
         seconds, share->udp.port, share->udp.fd4 >= 0 ? "yes" : "no", share->udp.fd6 >= 0 ? "yes" : "no",
         options->hidden ? "off" : options->service_name != NULL ? "with its own name" : "on",
         dataset_channel(&share->dataset), share->dataset.len);
    return share;
}

void share_stop(struct share *share)
{
    if (share == NULL) {
        return;
    }
    if (share->state == SHARE_CONNECTED) {
        mbedtls_ssl_close_notify(&share->ssl);
    }
    note(share, "stopped");
    announce_stop(share->announce);
    udp_close(&share->udp);
    mbedtls_ssl_free(&share->ssl);
    mbedtls_ssl_config_free(&share->config);
    mbedtls_ssl_cookie_free(&share->cookies);
    mbedtls_ctr_drbg_free(&share->rng);
    mbedtls_entropy_free(&share->entropy);
    mbedtls_platform_zeroize(share, sizeof(*share)); /* the network key and the code */
    free(share);
}

/* A code works for one session, whatever happened in it. */
static void end_session(struct share *share)
{
    mbedtls_ssl_close_notify(&share->ssl);
    share->has_peer = false;
    share->state = share->agent.dataset_sent ? SHARE_DONE : SHARE_INTERRUPTED;
}

static void continue_session(struct share *share)
{
    uint8_t request[DATAGRAM_MAX], reply[AGENT_REPLY_MAX];
    for (;;) {
        int n = mbedtls_ssl_read(&share->ssl, request, sizeof(request));
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            return;
        }
        if (n <= 0) {
            note(share, "device %u: closed the connection (-0x%04x)", share->devices, (unsigned) -n);
            end_session(share);
            return;
        }
        size_t len = agent_handle(&share->agent, request, (size_t) n, reply);
        share->session_deadline = now_ms() + (share->agent.dataset_sent ? LEFT_MS : IDLE_MS);
        char text[300];
        agent_describe(request, (size_t) n, text, sizeof(text));
        note(share, "device %u: asked  %s", share->devices, text);
        if (len > 0) {
            agent_describe(reply, len, text, sizeof(text));
            note(share, "device %u: answer %s", share->devices, text);
        }
        if (len > 0 && mbedtls_ssl_write(&share->ssl, reply, len) < 0) {
            note(share, "device %u: the answer could not be sent", share->devices);
            end_session(share);
            return;
        }
        if (share->agent.finished) {
            end_session(share);
            return;
        }
    }
}

static void continue_handshake(struct share *share)
{
    int error = mbedtls_ssl_handshake(&share->ssl);
    if (error == 0) {
        note(share, "device %u: the code is right", share->devices);
        share->state = SHARE_CONNECTED;
        share->session_deadline = now_ms() + IDLE_MS;
        continue_session(share);
        return;
    }
    /* Every connection starts with a check that the device can receive at its address. After that,
     * only a device with a wrong code fails. */
    bool address_checked = error != MBEDTLS_ERR_SSL_HELLO_VERIFY_REQUIRED &&
                           share->ssl.MBEDTLS_PRIVATE(state) > MBEDTLS_SSL_CLIENT_HELLO;
    if (error == MBEDTLS_ERR_SSL_WANT_READ && address_checked) {
        return; /* going well, more to come */
    }
    if (error != MBEDTLS_ERR_SSL_HELLO_VERIFY_REQUIRED && error != MBEDTLS_ERR_SSL_WANT_READ) {
        note(share, "device %u: refused (-0x%04x), %s", share->devices, (unsigned) -error,
             address_checked ? "counted as a wrong code" : "it can't talk to us this way");
    }
    if (address_checked && ++share->wrong_codes >= SHARE_MAX_WRONG_CODES) {
        share->state = SHARE_LOCKED;
        return;
    }
    if (listen_again(share) != 0) {
        share->state = SHARE_FAILED;
    }
}

/* Some devices start over without closing their connection, although they have the network. The same
 * device may do that until the session ends, and needs the code again. */
static bool may_talk(const struct share *share, const struct udp_path *from, const uint8_t *datagram, size_t len)
{
    if (!share->agent.dataset_sent) {
        return !share->has_peer || udp_same_peer(from, &share->peer);
    }
    bool client_hello =
        len > 13 && datagram[0] == MBEDTLS_SSL_MSG_HANDSHAKE && datagram[13] == MBEDTLS_SSL_HS_CLIENT_HELLO;
    return udp_same_peer(from, &share->peer) || (client_hello && udp_same_address(from, &share->peer));
}

static void continue_with_peer(struct share *share)
{
    if (mbedtls_ssl_is_handshake_over(&share->ssl)) {
        continue_session(share);
    } else {
        continue_handshake(share);
    }
}

static void read_datagrams(struct share *share)
{
    uint8_t datagram[DATAGRAM_MAX];
    struct udp_path from;
    const enum share_state before = share->state;
    /* Stops at every change, so that the caller sees each state, even when it's slow. The limit keeps a
     * flood of datagrams from blocking the clock. */
    for (int i = 0; i < 32 && share->state == before; i++) {
        ssize_t n = udp_receive(&share->udp, datagram, sizeof(datagram), &from);
        if (n < 0) {
            return;
        }
        if (n == 0) {
            continue;
        }
        if (!may_talk(share, &from, datagram, (size_t) n)) {
            note(share, "another device sent %zd bytes; one at a time", n);
            continue;
        }
        if (share->has_peer && !udp_same_peer(&from, &share->peer)) {
            note(share, "device %u: starts over", share->devices);
            if (listen_again(share) != 0) {
                share->state = SHARE_FAILED;
                return;
            }
        }
        if (!share->has_peer) {
            uint8_t id[18];
            if (!udp_same_peer(&from, &share->peer)) {
                share->devices++;
                note(share, "device %u: first contact, over %s", share->devices,
                     from.peer.any.sa_family == AF_INET6 ? "IPv6" : "IPv4");
            }
            share->has_peer = true;
            share->peer = from;
            share->session_deadline = now_ms() + HANDSHAKE_MS;
            if (mbedtls_ssl_set_client_transport_id(&share->ssl, id, udp_peer_id(&from, id)) != 0) {
                share->state = SHARE_FAILED;
                return;
            }
        }
        note_datagram(share, "received", datagram, (size_t) n);
        memcpy(share->datagram, datagram, (size_t) n);
        share->datagram_len = (size_t) n;
        continue_with_peer(share);
    }
}

static void check_clock(struct share *share)
{
    if (share->state == SHARE_CONNECTED) {
        if (now_ms() >= share->session_deadline) {
            note(share, "device %u: %s", share->devices,
                 share->agent.dataset_sent ? "has the network and went silent" : "silent for too long");
            end_session(share);
        }
    } else if (now_ms() >= share->expires_at) {
        share->state = SHARE_EXPIRED;
    } else if (share->has_peer) {
        if (now_ms() < share->session_deadline) {
            continue_with_peer(share); /* sends again what got lost */
        } else {
            note(share, "device %u: silent for too long, free for the next one", share->devices);
            if (listen_again(share) != 0) {
                share->state = SHARE_FAILED;
            }
        }
    }
}

enum share_state share_step(struct share *share, int wait_ms)
{
    if (share_is_over(share->state)) {
        return share->state;
    }
    const enum share_state before = share->state;
    int64_t wait = earlier(wait_ms, 100); /* DTLS resends and countdowns need a regular look */
    struct pollfd fds[3] = {{.fd = share->udp.fd4, .events = POLLIN},
                            {.fd = share->udp.fd6, .events = POLLIN},
                            {.fd = share->announce != NULL ? announce_fd(share->announce) : -1, .events = POLLIN}};
    if (poll(fds, 3, (int) wait) > 0) {
        if (fds[2].revents != 0) {
            bool well = announce_step(share->announce) == 0;
            if (!well || !share->announced) {
                note(share, "%s", well ? "announced on the network" : "the announcement failed (mDNS)");
            }
            share->announced = well;
            if (!well) {
                share->state = SHARE_FAILED;
                return share->state;
            }
        }
        read_datagrams(share);
    }
    if (!share_is_over(share->state)) {
        check_clock(share);
    }
    if (share->state != before) {
        static const char *const names[] = {"waiting", "connected", "done", "interrupted", "expired", "locked", "failed"};
        note(share, "state: %s", names[share->state]);
    }
    return share->state;
}

bool share_is_over(enum share_state state)
{
    return state != SHARE_WAITING && state != SHARE_CONNECTED;
}

const char *share_code(const struct share *share)
{
    return share->code;
}

uint16_t share_port(const struct share *share)
{
    return share->udp.port;
}

unsigned share_seconds_left(const struct share *share)
{
    int64_t left = share->expires_at - now_ms();
    return left > 0 ? (unsigned) ((left + 999) / 1000) : 0;
}

unsigned share_wrong_codes(const struct share *share)
{
    return share->wrong_codes;
}
