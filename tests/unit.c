/* Tests of the parts that need no network. Run with `make test`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/agent.h"
#include "../src/passcode.h"

static int checks, failures;

#define CHECK(condition)                                                    \
    do {                                                                    \
        checks++;                                                           \
        if (!(condition)) {                                                 \
            failures++;                                                     \
            printf("FAILED %s:%d: %s\n", __func__, __LINE__, #condition);   \
        }                                                                   \
    } while (0)

/* The example network from Espressif's article on Thread credential sharing. */
static const char example[] =
    "0e080000000000010000000300000e4a0300001535060004001fffe0020802784020fbd063770708fd2cc3b9f1fa5de90510c3d8"
    "c8cf8a427b13facf757d2bab1249030b4553502d42522d343736300102fc3004108001219ca519cdf7103bb5c814fbf3200c0402"
    "a0f7f8";

static struct dataset example_dataset(void)
{
    struct dataset ds;
    const char *error;
    if (!dataset_from_hex(&ds, example, &error)) {
        printf("the example dataset was refused: %s\n", error);
        exit(1);
    }
    return ds;
}

static int counting_random(void *ctx, unsigned char *buf, size_t n)
{
    unsigned char *next = ctx;
    for (size_t i = 0; i < n; i++) {
        buf[i] = (*next)++;
    }
    return 0;
}

static int broken_random(void *ctx, unsigned char *buf, size_t n)
{
    (void) ctx, (void) buf, (void) n;
    return -1;
}

static void test_passcode(void)
{
    char code[PASSCODE_LEN + 1];
    CHECK(passcode_check_digit("236", 3) == '3'); /* the standard Verhoeff example */
    CHECK(passcode_check_digit("12345", 5) == '1');
    CHECK(passcode_is_valid("119377114")); /* a code made by OpenThread */
    CHECK(!passcode_is_valid("119377115"));
    CHECK(!passcode_is_valid("11937711"));
    CHECK(!passcode_is_valid("1193771140"));
    CHECK(!passcode_is_valid("11937711x"));

    unsigned char next = 245; /* runs through 250-255, which must be skipped */
    CHECK(passcode_generate(code, counting_random, &next) == 0);
    CHECK(strncmp(code, "56789012", 8) == 0);
    CHECK(passcode_is_valid(code));
    CHECK(passcode_generate(code, broken_random, NULL) != 0);

    /* Any single wrong digit and any two swapped neighbors are noticed. */
    for (int i = 0; i < PASSCODE_LEN; i++) {
        char typo[] = "119377114";
        for (char d = '0'; d <= '9'; d++) {
            typo[i] = d;
            CHECK(passcode_is_valid(typo) == (d == "119377114"[i]));
        }
    }
    CHECK(!passcode_is_valid("193177114"));
    CHECK(!passcode_is_valid("119377141"));
}

static void test_dataset(void)
{
    struct dataset ds = example_dataset();
    const char *error = NULL;
    char name[17], hex[1024];
    dataset_name(&ds, name, sizeof(name));
    CHECK(strcmp(name, "ESP-BR-4760") == 0);
    CHECK(dataset_channel(&ds) == 14);
    CHECK(ds.len == sizeof(example) / 2);

    snprintf(hex, sizeof(hex), "  %.20s\r\n %s \n", example, example + 20);
    CHECK(dataset_from_hex(&ds, hex, &error));

    static const char *const refused[] = {"", " \n", "0", "zz", "0e08", "0e0800000000000100", "hello", "0x0e08"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        error = NULL;
        CHECK(!dataset_from_hex(&ds, refused[i], &error));
        CHECK(error != NULL);
    }
    memset(hex, 'a', sizeof(hex) - 1);
    hex[sizeof(hex) - 1] = '\0';
    CHECK(!dataset_from_hex(&ds, hex, &error) && strcmp(error, "it is too long") == 0);

    /* Cutting the dataset short anywhere is noticed. */
    for (size_t n = 0; n < sizeof(example) - 1; n++) {
        snprintf(hex, sizeof(hex), "%.*s", (int) n, example);
        CHECK(!dataset_from_hex(&ds, hex, &error));
    }

    /* Control characters in a name can't reach the terminal. */
    ds = example_dataset();
    size_t n;
    uint8_t *value = (uint8_t *) tlv_find(ds.bytes, ds.len, TLV_NETWORK_NAME, &n);
    value[0] = 0x1b;
    dataset_name(&ds, name, sizeof(name));
    CHECK(strcmp(name, "?SP-BR-4760") == 0);
}

