/* Shares one Thread network with one device: shows a one-time code, waits for the device that knows it. */
#ifndef SHARE_H
#define SHARE_H

#include "dataset.h"

#define SHARE_PORT 46500 /* used when it is free, so that people can write a firewall rule */
#define SHARE_DEFAULT_SECONDS 300
#define SHARE_MAX_SECONDS 600
#define SHARE_MAX_WRONG_CODES 10

enum share_state {
    SHARE_WAITING,     /* nobody has used the code yet */
    SHARE_CONNECTED,   /* the code was right and the session is open */
    SHARE_HANDED_OVER, /* the device has the network, and the session is still open */
    SHARE_DONE,        /* the network was handed over and the session is over */
    SHARE_INTERRUPTED, /* the device left without asking for the network */
    SHARE_EXPIRED,     /* nobody used the code in time */
    SHARE_LOCKED,      /* too many wrong codes */
    SHARE_FAILED,      /* something broke on this computer */
};

struct share_options {
    unsigned seconds;         /* how long the code works; 0 means the default */
    uint16_t port;            /* 0 means SHARE_PORT, or any free one when that is taken */
    const char *service_name; /* the name of a border router of this network. SmartThings takes the network but
                               * doesn't join when the name is another one. NULL makes one from the network name */
    bool hidden;              /* don't announce on the network, for tests */
    bool renew;               /* hand the network out with a new version, see dataset_renew() */

    /* Gets a line for everything that happens, for bug reports. Lines never contain the code, the
     * network's name or keys, or anybody's address. */
    void (*log)(void *context, const char *line);
    void *log_context;
};

struct share;

/* Returns NULL and a reason in *error when it can't start. */
struct share *share_start(const struct dataset *ds, const struct share_options *options, const char **error);
void share_stop(struct share *share);

/* Handles network traffic for up to wait_ms and returns the state. Call it in a loop. */
enum share_state share_step(struct share *share, int wait_ms);
bool share_is_over(enum share_state state);

const char *share_code(const struct share *share);
uint16_t share_port(const struct share *share);
unsigned share_seconds_left(const struct share *share);
unsigned share_wrong_codes(const struct share *share);

#endif
