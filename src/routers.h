/* Finds border routers that are already on the home network. */
#ifndef ROUTERS_H
#define ROUTERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Looks for up to wait_ms for a border router of the network with this extended PAN ID, and copies the name it
 * has on the home network. That's the name to share the network under, see share_options.service_name. */
bool routers_find(const uint8_t extended_pan_id[8], char *name, size_t cap, int wait_ms);

#endif
