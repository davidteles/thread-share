/* mDNS, to find and announce border routers. It's part of macOS; on Linux, Avahi has the same functions. */
#ifndef MDNS_H
#define MDNS_H

#include <dns_sd.h>
#include <stdlib.h>

/* Call this before any other mDNS function. */
static inline void mdns_prepare(void)
{
#ifndef __APPLE__
    setenv("AVAHI_COMPAT_NOWARN", "1", 0); /* else Avahi prints advice for programmers */
#endif
}

#endif
