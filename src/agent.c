#include "agent.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* CoAP (RFC 7252). */
#define TYPE_CON 0
#define TYPE_NON 1
#define TYPE_ACK 2
#define CODE_POST 0x02
#define CODE_CHANGED 0x44
#define CODE_NOT_FOUND 0x84
#define CODE_NOT_ALLOWED 0x85
#define OPTION_URI_PATH 11
#define PAYLOAD_MARKER 0xff

#define STATE_ACCEPT 0x01
#define STATE_REJECT 0xff

struct request {
    uint8_t type, code;
    uint16_t message_id;
    const uint8_t *token;
    size_t token_len;
    char path[16];
    const uint8_t *payload;
    size_t payload_len;
};

/* Reads an option's delta or length, which may continue in one or two extra bytes. */
static bool read_extended(const uint8_t *data, size_t len, size_t *i, size_t nibble, size_t *value)
{
    if (nibble < 13) {
        *value = nibble;
        return true;
    }
    size_t extra = nibble == 13 ? 1 : 2;
    if (nibble == 15 || extra > len - *i) {
        return false;
    }
    *value = extra == 1 ? 13u + data[*i] : 269u + ((size_t) data[*i] << 8 | data[*i + 1]);
    *i += extra;
    return true;
}

static bool append_path(struct request *req, const uint8_t *segment, size_t n)
{
    size_t used = strlen(req->path);
    size_t slash = used > 0 ? 1 : 0;
    if (memchr(segment, '\0', n) != NULL) {
        return false;
    }
    if (n >= sizeof(req->path) - used - slash) {
        /* Longer than any path we know: keep it unknown instead of cutting it. */
        strcpy(req->path, "?");
        return true;
    }
    if (slash) {
        req->path[used] = '/';
    }
    memcpy(req->path + used + slash, segment, n);
    req->path[used + slash + n] = '\0';
    return true;
}

static bool parse(struct request *req, const uint8_t *data, size_t len)
{
    memset(req, 0, sizeof(*req));
    if (len < 4 || data[0] >> 6 != 1) {
        return false;
    }
    req->type = data[0] >> 4 & 3;
    req->code = data[1];
    req->message_id = (uint16_t) (data[2] << 8 | data[3]);
    req->token = data + 4;
    req->token_len = data[0] & 0x0f;
    if (req->token_len > 8 || req->token_len > len - 4) {
        return false;
    }
    size_t option = 0;
    for (size_t i = 4 + req->token_len; i < len;) {
        uint8_t head = data[i++];
        if (head == PAYLOAD_MARKER) {
            req->payload = data + i;
            req->payload_len = len - i;
            return req->payload_len > 0;
        }
        size_t delta, size;
        if (!read_extended(data, len, &i, head >> 4, &delta) || !read_extended(data, len, &i, head & 0x0f, &size) ||
            size > len - i) {
            return false;
        }
        option += delta;
        if (option == OPTION_URI_PATH && !append_path(req, data + i, size)) {
            return false;
        }
        i += size;
    }
    return true;
}

static size_t put_tlv(uint8_t *out, uint8_t type, const void *value, size_t n)
{
    out[0] = type;
    out[1] = (uint8_t) n;
    memcpy(out + 2, value, n);
    return 2 + n;
}

static size_t put_session(const struct agent *agent, uint8_t *out)
{
    uint8_t id[2] = {(uint8_t) (agent->session_id >> 8), (uint8_t) agent->session_id};
    return put_tlv(out, TLV_COMMISSIONER_SESSION_ID, id, sizeof(id));
}

static size_t put_state(uint8_t *out, uint8_t state)
{
    return put_tlv(out, TLV_STATE, &state, 1);
}

/* c/cp: "may I be the commissioner?" There is only one session, so always yes. */
static size_t answer_petition(const struct agent *agent, const struct request *req, uint8_t *out)
{
    size_t n = 0;
    const uint8_t *id = tlv_find(req->payload, req->payload_len, TLV_COMMISSIONER_ID, &n);
    if (id == NULL || n > 64) {
        return put_state(out, STATE_REJECT);
    }
    size_t used = put_state(out, STATE_ACCEPT);
    used += put_tlv(out + used, TLV_COMMISSIONER_ID, id, n);
    return used + put_session(agent, out + used);
}

