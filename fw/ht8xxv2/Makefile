HOSTCC ?= cc
ARM_AR ?= $(patsubst %gcc,%ar,$(ARM_CC))
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Werror

DRV := ../drv
BUILD := build
ifneq ($(filter-out clean check test build build/test_adapter,$(or $(MAKECMDGOALS),all)),)
include sdk.mk
ifneq ($(filter-out clean check test build build/test_adapter dropbear,$(or $(MAKECMDGOALS),all)),)
include ../../tinyalsa.mk
endif
endif
TINYALSA_A := $(BUILD)/libtinyalsa.a
TINYALSA_INPUTS := $(wildcard $(TINYALSA_SRC)/src/*.[ch] $(TINYALSA_SRC)/include/tinyalsa/*.h)
TINYALSA_VERSION = $(shell cd "$(TINYALSA_SRC)" && sh scripts/version.sh -s print)

.PHONY: all clean dropbear
all: $(BUILD)/ht8xxv2line dropbear

DB_VER := 2026.95
DB_SHA := 931b8ed5e8f5493951af656bf0e52164e7cc49a073f8942fabb580472680ad36
DB_TAR := ../dl/dropbear-$(DB_VER).tar.bz2
DB_SRC := $(BUILD)/dropbear-src-$(DB_VER)
ARM_STRIP ?= $(patsubst %gcc,%strip,$(ARM_CC))

$(DB_TAR):
	mkdir -p $(@D)
	curl -fL --retry 3 -o "$@.part" "https://matt.ucc.asn.au/dropbear/releases/$(@F)"
	printf '%s  %s\n' "$(DB_SHA)" "$@.part" | sha256sum -c -
	mv "$@.part" "$@"

dropbear: $(BUILD)/dropbear/dropbear

$(BUILD)/dropbear/dropbear: $(DB_TAR) Makefile sdk.mk $(BUILD)/compiler
	printf '%s  %s\n' "$(DB_SHA)" "$<" | sha256sum -c -
	mkdir -p "$(DB_SRC)" "$(@D)"
	tar -xjf "$<" -C "$(DB_SRC)" --strip-components=1
	cd "$(DB_SRC)" && CC="$(ARM_CC)" AR="$(ARM_AR)" CFLAGS="-Os"  LDFLAGS="-static" \
	  ./configure --host="$$("$(ARM_CC)" -dumpmachine)" --enable-static \
	  --disable-zlib --disable-lastlog --disable-utmp --disable-wtmp
	$(MAKE) -C "$(DB_SRC)" clean
	$(MAKE) -C "$(DB_SRC)" PROGRAMS=dropbear STATIC=1
	$(ARM_STRIP) -o "$@.tmp" "$(DB_SRC)/dropbear"
	chmod 755 "$@.tmp"
	mv "$@.tmp" "$@"

$(BUILD):
	mkdir -p $@

# Track compiler changes without rebuilding on every invocation.
.PHONY: FORCE
FORCE:
$(BUILD)/compiler: FORCE | $(BUILD)
	@command -v "$(ARM_CC)" >/dev/null || { echo "Missing $(ARM_CC). Run sh fw/setup.sh from the repository root or set CROSS." >&2; exit 1; }
	@printf '%s\n' "$(ARM_CC)" "$(ARM_AR)" "$(abspath $(TINYALSA_SRC))" > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv $@.tmp $@

# TinyALSA builds in place. Force a fresh archive before taking our copy
# so a previous host or hard-float build cannot supply stale objects.
$(TINYALSA_A): $(BUILD)/compiler $(TINYALSA_INPUTS) $(TINYALSA_SRC)/src/Makefile
	$(MAKE) -B -C $(TINYALSA_SRC)/src CC="$(ARM_CC)" AR="$(ARM_AR)" \
	  TINYALSA_VERSION=$(TINYALSA_VERSION) \
	  TINYALSA_VERSION_MAJOR=$(firstword $(subst ., ,$(TINYALSA_VERSION))) libtinyalsa.a
	cp $(TINYALSA_SRC)/src/libtinyalsa.a $@

$(BUILD)/ht8xxv2line: ht8xxv2line.c $(DRV)/pump.c $(DRV)/pump.h $(TINYALSA_A) | $(BUILD)
	$(ARM_CC) $(CFLAGS) \
	  -I$(DRV) -I$(TINYALSA_SRC)/include \
	  -static -o $@ ht8xxv2line.c $(DRV)/pump.c \
	  $(TINYALSA_A) -pthread -ldl

clean:
	rm -rf $(BUILD)

.PHONY: test check
check: test
test: $(BUILD)/test_adapter
	./$<

$(BUILD)/test_adapter: test/adapter.c test/tinyalsa/asoundlib.h ht8xxv2line.c $(DRV)/pump.c $(DRV)/pump.h | $(BUILD)
	$(HOSTCC) $(CFLAGS) -UNDEBUG -Itest -I$(DRV) -ffunction-sections \
	  -Wl,--gc-sections -o $@ $< $(DRV)/pump.c -pthread
