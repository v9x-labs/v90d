# v90d/cfg - configuration loader and HTTP status server: host tests and
# ARM cross tests under qemu. Tests never open a TCP socket; the server is
# driven through socketpair() fds.

CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L
BUILD   := build

# Cross toolchain for the ARM926 target (same one the top-level Makefile uses).
ARM_CC  ?= $(wildcard $(CURDIR)/../toolchain/*/bin/arm-linux-gcc)
QEMU    ?= qemu-arm-static

INC     := -I. -I../test -I../ppp -I$(BUILD)
# the Gravatar hash of the Dreamcast Now profile (dcprof.c) is ppp's MD5
LIB_SRC := config.c status.c report.c rating.c settings.c firmware.c httpd.c vpn.c sbuf.c pagetop.c dcprof.c wake.c zone.c ../ppp/ppp_md5.c
LIB_HDR := config.h status.h report.h rating.h settings.h firmware.h httpd.h sbuf.h page.h vpn.h cfg_util.h cfg_key.h dcprof.h wake.h zone.h ../ppp/ppp_md5.h
SUP_HDR := ../test/test.h
# the pages' style sheet and script, gzipped, for httpd.c (mkpagegz.sh);
# made with the build machine's compiler, also for the ARM tests
HOSTCC  ?= cc
GEN_HDR := $(BUILD)/page_gz.h
TESTS   := test_config test_status test_rating test_settings test_firmware test_httpd test_vpn test_sbuf test_dcprof test_zone

.PHONY: all test test-arm clean
all: test

$(BUILD):
	@mkdir -p $(BUILD)

$(GEN_HDR): mkpagegz.sh page.h sbuf.h | $(BUILD)
	sh mkpagegz.sh '$(HOSTCC)' $(BUILD) > $@.part && mv $@.part $@

# the library is compiled once, into objects that every test links (the ARM
# twins have their own directory); a source from a sibling directory goes
# under _/, or the two builds would share one object (obj/../ppp)
src2obj      = $(patsubst %.c,$(1)/%.o,$(subst ../,_/,$(2)))
LIB_OBJ     := $(call src2obj,$(BUILD)/obj,$(LIB_SRC))
LIB_OBJ_ARM := $(call src2obj,$(BUILD)/obj-arm,$(LIB_SRC))
$(BUILD)/obj/%.o: %.c $(LIB_HDR) $(SUP_HDR) $(GEN_HDR)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
$(BUILD)/obj/_/%.o: ../%.c $(LIB_HDR) $(SUP_HDR) $(GEN_HDR)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
$(BUILD)/obj-arm/%.o: %.c $(LIB_HDR) $(SUP_HDR) $(GEN_HDR)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(INC) -c -o $@ $<
$(BUILD)/obj-arm/_/%.o: ../%.c $(LIB_HDR) $(SUP_HDR) $(GEN_HDR)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(INC) -c -o $@ $<
.SECONDARY: $(LIB_OBJ) $(LIB_OBJ_ARM)

$(BUILD)/test_%: test/test_%.c $(LIB_OBJ) $(LIB_HDR) $(SUP_HDR) $(GEN_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(LIB_OBJ)

test: $(addprefix $(BUILD)/,$(TESTS))
	@echo "== running host tests =="
	@fail=0; for t in $(TESTS); do ./$(BUILD)/$$t || fail=1; done; \
	 if [ $$fail -eq 0 ]; then echo "ALL TESTS PASS"; else echo "TESTS FAILED"; exit 1; fi

# the same tests under AddressSanitizer and UndefinedBehaviorSanitizer, in a
# build directory of their own; any report fails the run. Warnings are shown
# but not fatal here: gcc's -fsanitize=undefined hides value ranges from its
# warnings and they report what cannot happen (gcc's manual advises against
# -Werror with sanitizers); the plain build keeps -Werror.
ASAN_FLAGS ?= -fsanitize=address,undefined -fno-omit-frame-pointer -O1 -g -Wno-error
.PHONY: test-asan
test-asan:
	@UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(MAKE) BUILD=build-asan CFLAGS="$(CFLAGS) $(ASAN_FLAGS)" test

# cross-build the same tests for the ARM926 target and run under qemu
$(BUILD)/arm_test_%: test/test_%.c $(LIB_OBJ_ARM) $(LIB_HDR) $(SUP_HDR) $(GEN_HDR) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ $< $(LIB_OBJ_ARM)

test-arm: $(addprefix $(BUILD)/arm_,$(TESTS))
	@echo "== running ARM tests under $(QEMU) =="
	@fail=0; for t in $(TESTS); do echo "[arm] $$t"; $(QEMU) ./$(BUILD)/arm_$$t || fail=1; done; \
	 if [ $$fail -eq 0 ]; then echo "ALL ARM TESTS PASS"; else echo "ARM TESTS FAILED"; exit 1; fi

clean:
	rm -rf $(BUILD) build-asan

# ---- fuzz targets (fuzz/, test/fuzz.mk): make fuzz [FUZZ_SECONDS=60], make fuzz-smoke
FUZZ_TARGETS         := fz_httpd fz_config fz_settings fz_vpn
FUZZ_SRC_fz_httpd    := $(LIB_SRC)
FUZZ_SRC_fz_config   := $(LIB_SRC)
FUZZ_SRC_fz_settings := $(LIB_SRC)
FUZZ_SRC_fz_vpn      := vpn.c
FUZZ_DEPS            := $(GEN_HDR) $(LIB_HDR)
FUZZ_MAX_fz_httpd    := 12288
FUZZ_MAX_fz_config   := 17408
FUZZ_MAX_fz_settings := 8193
FUZZ_MAX_fz_vpn      := 12288
include ../test/fuzz.mk
