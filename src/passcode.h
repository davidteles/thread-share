/* One-time passcode: 8 random digits plus a Verhoeff check digit. */
#ifndef PASSCODE_H
#define PASSCODE_H

#include <stdbool.h>
#include <stddef.h>

#define PASSCODE_LEN 9

/* Fills buf with n random bytes; returns 0 on success. */
typedef int (*random_fn)(void *ctx, unsigned char *buf, size_t n);

char passcode_check_digit(const char *digits, size_t n);
bool passcode_is_valid(const char *code);
int passcode_generate(char out[PASSCODE_LEN + 1], random_fn rng, void *ctx);

#endif
