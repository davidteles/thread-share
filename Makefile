# make            the command-line tool, build/thread-share
# make test       every test of the engine and the command line (about 30 seconds)
# make test-app   the Mac app's tests
# make official   checks against OpenThread's own commissioner (builds it the first time)
# make app        the Mac app, build/Thread Share.app
# make clean

VERSION := $(shell cat VERSION)
BUILD ?= build
MBEDTLS := third_party/mbedtls
MBEDTLS_LIBS := $(addprefix $(MBEDTLS)/library/,libmbedtls.a libmbedx509.a libmbedcrypto.a)
MBEDTLS_READY := $(MBEDTLS)/.built
USER_CONFIG := -DMBEDTLS_USER_CONFIG_FILE='<mbedtls_user_config.h>' -I'$(CURDIR)/src'

CFLAGS ?= -O2 -g
WARNINGS := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror
HARDENING := -fstack-protector-strong -D_FORTIFY_SOURCE=2
ALL_CFLAGS = $(CPPFLAGS) $(WARNINGS) $(HARDENING) $(CFLAGS) $(SANITIZE) -isystem $(MBEDTLS)/include $(USER_CONFIG) \
	-DVERSION='"$(VERSION)"' -MMD -MP
# mDNS is part of macOS; on Linux it comes from Avahi. Linux also hides newer functions unless asked.
ifeq ($(shell uname),Darwin)
export MACOSX_DEPLOYMENT_TARGET := 14.0
else
CPPFLAGS += -D_GNU_SOURCE
LDLIBS += -ldns_sd
endif

CORE := $(patsubst src/%.c,$(BUILD)/src/%.o,$(wildcard src/*.c))
QR := $(BUILD)/third_party/qrcodegen/qrcodegen.o

.PHONY: all test test-app official app clean
all: $(BUILD)/thread-share $(BUILD)/thread-fetch

$(BUILD)/thread-share: $(BUILD)/cli/main.o $(QR) $(BUILD)/libthreadshare.a $(MBEDTLS_LIBS)
$(BUILD)/thread-fetch: $(BUILD)/tools/thread-fetch.o $(BUILD)/libthreadshare.a $(MBEDTLS_LIBS)
$(BUILD)/unit: $(BUILD)/tests/unit.o $(BUILD)/libthreadshare.a $(MBEDTLS_LIBS)
$(BUILD)/thread-share $(BUILD)/thread-fetch $(BUILD)/unit:
	$(CC) $(SANITIZE) $^ $(LDLIBS) -o $@

$(BUILD)/libthreadshare.a: $(CORE)
	rm -f $@ && $(AR) rcs $@ $^

$(BUILD)/%.o: %.c VERSION $(MBEDTLS_READY)
	@mkdir -p $(@D)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(MBEDTLS_LIBS): $(MBEDTLS_READY)
$(MBEDTLS_READY): scripts/get-mbedtls.sh src/mbedtls_user_config.h
	./scripts/get-mbedtls.sh
	$(MAKE) -C $(MBEDTLS)/library clean >/dev/null
	$(MAKE) -C $(MBEDTLS)/library static CC="$(CC)" CFLAGS="-O2 -w $(subst ",\",$(USER_CONFIG))" >/dev/null
	touch $@

# The tests run on a copy built with memory and undefined-behavior checks.
# The library comes first, because two groups of tests at once would both unpack it into the same folder.
test: $(MBEDTLS_READY)
	$(MAKE) BUILD=build/checked SANITIZE="-fsanitize=address,undefined -fno-sanitize-recover=all -DIDLE_MS=8000" \
		HARDENING= CFLAGS="-O1 -g" build/checked/unit build/checked/thread-share build/checked/thread-fetch
	./build/checked/unit
	uv run --quiet tests/end_to_end.py build/checked

official: all
	./scripts/get-commissioner.sh
	uv run --quiet tests/official.py build

test-app: all
	swift test

app: all
	./scripts/build-app.sh

clean:
	rm -rf build .build

-include $(wildcard $(addprefix $(BUILD)/,src/*.d cli/*.d tools/*.d tests/*.d third_party/qrcodegen/*.d))