static struct agent new_agent(const struct dataset *ds)
{
    struct agent agent = {.dataset = ds, .session_id = 0x1234, .next_message_id = 7};
    return agent;
}

/* Sends hand-written CoAP: `head` up to and including the options, then the payload. */
static size_t ask(struct agent *agent, const char *head, size_t head_len, const char *payload, size_t payload_len,
                  uint8_t *reply)
{
    uint8_t request[256];
    memcpy(request, head, head_len);
    if (payload_len > 0) {
        request[head_len++] = 0xff;
        memcpy(request + head_len, payload, payload_len);
    }
    return agent_handle(agent, request, head_len + payload_len, reply);
}

#define ASK(agent, head, payload, reply) ask(agent, head, sizeof(head) - 1, payload, sizeof(payload) - 1, reply)

static void test_dataset_version(void)
{
    struct dataset ds = example_dataset();
    CHECK(dataset_version(&ds) == 1);
    const struct dataset before = ds;
    dataset_renew(&ds, 1798700000);
    CHECK(dataset_version(&ds) == 1798700000);
    CHECK(ds.len == before.len);
    size_t changed = 0;
    for (size_t i = 0; i < ds.len; i++) {
        changed += ds.bytes[i] != before.bytes[i];
    }
    CHECK(changed <= 6);
    dataset_renew(&ds, 5); /* a wrong clock must not make it older */
    CHECK(dataset_version(&ds) == 1798700001);
}

static void test_agent(void)
{
    struct dataset ds = example_dataset();
    struct agent agent = new_agent(&ds);
    uint8_t reply[AGENT_REPLY_MAX];

    /* Petition with a two-byte token: accepted, with the ID echoed and a session number. */
    size_t len = ASK(&agent, "\x42\x02\x00\x01\xaa\xbb\xb1"
                             "c\x02"
                             "cp",
                     "\x0a\x03"
                     "abc",
                     reply);
    static const char accepted[] = "\x62\x44\x00\x01\xaa\xbb\xff\x10\x01\x01\x0a\x03"
                                   "abc\x0b\x02\x12\x34";
    CHECK(len == sizeof(accepted) - 1 && memcmp(reply, accepted, len) == 0);

    /* Petition without an ID: refused. */
    len = ASK(&agent, "\x40\x02\x00\x02\xb1"
                      "c\x02"
                      "cp",
              "", reply);
    CHECK(len == 8 && memcmp(reply + 4, "\xff\x10\x01\xff", 4) == 0);

    /* The whole dataset, unchanged. */
    CHECK(!agent.dataset_sent);
    len = ASK(&agent, "\x40\x02\x00\x03\xb1"
                      "c\x02"
                      "ag",
              "", reply);
    CHECK(len == 5 + ds.len && memcmp(reply + 5, ds.bytes, ds.len) == 0);
    CHECK(agent.dataset_sent);

    /* Only the channel and PAN ID. That is not a handover yet. */
    agent = new_agent(&ds);
    len = ASK(&agent, "\x40\x02\x00\x04\xb1"
                      "c\x02"
                      "ag",
              "\x0d\x02\x00\x01", reply);
    CHECK(len == 5 + 5 + 4 && memcmp(reply + 5, "\x00\x03\x00\x00\x0e\x01\x02\xfc\x30", 9) == 0);
    CHECK(!agent.dataset_sent);

    /* A non-confirmable request gets a non-confirmable answer with its own number. */
    len = ASK(&agent, "\x50\x02\x00\x05\xb1"
                      "c\x02"
                      "pg",
              "", reply);
    CHECK(len == 4 && memcmp(reply, "\x50\x44\x00\x07", 4) == 0);

    /* Anything that would change the network is refused: active set, pending set, unknown, long paths. */
    static const char *const others[] = {"as", "ps", "tx", "xx"};
    for (size_t i = 0; i < 4; i++) {
        char head[] = "\x40\x02\x00\x06\xb1"
                      "c\x02"
                      "??";
        memcpy(head + 7, others[i], 2);
        CHECK(ASK(&agent, head, "\x05\x01\x00", reply) == 4 && reply[1] == 0x84);
    }
    CHECK(ASK(&agent, "\x40\x02\x00\x07\xbd\x07"
                      "aaaaaaaaaaaaaaaaaaaa",
              "", reply) == 4 && reply[1] == 0x84);
    /* GET instead of POST. */
    CHECK(ASK(&agent, "\x40\x01\x00\x08\xb1"
                      "c\x02"
                      "ag",
              "", reply) == 4 && reply[1] == 0x85);
    CHECK(!agent.dataset_sent);

    /* Keep-alive, then goodbye. */
    len = ASK(&agent, "\x40\x02\x00\x09\xb1"
                      "c\x02"
                      "ca",
              "\x10\x01\x01", reply);
    CHECK(len == 8 && reply[7] == 0x01 && !agent.finished);
    ASK(&agent, "\x40\x02\x00\x0a\xb1"
                "c\x02"
                "ca",
        "\x10\x01\xff", reply);
    CHECK(agent.finished);

    /* Acknowledgements, resets, pings and replies need no answer. */
    CHECK(ASK(&agent, "\x60\x00\x00\x01", "", reply) == 0);
    CHECK(ASK(&agent, "\x70\x00\x00\x01", "", reply) == 0);
    CHECK(ASK(&agent, "\x40\x00\x00\x01", "", reply) == 0);
    CHECK(ASK(&agent, "\x40\x44\x00\x01", "", reply) == 0);
}

