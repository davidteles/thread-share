/* thread-share: hands a Thread network to one other device with a one-time code. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <termios.h>
#include <unistd.h>

#include <mbedtls/platform_util.h>

#include "../src/routers.h"
#include "../src/share.h"
#include "../third_party/qrcodegen/qrcodegen.h"

#ifndef VERSION
#define VERSION "development"
#endif

#define HEX_MAX 2048
#define ROUTER_SEARCH_MS 3000

static volatile sig_atomic_t stop_requested;

static void on_signal(int signal)
{
    (void) signal;
    stop_requested = 1;
}

static void usage(FILE *out)
{
    fputs("Usage: thread-share [options]\n"
          "\n"
          "Shows a one-time code and QR code that let one other app or border router join\n"
          "your Thread network. It asks for the network's details (its \"active dataset\",\n"
          "a long line of letters and digits) or reads them from a pipe:\n"
          "\n"
          "  pbpaste | thread-share\n"
          "\n"
          "Options:\n"
          "  --seconds N   how long the code works, 30 to 600 (default 300)\n"
          "  --name TEXT   the name other devices see (default: a border router of this network). With\n"
          "                another name, SmartThings takes the details but doesn't join\n"
          "  --port N      the UDP port (default 46500, or a free one when that is taken)\n"
          "  --renew       hand the network out with a new version (its active timestamp). Only for\n"
          "                border routers that take the details but don't join: the new version\n"
          "                spreads to all devices of the network, and that can't be undone\n"
          "  --log FILE    write what happens to a file, for a bug report. It leaves out the\n"
          "                code, the network's name and keys, and addresses\n"
          "  --plain       simple lines for scripts, no QR code\n"
          "  --hidden      don't announce the code on the network (for tests)\n"
          "  --version, --help\n"
          "\n"
          "The details can't be given as an option: other programs can read those.\n",
          out);
}

/* Reads the dataset without showing it on the screen. */
static bool read_hex(char *hex, size_t cap)
{
    struct termios before, quiet;
    bool terminal = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &before) == 0;
    if (terminal) {
        fputs("Paste the network's active dataset and press Return (it stays hidden): ", stderr);
        quiet = before;
        quiet.c_lflag &= ~(tcflag_t) (ECHO | ICANON); /* ICANON cuts lines at 1024 characters */
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    }
    size_t used = 0;
    bool complete = false;
    while (used + 1 < cap && !stop_requested) {
        char c;
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0 || (terminal && (c == '\n' || c == '\r'))) {
            complete = true;
            break;
        }
        hex[used++] = c == '\0' ? '?' : c;
    }
    hex[used] = '\0';
    if (terminal) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &before);
        fputc('\n', stderr);
    }
    return complete;
}

/* Two QR rows per line of text, black on white whatever the terminal's colors are. */
static void print_qr(const char *text)
{
    static const char *const blocks[] = {" ", "\u2584", "\u2580", "\u2588"};
    uint8_t qr[qrcodegen_BUFFER_LEN_MAX], temp[qrcodegen_BUFFER_LEN_MAX];
    if (!qrcodegen_encodeText(text, temp, qr, qrcodegen_Ecc_QUARTILE, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                              qrcodegen_Mask_AUTO, true)) {
        return;
    }
    const int border = 4, size = qrcodegen_getSize(qr);
    for (int y = -border; y < size + border; y += 2) {
        fputs("  \033[38;5;16;48;5;231m", stdout);
        for (int x = -border; x < size + border; x++) {
            fputs(blocks[(qrcodegen_getModule(qr, x, y) ? 2 : 0) + (qrcodegen_getModule(qr, x, y + 1) ? 1 : 0)],
                  stdout);
        }
        fputs("\033[0m\n", stdout);
    }
}

static bool parse_number(const char *text, long min, long max, long *value)
{
    char *end;
    errno = 0;
    *value = strtol(text, &end, 10);
    return errno == 0 && end != text && *end == '\0' && *value >= min && *value <= max;
}

static const char *result_text(enum share_state state)
{
    switch (state) {
    case SHARE_HANDED_OVER:
    case SHARE_DONE:
        return "Done: the network was handed over. The code no longer works.";
    case SHARE_INTERRUPTED:
        return "The device connected but left without the network. Start again for a new code.";
    case SHARE_EXPIRED:
        return "Nobody used the code in time. Start again for a new one.";
    case SHARE_LOCKED:
        return "Too many wrong codes, so this one was cancelled. Start again for a new one.";
    case SHARE_FAILED:
        return "Something went wrong on this computer. Start again for a new code.";
    default:
        return "Stopped. The code no longer works.";
    }
}

static const char *const state_names[] = {"waiting",     "connected", "handed_over", "done",
                                          "interrupted", "expired",   "locked",      "failed"};

