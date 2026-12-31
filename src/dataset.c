#include "dataset.h"

#include <ctype.h>
#include <string.h>

const uint8_t *tlv_find(const uint8_t *data, size_t len, uint8_t type, size_t *value_len)
{
    size_t i = 0;
    while (len - i >= 2) {
        uint8_t found = data[i];
        size_t n = data[i + 1];
        i += 2;
        if (n == TLV_EXTENDED) {
            if (len - i < 2) {
                return NULL;
            }
            n = (size_t) data[i] << 8 | data[i + 1];
            i += 2;
        }
        if (n > len - i) {
            return NULL;
        }
        if (found == type) {
            *value_len = n;
            return data + i;
        }
        i += n;
    }
    return NULL;
}

static bool is_well_formed(const struct dataset *ds)
{
    size_t i = 0;
    while (i < ds->len) {
        if (ds->len - i < 2 || (size_t) ds->bytes[i + 1] > ds->len - i - 2) {
            return false;
        }
        i += 2 + (size_t) ds->bytes[i + 1];
    }
    return true;
}

static const char *find_problem(const struct dataset *ds)
{
    /* Everything a new border router needs to join, with the sizes Thread allows. */
    static const struct {
        uint8_t type;
        uint8_t min, max;
        const char *problem;
    } required[] = {
        {TLV_CHANNEL, 3, 3, "the channel is missing or has the wrong size"},
        {TLV_PAN_ID, 2, 2, "the PAN ID is missing or has the wrong size"},
        {TLV_EXT_PAN_ID, 8, 8, "the extended PAN ID is missing or has the wrong size"},
        {TLV_NETWORK_NAME, 1, 16, "the network name is missing or has the wrong size"},
        {TLV_NETWORK_KEY, 16, 16, "the network key is missing or has the wrong size"},
        {TLV_MESH_LOCAL_PREFIX, 8, 8, "the mesh-local prefix is missing or has the wrong size"},
        {TLV_PSKC, 16, 16, "the PSKc is missing or has the wrong size"},
        {TLV_SECURITY_POLICY, 3, 4, "the security policy is missing or has the wrong size"},
        {TLV_ACTIVE_TIMESTAMP, 8, 8, "the active timestamp is missing or has the wrong size"},
    };
    if (!is_well_formed(ds)) {
        return "it is cut off or not a Thread dataset";
    }
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); i++) {
        size_t n = 0;
        if (tlv_find(ds->bytes, ds->len, required[i].type, &n) == NULL || n < required[i].min || n > required[i].max) {
            return required[i].problem;
        }
    }
    return NULL;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = (char) tolower((unsigned char) c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool dataset_from_hex(struct dataset *ds, const char *hex, const char **error)
{
    size_t nibbles = 0;
    memset(ds, 0, sizeof(*ds));
    for (; *hex != '\0'; hex++) {
        if (isspace((unsigned char) *hex)) {
            continue;
        }
        int digit = hex_digit(*hex);
        if (digit < 0) {
            *error = "it contains something other than the digits 0-9 and letters a-f";
            return false;
        }
        if (nibbles / 2 >= DATASET_MAX_LEN) {
            *error = "it is too long";
            return false;
        }
        ds->bytes[nibbles / 2] = (uint8_t) (ds->bytes[nibbles / 2] << 4 | digit);
        nibbles++;
    }
    if (nibbles == 0) {
        *error = "it is empty";
        return false;
    }
    if (nibbles % 2 != 0) {
        *error = "a character is missing";
        return false;
    }
    ds->len = nibbles / 2;
    *error = find_problem(ds);
    return *error == NULL;
}

size_t dataset_select(const struct dataset *ds, const uint8_t *wanted, size_t wanted_len, uint8_t *out, size_t out_cap)
{
    size_t used = 0;
    for (size_t i = 0; i < ds->len; i += 2 + (size_t) ds->bytes[i + 1]) {
        size_t size = 2 + (size_t) ds->bytes[i + 1];
        if (wanted != NULL && memchr(wanted, ds->bytes[i], wanted_len) == NULL) {
            continue;
        }
        if (size > out_cap - used) {
            break;
        }
        memcpy(out + used, ds->bytes + i, size);
        used += size;
    }
    return used;
}

/* The active timestamp: 48 bits of seconds, then 16 bits that nobody needs here. */
uint64_t dataset_version(const struct dataset *ds)
{
    size_t n = 0;
    const uint8_t *value = tlv_find(ds->bytes, ds->len, TLV_ACTIVE_TIMESTAMP, &n);
    uint64_t seconds = 0;
    for (size_t i = 0; value != NULL && n == 8 && i < 6; i++) {
        seconds = seconds << 8 | value[i];
    }
    return seconds;
}

void dataset_renew(struct dataset *ds, uint64_t now)
{
    size_t n = 0;
    const uint8_t *value = tlv_find(ds->bytes, ds->len, TLV_ACTIVE_TIMESTAMP, &n);
    uint64_t old = dataset_version(ds), seconds = now > old ? now : old + 1;
    if (value == NULL || n != 8) {
        return;
    }
    uint8_t *out = ds->bytes + (value - ds->bytes);
    for (size_t i = 0; i < 8; i++) {
        out[i] = i < 6 ? (uint8_t) (seconds >> (40 - 8 * i)) : 0;
    }
}

void dataset_name(const struct dataset *ds, char *out, size_t out_cap)
{
    size_t n = 0;
    const uint8_t *name = tlv_find(ds->bytes, ds->len, TLV_NETWORK_NAME, &n);
    size_t used = 0;
    for (; name != NULL && used < n && used + 1 < out_cap; used++) {
        /* Names are UTF-8: keep those bytes, drop control characters. */
        out[used] = name[used] < 0x20 || name[used] == 0x7f ? '?' : (char) name[used];
    }
    out[used] = '\0';
}

int dataset_channel(const struct dataset *ds)
{
    size_t n = 0;
    const uint8_t *channel = tlv_find(ds->bytes, ds->len, TLV_CHANNEL, &n);
    return channel != NULL && n == 3 ? channel[1] << 8 | channel[2] : 0;
}
