#include "passcode.h"

#include <string.h>

/* The Verhoeff checksum works in the dihedral group D5. */
static unsigned multiply(unsigned a, unsigned b)
{
    if (a < 5) {
        return b < 5 ? (a + b) % 5 : 5 + (a + b) % 5;
    }
    return b < 5 ? 5 + (a - b + 5) % 5 : (a - b + 5) % 5;
}

static unsigned permute(size_t position, unsigned digit)
{
    static const unsigned char step[10] = {1, 5, 7, 6, 2, 8, 3, 0, 9, 4};
    for (position %= 8; position > 0; position--) {
        digit = step[digit];
    }
    return digit;
}

/* Runs over the digits from right to left, starting at the given position. */
static unsigned checksum(const char *digits, size_t n, size_t first_position)
{
    unsigned code = 0;
    for (size_t i = 0; i < n; i++) {
        code = multiply(code, permute(i + first_position, (unsigned) (digits[n - 1 - i] - '0')));
    }
    return code;
}

char passcode_check_digit(const char *digits, size_t n)
{
    unsigned code = checksum(digits, n, 1);
    return (char) ('0' + (code < 5 ? (5 - code) % 5 : code));
}

bool passcode_is_valid(const char *code)
{
    if (strlen(code) != PASSCODE_LEN || strspn(code, "0123456789") != PASSCODE_LEN) {
        return false;
    }
    return checksum(code, PASSCODE_LEN, 0) == 0;
}

int passcode_generate(char out[PASSCODE_LEN + 1], random_fn rng, void *ctx)
{
    for (size_t i = 0; i < PASSCODE_LEN - 1; i++) {
        unsigned char byte;
        do {
            if (rng(ctx, &byte, 1) != 0) {
                return -1;
            }
        } while (byte >= 250); /* keeps every digit equally likely */
        out[i] = (char) ('0' + byte % 10);
    }
    out[PASSCODE_LEN - 1] = passcode_check_digit(out, PASSCODE_LEN - 1);
    out[PASSCODE_LEN] = '\0';
    return 0;
}
