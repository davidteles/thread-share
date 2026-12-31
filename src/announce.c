#include "announce.h"

#include <arpa/inet.h>
#include <dns_sd.h>
#include <stdlib.h>

struct announce {
    DNSServiceRef service;
    DNSServiceErrorType error;
};

static void DNSSD_API on_registered(DNSServiceRef service, DNSServiceFlags flags, DNSServiceErrorType error,
                                    const char *name, const char *type, const char *domain, void *context)
{
    (void) service, (void) flags, (void) name, (void) type, (void) domain;
    ((struct announce *) context)->error = error;
}

struct announce *announce_start(const char *name, uint16_t port)
{
#ifndef __APPLE__
    setenv("AVAHI_COMPAT_NOWARN", "1", 0); /* else Avahi prints advice for programmers */
#endif
    struct announce *announce = calloc(1, sizeof(*announce));
    if (announce != NULL && DNSServiceRegister(&announce->service, 0, 0, name, "_meshcop-e._udp", NULL, NULL,
                                               htons(port), 0, NULL, on_registered, announce) != 0) {
        free(announce);
        return NULL;
    }
    return announce;
}

int announce_fd(const struct announce *announce)
{
    return DNSServiceRefSockFD(announce->service);
}

int announce_step(struct announce *announce)
{
    DNSServiceErrorType error = DNSServiceProcessResult(announce->service);
    return error != 0 || announce->error != 0 ? -1 : 0;
}

void announce_stop(struct announce *announce)
{
    if (announce != NULL) {
        DNSServiceRefDeallocate(announce->service);
        free(announce);
    }
}