/* c/ca: "I'm still here", or "I'm leaving" when the state isn't Accept. */
static size_t answer_keep_alive(struct agent *agent, const struct request *req, uint8_t *out)
{
    size_t n = 0;
    const uint8_t *state = tlv_find(req->payload, req->payload_len, TLV_STATE, &n);
    if (state != NULL && n == 1 && *state == STATE_ACCEPT) {
        return put_state(out, STATE_ACCEPT);
    }
    agent->finished = true;
    return put_state(out, STATE_REJECT);
}

/* c/ag: the reason for all of this. */
static size_t answer_active_get(struct agent *agent, const struct request *req, uint8_t *out, size_t cap)
{
    size_t n = 0;
    const uint8_t *wanted = tlv_find(req->payload, req->payload_len, TLV_GET, &n);
    size_t used = dataset_select(agent->dataset, n > 0 ? wanted : NULL, n, out, cap);
    agent->dataset_sent = agent->dataset_sent || tlv_find(out, used, TLV_NETWORK_KEY, &n) != NULL;
    return used;
}

static bool parse_request(struct request *req, const uint8_t *data, size_t len)
{
    /* Anything else is damaged, an acknowledgement, or an answer. */
    return parse(req, data, len) && req->type <= TYPE_NON && req->code != 0 && req->code >> 5 == 0;
}

static size_t answer(struct agent *agent, const struct request *request, uint8_t *reply, size_t reply_cap)
{
    const struct request req = *request;
    size_t head = 4 + req.token_len;
    uint8_t *payload = reply + head + 1;
    size_t cap = reply_cap - head - 1;
    size_t used = 0;
    uint8_t code = CODE_CHANGED;

    if (req.code != CODE_POST) {
        code = CODE_NOT_ALLOWED;
    } else if (strcmp(req.path, "c/cp") == 0) {
        used = answer_petition(agent, &req, payload);
    } else if (strcmp(req.path, "c/ca") == 0) {
        used = answer_keep_alive(agent, &req, payload);
    } else if (strcmp(req.path, "c/ag") == 0) {
        used = answer_active_get(agent, &req, payload, cap);
    } else if (strcmp(req.path, "c/cg") == 0) {
        used = put_session(agent, payload);
    } else if (strcmp(req.path, "c/cs") == 0) {
        /* Which new devices may join. Accepted and ignored: this program has no radio. */
        used = put_state(payload, STATE_ACCEPT);
    } else if (strcmp(req.path, "c/pg") != 0) { /* pending dataset: there is none, so an empty answer */
        code = CODE_NOT_FOUND;                  /* everything that would change the network ends up here */
    }

    bool confirmable = req.type == TYPE_CON;
    uint16_t message_id = confirmable ? req.message_id : agent->next_message_id++;
    reply[0] = (uint8_t) (1 << 6 | (confirmable ? TYPE_ACK : TYPE_NON) << 4 | req.token_len);
    reply[1] = code;
    reply[2] = (uint8_t) (message_id >> 8);
    reply[3] = (uint8_t) message_id;
    memcpy(reply + 4, req.token, req.token_len);
    if (used == 0) {
        return head;
    }
    reply[head] = PAYLOAD_MARKER;
    return head + 1 + used;
}

/* c/ut: a message for a device inside the Thread network, mostly its leader. A border router passes it
 * on by radio. We answer it ourselves and send that back the way a border router would, as c/ur. */
