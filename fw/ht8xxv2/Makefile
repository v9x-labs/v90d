HOSTCC ?= cc
ARM_AR ?= $(patsubst %gcc,%ar,$(ARM_CC))
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Werror

DRV := ../drv
BUILD := build
ifneq ($(filter-out clean check test build build/test_adapter,$(or $(MAKECMDGOALS),all)),)
include ../../tinyalsa.mk
include sdk.mk
endif
TINYALSA_A := $(BUILD)/libtinyalsa.a
TINYALSA_INPUTS := $(wildcard $(TINYALSA_SRC)/src/*.[ch] $(TINYALSA_SRC)/include/tinyalsa/*.h)
TINYALSA_VERSION = $(shell cd "$(TINYALSA_SRC)" && sh scripts/version.sh -s print)

.PHONY: all clean
all: $(BUILD)/ht8xxv2line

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
