HOSTCC ?= cc
ARM_CC ?= arm-linux-gnueabihf-gcc
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Werror

DRV := ../drv
BUILD := build
ifneq ($(filter-out clean check test build build/test_adapter,$(or $(MAKECMDGOALS),all)),)
include ../../tinyalsa.mk
endif
TINYALSA_A := $(TINYALSA_SRC)/src/libtinyalsa.a

.PHONY: all clean
all: $(BUILD)/ht8xxv2line

$(BUILD):
	mkdir -p $@

$(TINYALSA_A):
	$(MAKE) -C $(TINYALSA_SRC)/src \
	  CROSS_COMPILE=arm-linux-gnueabihf- libtinyalsa.a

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