/* What OpenThread's commissioner sends to the network's leader once it has the network. */
static void test_agent_as_proxy(void)
{
    struct dataset ds = example_dataset();
    struct agent agent = new_agent(&ds);
    uint8_t reply[AGENT_REPLY_MAX];
    size_t n = 0;
#define TO_LEADER "\x31\x10\xfd\x2c\xc3\xb9\xf1\xfa\x5d\xe9\x00\x00\x00\xff\xfe\x00\xfc\x00"
    size_t len = ASK(&agent, "\x51\x02\x00\x01\x77\xb1"
                             "c\x02"
                             "ut",
                     TO_LEADER "\x30\x0f\xf0\xbe\xf0\xbf\x41\x02\x26\x06\x12\xb1"
                               "c\x02"
                               "cs\xff",
                     reply);
    CHECK(len == 0); /* the inner message is damaged: a payload marker without a payload */

    len = ASK(&agent, "\x51\x02\x00\x01\x77\xb1"
                      "c\x02"
                      "ut",
              TO_LEADER "\x30\x0e\xf0\xbe\xf0\xbf\x41\x02\x26\x06\x12\xb1"
                        "c\x02"
                        "cs",
              reply);
    static const char head[] = "\x50\x02\x00\x07\xb1"
                               "c\x02"
                               "ur\xff";
    CHECK(len > 10 && memcmp(reply, head, 10) == 0);
    const uint8_t *address = tlv_find(reply + 10, len - 10, TLV_IPV6_ADDRESS, &n);
    CHECK(address != NULL && n == 16 && memcmp(address, &TO_LEADER[2], 16) == 0);
    const uint8_t *udp = tlv_find(reply + 10, len - 10, TLV_UDP_ENCAPSULATION, &n);
    static const char accepted[] = "\xf0\xbf\xf0\xbe\x61\x44\x26\x06\x12\xff\x10\x01\x01";
    CHECK(udp != NULL && n == sizeof(accepted) - 1 && memcmp(udp, accepted, n) == 0);

    /* Changing the network is refused here too, and so is a proxied proxy request. */
    len = ASK(&agent, "\x50\x02\x00\x01\xb1"
                      "c\x02"
                      "ut",
              TO_LEADER "\x30\x0d\xf0\xbe\xf0\xbf\x40\x02\x26\x06\xb1"
                        "c\x02"
                        "as",
              reply);
    udp = tlv_find(reply + 10, len - 10, TLV_UDP_ENCAPSULATION, &n);
    CHECK(udp != NULL && n == 8 && udp[5] == 0x84);
    len = ASK(&agent, "\x50\x02\x00\x01\xb1"
                      "c\x02"
                      "ut",
              TO_LEADER "\x30\x0d\xf0\xbe\xf0\xbf\x40\x02\x26\x06\xb1"
                        "c\x02"
                        "ut",
              reply);
    udp = tlv_find(reply + 10, len - 10, TLV_UDP_ENCAPSULATION, &n);
    CHECK(udp != NULL && n == 8 && udp[5] == 0x84);

    /* Without an address, or without a message. */
    CHECK(ASK(&agent, "\x50\x02\x00\x01\xb1"
                      "c\x02"
                      "ut",
              TO_LEADER, reply) == 0);
    CHECK(ASK(&agent, "\x50\x02\x00\x01\xb1"
                      "c\x02"
                      "ut",
              "\x30\x02\xf0\xbe", reply) == 0);
}