static enum share_state run(struct share *share, bool plain)
{
    enum share_state state = SHARE_WAITING;
    unsigned wrong = 0, shown = 0;
    bool terminal = isatty(STDOUT_FILENO) && !plain;
    while (!share_is_over(state) && !stop_requested) {
        enum share_state next = share_step(share, 100);
        if (share_wrong_codes(share) != wrong) {
            wrong = share_wrong_codes(share);
            if (plain) {
                printf("wrong_codes=%u\n", wrong);
            } else {
                printf("\r\033[KSomeone typed a wrong code (%u of %u).\n", wrong, SHARE_MAX_WRONG_CODES);
            }
        }
        if (next != state && plain) {
            printf("state=%s\n", state_names[next]);
        }
        if (next != state && next == SHARE_CONNECTED && !plain) {
            printf("\r\033[KConnected. Handing over the network...\n");
        }
        if (next != state && next == SHARE_HANDED_OVER && !plain) {
            printf("The other device has the network. Leave this open until it says that it has joined.\n");
        }
        unsigned left = share_seconds_left(share);
        if (terminal && next == SHARE_WAITING && left != shown) {
            shown = left;
            printf("\r\033[KWaiting for the other device... %u:%02u left (Ctrl+C stops)", left / 60, left % 60);
        }
        fflush(stdout);
        state = next;
    }
    return state;
}

static void write_log(void *context, const char *line)
{
    fprintf(context, "%s\n", line);
    fflush(context);
}

static FILE *open_log(const char *path)
{
    FILE *file = fopen(path, "w");
    struct utsname system;
    if (file != NULL && uname(&system) >= 0) {
        fprintf(file, "thread-share " VERSION " on %s %s (%s)\n", system.sysname, system.release, system.machine);
    }
    return file;
}

int main(int argc, char **argv)
{
    struct share_options options = {0};
    const char *log_path = NULL;
    bool plain = false;
    long number;
    for (int i = 1; i < argc; i++) {
        const char *value = i + 1 < argc ? argv[i + 1] : "";
        if (strcmp(argv[i], "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "--version") == 0) {
            puts("thread-share " VERSION);
            return 0;
        } else if (strcmp(argv[i], "--plain") == 0) {
            plain = true;
        } else if (strcmp(argv[i], "--hidden") == 0) {
            options.hidden = true;
        } else if (strcmp(argv[i], "--renew") == 0) {
            options.renew = true;
        } else if (strcmp(argv[i], "--name") == 0 && *value != '\0') {
            options.service_name = value;
            i++;
        } else if (strcmp(argv[i], "--log") == 0 && *value != '\0') {
            log_path = value;
            i++;
        } else if (strcmp(argv[i], "--seconds") == 0 && parse_number(value, 1, SHARE_MAX_SECONDS, &number)) {
            options.seconds = (unsigned) number;
            i++;
        } else if (strcmp(argv[i], "--port") == 0 && parse_number(value, 1, 65535, &number)) {
            options.port = (uint16_t) number;
            i++;
        } else {
            usage(stderr);
            return 2;
        }
    }

    FILE *log = log_path != NULL ? open_log(log_path) : NULL;
    if (log_path != NULL && log == NULL) {
        fprintf(stderr, "thread-share: the log can't be written to %s: %s\n", log_path, strerror(errno));
        return 2;
    }
    options.log = log != NULL ? write_log : NULL;
    options.log_context = log;

    struct sigaction action = {.sa_handler = on_signal};
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    char hex[HEX_MAX];
    struct dataset dataset;
    const char *error = "it is too long";
    bool ok = read_hex(hex, sizeof(hex)) && dataset_from_hex(&dataset, hex, &error);
    mbedtls_platform_zeroize(hex, sizeof(hex));
    if (stop_requested) {
        return 130;
    }
    if (!ok) {
        fprintf(stderr, "thread-share: these details can't be used: %s\n", error);
        return 2;
    }

    char name[17], router[64];
    dataset_name(&dataset, name, sizeof(name));
    int channel = dataset_channel(&dataset);
    if (!options.hidden && options.service_name == NULL) {
        size_t len = 0;
        const uint8_t *id = tlv_find(dataset.bytes, dataset.len, TLV_EXT_PAN_ID, &len);
        if (id != NULL && len == 8 && routers_find(id, router, sizeof(router), ROUTER_SEARCH_MS)) {
            options.service_name = router;
        } else if (!plain) {
            printf("No border router of \"%s\" is nearby, so SmartThings may not join. See --name.\n", name);
        }
    }
    struct share *share = share_start(&dataset, &options, &error);
    mbedtls_platform_zeroize(&dataset, sizeof(dataset));
    if (share == NULL) {
        fprintf(stderr, "thread-share: %s\n", error);
        return 1;
    }

    const char *code = share_code(share);
    if (plain) {
        printf("network=%s\nchannel=%d\ncode=%s\nport=%u\n", name, channel, code, share_port(share));
    } else {
        printf("\nShare the Thread network \"%s\" (channel %d)\n\n", name, channel);
        print_qr(code);
        printf("\n  Code: %.3s %.3s %.3s\n\n", code, code + 3, code + 6);
    }
    fflush(stdout);

    enum share_state state = run(share, plain);
    share_stop(share);
    if (!plain) {
        printf("\r\033[K%s\n", result_text(state));
    }
    return state == SHARE_DONE || state == SHARE_HANDED_OVER ? 0 : stop_requested ? 130 : 3;
}
