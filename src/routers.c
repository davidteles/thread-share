#include "routers.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "mdns.h"

#define MAX_ROUTERS 32

struct router {
    struct search *search;
    DNSServiceRef details;
    char name[64];
};

struct search {
    const uint8_t *extended_pan_id;
    struct router routers[MAX_ROUTERS];
    size_t count;
    const struct router *found;
};

static void DNSSD_API on_details(DNSServiceRef service, DNSServiceFlags flags, uint32_t interface,
                                 DNSServiceErrorType error, const char *full_name, const char *host, uint16_t port,
                                 uint16_t txt_len, const unsigned char *txt, void *context)
{
    (void) service, (void) flags, (void) interface, (void) full_name, (void) host, (void) port;
    struct router *router = context;
    uint8_t len = 0;
    const void *id = error == 0 ? TXTRecordGetValuePtr(txt_len, txt, "xp", &len) : NULL;
    if (id != NULL && len == 8 && memcmp(id, router->search->extended_pan_id, 8) == 0) {
        router->search->found = router;
    }
}

static void DNSSD_API on_router(DNSServiceRef service, DNSServiceFlags flags, uint32_t interface,
                                DNSServiceErrorType error, const char *name, const char *type, const char *domain,
                                void *context)
{
    (void) service;
    struct search *search = context;
    if (error != 0 || (flags & kDNSServiceFlagsAdd) == 0 || search->count == MAX_ROUTERS) {
        return;
    }
    struct router *router = &search->routers[search->count];
    router->search = search;
    snprintf(router->name, sizeof(router->name), "%s", name);
    if (DNSServiceResolve(&router->details, 0, interface, name, type, domain, on_details, router) == 0) {
        search->count++;
    }
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

bool routers_find(const uint8_t extended_pan_id[8], char *name, size_t cap, int wait_ms)
{
    struct search search = {.extended_pan_id = extended_pan_id};
    DNSServiceRef browser;
    mdns_prepare();
    if (DNSServiceBrowse(&browser, 0, 0, "_meshcop._udp", NULL, on_router, &search) != 0) {
        return false;
    }
    const int64_t end = now_ms() + wait_ms;
    bool well = true;
    for (int64_t left = wait_ms; well && search.found == NULL && left > 0; left = end - now_ms()) {
        DNSServiceRef services[MAX_ROUTERS + 1] = {browser};
        struct pollfd fds[MAX_ROUTERS + 1];
        const size_t count = search.count + 1;
        for (size_t i = 0; i < count; i++) {
            services[i] = i == 0 ? browser : search.routers[i - 1].details;
            fds[i] = (struct pollfd){.fd = DNSServiceRefSockFD(services[i]), .events = POLLIN};
        }
        if (poll(fds, (nfds_t) count, (int) left) > 0) {
            for (size_t i = 0; well && i < count; i++) {
                well = fds[i].revents == 0 || DNSServiceProcessResult(services[i]) == 0;
            }
        }
    }
    if (search.found != NULL) {
        snprintf(name, cap, "%s", search.found->name);
    }
    for (size_t i = 0; i < search.count; i++) {
        DNSServiceRefDeallocate(search.routers[i].details);
    }
    DNSServiceRefDeallocate(browser);
    return search.found != NULL;
}