static void test_agent_describe(void)
{
    char text[300];
    static const struct {
        const char *message;
        size_t len;
        const char *expected;
    } cases[] = {
        {"\x40\x02\x00\x01\xb1" "c\x02" "ag\xff\x0d\x02\x00\x01", 14, "POST c/ag[13:0,1]"},
        {"\x61\x44\x00\x01\xaa\xff\x10\x01\x01\x05\x02\xde\xad", 13, "2.04 [16:accept 5]"},
        {"\x40\x02\x00\x01\xb1" "\n", 6, "POST ?[]"},
        {"\x40\x02\x00\x01\xff\x05\x09\x01", 8, "POST [damaged]"},
        {"\x00", 1, "unreadable, 1 bytes"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        agent_describe((const uint8_t *) cases[i].message, cases[i].len, text, sizeof(text));
        CHECK(strcmp(text, cases[i].expected) == 0);
    }
    agent_describe((const uint8_t *) cases[0].message, cases[0].len, text, 8); /* a short line is cut */
    CHECK(strcmp(text, "POST c/") == 0);
}

/* Random and damaged requests: the memory checks in this build stop on any mistake. */
static void test_agent_with_garbage(void)
{
    struct dataset ds = example_dataset();
    static const char valid[2][44] = {"\x42\x02\x00\x01\xaa\xbb\xb1"
                                      "c\x02"
                                      "ag\xff\x0d\x02\x00\x01",
                                      "\x50\x02\x00\x01\xb1"
                                      "c\x02"
                                      "ut\xff" TO_LEADER "\x30\x0d\xf0\xbe\xf0\xbf\x40\x02\x26\x06\xb1"
                                      "c\x02"
                                      "ag"};
    srand(1);
    for (int round = 0; round < 300000; round++) {
        struct agent agent = new_agent(&ds);
        const char *example_request = valid[round / 2 % 2];
        size_t len = round % 2 ? 1 + (size_t) rand() % 40 : round / 2 % 2 ? 43 : 16;
        uint8_t *request = malloc(len); /* exact size, so reading past the end is noticed */
        uint8_t reply[AGENT_REPLY_MAX];
        for (size_t i = 0; i < len; i++) {
            request[i] = round % 2 ? (uint8_t) rand() : (uint8_t) example_request[i];
        }
        if (round % 2 == 0) {
            request[(size_t) rand() % len] = (uint8_t) rand();
            len = 1 + (size_t) rand() % len;
            request = realloc(request, len);
        }
        if (agent_handle(&agent, request, len, reply) > AGENT_REPLY_MAX) {
            failures++;
        }
        char text[300];
        agent_describe(request, len, text, sizeof(text));
        free(request);
    }
    checks++;
}

int main(void)
{
    test_passcode();
    test_dataset();
    test_dataset_version();
    test_agent();
    test_agent_as_proxy();
    test_agent_describe();
    test_agent_with_garbage();
    printf("unit: %d checks, %d failed\n", checks, failures);
    return failures > 0;
}