static size_t answer_proxied(struct agent *agent, const struct request *outer, uint8_t *reply)
{
    static const uint8_t head[] = {1 << 6 | TYPE_NON << 4, CODE_POST, 0, 0, 0xb1, 'c', 0x02, 'u', 'r', PAYLOAD_MARKER};
    size_t address_len = 0, udp_len = 0;
    const uint8_t *address = tlv_find(outer->payload, outer->payload_len, TLV_IPV6_ADDRESS, &address_len);
    const uint8_t *udp = tlv_find(outer->payload, outer->payload_len, TLV_UDP_ENCAPSULATION, &udp_len);
    struct request inner;
    if (address == NULL || address_len != 16 || udp == NULL || udp_len < 4 ||
        !parse_request(&inner, udp + 4, udp_len - 4)) {
        return 0;
    }

    memcpy(reply, head, sizeof(head));
    reply[2] = (uint8_t) (agent->next_message_id >> 8);
    reply[3] = (uint8_t) agent->next_message_id++;
    size_t used = sizeof(head) + put_tlv(reply + sizeof(head), TLV_IPV6_ADDRESS, address, address_len);

    uint8_t *encapsulated = reply + used;
    size_t n = 4 + answer(agent, &inner, encapsulated + 8, AGENT_REPLY_MAX - used - 8);
    encapsulated[0] = TLV_UDP_ENCAPSULATION;
    encapsulated[1] = TLV_EXTENDED;
    encapsulated[2] = (uint8_t) (n >> 8);
    encapsulated[3] = (uint8_t) n;
    memcpy(encapsulated + 4, udp + 2, 2); /* the ports, swapped */
    memcpy(encapsulated + 6, udp, 2);
    return used + 4 + n;
}

size_t agent_handle(struct agent *agent, const uint8_t *request, size_t len, uint8_t reply[AGENT_REPLY_MAX])
{
    struct request req;
    if (!parse_request(&req, request, len)) {
        return 0;
    }
    if (req.code == CODE_POST && strcmp(req.path, "c/ut") == 0) {
        return answer_proxied(agent, &req, reply);
    }
    return answer(agent, &req, reply, AGENT_REPLY_MAX);
}

static void append(char *text, size_t cap, const char *format, ...)
{
    size_t used = strlen(text);
    va_list args;
    va_start(args, format);
    vsnprintf(text + used, cap - used, format, args);
    va_end(args);
}

static void append_message(char *text, size_t cap, const uint8_t *message, size_t len, bool inner)
{
    struct request msg;
    if (!parse(&msg, message, len)) {
        append(text, cap, "unreadable, %zu bytes", len);
        return;
    }
    if (msg.code == CODE_POST) {
        append(text, cap, "POST ");
    } else {
        append(text, cap, "%u.%02u ", msg.code >> 5, msg.code & 31);
    }
    for (const char *c = msg.path; *c != '\0'; c++) {
        append(text, cap, "%c", *c > ' ' && *c <= '~' ? *c : '?');
    }
    append(text, cap, "[");
    for (size_t i = 0; i + 2 <= msg.payload_len;) {
        uint8_t type = msg.payload[i];
        size_t n = 0;
        const uint8_t *value = tlv_find(msg.payload + i, msg.payload_len - i, type, &n);
        if (value == NULL) {
            append(text, cap, "%sdamaged", i > 0 ? " " : "");
            break;
        }
        append(text, cap, "%s%u", i > 0 ? " " : "", type);
        for (size_t k = 0; type == TLV_GET && k < n; k++) {
            append(text, cap, "%c%u", k == 0 ? ':' : ',', value[k]); /* the fields it asks for */
        }
        if (type == TLV_STATE && n == 1) {
            append(text, cap, ":%s", value[0] == STATE_ACCEPT ? "accept" : value[0] == STATE_REJECT ? "reject" : "?");
        }
        if (type == TLV_UDP_ENCAPSULATION && n > 4 && !inner) {
            append(text, cap, "(");
            append_message(text, cap, value + 4, n - 4, true);
            append(text, cap, ")");
        }
        i = (size_t) (value - msg.payload) + n;
    }
    append(text, cap, "]");
}

void agent_describe(const uint8_t *message, size_t len, char *text, size_t cap)
{
    text[0] = '\0';
    append_message(text, cap, message, len, false);
}
