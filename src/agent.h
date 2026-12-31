/* Answers the few CoAP requests a Thread commissioner sends once the encrypted session is open. */
#ifndef AGENT_H
#define AGENT_H

#include "dataset.h"

#define AGENT_REPLY_MAX 512

struct agent {
    const struct dataset *dataset;
    uint16_t session_id;
    uint16_t next_message_id;
    bool dataset_sent;
    bool finished; /* the other side said it is done */
};

/* Builds the reply to one request. Returns its length, or 0 when nothing should be sent. */
size_t agent_handle(struct agent *agent, const uint8_t *request, size_t len, uint8_t reply[AGENT_REPLY_MAX]);

/* Describes a request or a reply for the log: what it is and which fields it has, not what they hold. */
void agent_describe(const uint8_t *message, size_t len, char *text, size_t cap);

#endif
