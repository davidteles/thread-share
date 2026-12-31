/* The Thread active operational dataset: a list of type-length-value fields. */
#ifndef DATASET_H
#define DATASET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DATASET_MAX_LEN 254
#define TLV_EXTENDED 255 /* this length means that the real one follows in two bytes */

enum tlv_type {
    TLV_CHANNEL = 0,
    TLV_PAN_ID = 1,
    TLV_EXT_PAN_ID = 2,
    TLV_NETWORK_NAME = 3,
    TLV_PSKC = 4,
    TLV_NETWORK_KEY = 5,
    TLV_MESH_LOCAL_PREFIX = 7,
    TLV_COMMISSIONER_ID = 10,
    TLV_COMMISSIONER_SESSION_ID = 11,
    TLV_SECURITY_POLICY = 12,
    TLV_GET = 13,
    TLV_ACTIVE_TIMESTAMP = 14,
    TLV_STATE = 16,
    TLV_UDP_ENCAPSULATION = 48,
    TLV_IPV6_ADDRESS = 49,
};

struct dataset {
    uint8_t bytes[DATASET_MAX_LEN];
    size_t len;
};

/* Returns the value of the first field of that type, or NULL. Safe on malformed input. */
const uint8_t *tlv_find(const uint8_t *data, size_t len, uint8_t type, size_t *value_len);

/* Reads hex text (spaces and line breaks allowed). On failure *error says why, never the content. */
bool dataset_from_hex(struct dataset *ds, const char *hex, const char **error);

/* Copies the fields listed in wanted, or all of them when wanted is NULL. */
size_t dataset_select(const struct dataset *ds, const uint8_t *wanted, size_t wanted_len, uint8_t *out,
                      size_t out_cap);

/* The network's version, in seconds: the newest version of a network's details wins. */
uint64_t dataset_version(const struct dataset *ds);

/* Raises the version to a time, or by one second when it's already past that. */
void dataset_renew(struct dataset *ds, uint64_t now);

/* Copies the network name with anything that isn't printable replaced. */
void dataset_name(const struct dataset *ds, char *out, size_t out_cap);
int dataset_channel(const struct dataset *ds);

#endif
