/* Announces the code's port on the home network (mDNS), only while the code works. */
#ifndef ANNOUNCE_H
#define ANNOUNCE_H

#include <stdint.h>

struct announce;

struct announce *announce_start(const char *name, uint16_t port);
int announce_fd(const struct announce *announce);
/* Call when the fd is readable. Returns 0 while all is well. */
int announce_step(struct announce *announce);
void announce_stop(struct announce *announce);

#endif
