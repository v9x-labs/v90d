# v90d/ppp - PPP server library: host tests, ARM cross tests under qemu,
# and an optional host-only interop run against the system pppd.

CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L
BUILD   := build

# Cross toolchain for the ARM926 target (same one the top-level Makefile uses).
ARM_CC  ?= $(wildcard $(CURDIR)/../toolchain/*/bin/arm-linux-gcc)
QEMU    ?= qemu-arm-static

INC     := -I. -I../test
LIB_SRC := ppp_md5.c ppp_crypto.c ppp_hdlc.c ppp_fsm.c ppp_deflate.c ppp_mppc.c ppp_bsd.c ppp_mppe.c ppp_vj.c ppp.c ppp_lcp.c ppp_auth.c ppp_ipcp.c ppp_ccp.c ppp_data.c ppp_mp.c
LIB_HDR := ppp_md5.h ppp_crypto.h ppp_hdlc.h ppp_fsm.h ppp_deflate.h ppp_mppc.h ppp_bsd.h ppp_mppe.h ppp_vj.h ppp.h ppp_int.h
SUP_SRC := test/pppc.c
SUP_HDR := test/pppc.h test/gen.h test/far_mppx.h test/any_fcs.h ../test/test.h
TESTS   := test_md5 test_crypto test_hdlc test_fsm test_ppp test_e2e test_deflate test_mppc test_bsd test_ccp test_mppe test_vj test_mp

# under qemu the long sequences of test_deflate and test_mppc are cut short
# (ARM_ARGS= for all of them; the other tests take no arguments)
ARM_ARGS ?= quick
COMP_SRC := ppp_deflate.c ppp_mppc.c ppp_bsd.c
COMP_HDR := ppp_deflate.h ppp_mppc.h ppp_bsd.h test/gen.h

.PHONY: all test quick test-arm test-interop bench clean
all: test

$(BUILD):
	@mkdir -p $(BUILD)

# the library and the test-side client are compiled once, into objects
# that every test links (the ARM twins have their own directory)
LIB_OBJ     := $(patsubst %.c,$(BUILD)/obj/%.o,$(LIB_SRC) $(SUP_SRC))
LIB_OBJ_ARM := $(patsubst %.c,$(BUILD)/obj-arm/%.o,$(LIB_SRC) $(SUP_SRC))
$(BUILD)/obj/%.o: %.c $(LIB_HDR) $(SUP_HDR)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
$(BUILD)/obj-arm/%.o: %.c $(LIB_HDR) $(SUP_HDR)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(INC) -c -o $@ $<
.SECONDARY: $(LIB_OBJ) $(LIB_OBJ_ARM)

# each test_X links test/test_X.c with the library and the test-side client
$(BUILD)/test_%: test/test_%.c $(LIB_OBJ) $(LIB_HDR) $(SUP_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(LIB_OBJ)

# The two compressors alone, for the check against zlib and for the figures:
#   comp_tool   packets in, packets out on its standard streams, driven by
#               test/zlib_check.py (Python's zlib module as the independent
#               implementation of RFC 1951; left out where there is no python3)
#   comp_bench  ratios on a file cut into packets, and runs for instruction
#               counts under qemu (make bench FILE=...)
$(BUILD)/comp_%: test/comp_%.c $(COMP_SRC) $(COMP_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -Itest -o $@ $< $(COMP_SRC)
$(BUILD)/arm_comp_%: test/comp_%.c $(COMP_SRC) $(COMP_HDR) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -Itest -static -o $@ $< $(COMP_SRC)

test: $(addprefix $(BUILD)/,$(TESTS)) $(BUILD)/comp_tool
	@echo "== running host tests =="
	@fail=0; for t in $(TESTS); do ./$(BUILD)/$$t || fail=1; done; \
	 if command -v python3 >/dev/null 2>&1; then python3 test/zlib_check.py ./$(BUILD)/comp_tool || fail=1; \
	 else echo "  (no python3: the check of Deflate against zlib is left out)"; fi; \
	 if [ $$fail -eq 0 ]; then echo "ALL TESTS PASS"; else echo "TESTS FAILED"; exit 1; fi

# the same without test_deflate and the check against zlib (about 8 s and
# 10 s of a 22 s run); make test before a commit
QUICK_TESTS := $(filter-out test_deflate,$(TESTS))
quick: $(addprefix $(BUILD)/,$(QUICK_TESTS))
	@echo "== running host tests (quick: no test_deflate, no zlib check) =="
	@fail=0; for t in $(QUICK_TESTS); do ./$(BUILD)/$$t || fail=1; done; \
	 if [ $$fail -eq 0 ]; then echo "ALL QUICK TESTS PASS"; else echo "TESTS FAILED"; exit 1; fi

# the ARM build (for instruction counts under qemu) only where there is ARM_CC
bench: $(BUILD)/comp_bench $(if $(ARM_CC),$(BUILD)/arm_comp_bench)
	@test -n "$(FILE)" || { echo "usage: make bench FILE=some-file"; exit 2; }
	./$(BUILD)/comp_bench $(FILE)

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
$(BUILD)/arm_test_%: test/test_%.c $(LIB_OBJ_ARM) $(LIB_HDR) $(SUP_HDR) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ $< $(LIB_OBJ_ARM)

test-arm: $(addprefix $(BUILD)/arm_,$(TESTS)) $(BUILD)/arm_comp_tool
	@echo "== running ARM tests under $(QEMU) =="
	@fail=0; for t in $(TESTS); do echo "[arm] $$t"; $(QEMU) ./$(BUILD)/arm_$$t $(ARM_ARGS) || fail=1; done; \
	 if command -v python3 >/dev/null 2>&1; then echo "[arm] comp_tool against zlib"; \
	   python3 test/zlib_check.py -q $(QEMU) ./$(BUILD)/arm_comp_tool || fail=1; \
	 else echo "  (no python3: the check of Deflate against zlib is left out)"; fi; \
	 if [ $$fail -eq 0 ]; then echo "ALL ARM TESTS PASS"; else echo "ARM TESTS FAILED"; exit 1; fi

# Interop against independent implementations from the system ppp package
# (host only, never shipped; nothing is installed, no root needed):
#   - pppdump checks our HDLC framing and FCS;
#   - pppd runs as the calling peer, in a user namespace, with the kernel
#     side of /dev/ppp replaced by test/pppd_shim.c (see that file).
$(BUILD)/pppd_shim.so: test/pppd_shim.c | $(BUILD)
	$(CC) -O2 -Wall -Wextra -shared -fPIC -o $@ $< -ldl

$(BUILD)/interop_pppd: test/interop_pppd.c $(LIB_SRC) $(LIB_HDR) $(SUP_SRC) $(SUP_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE $(INC) -o $@ $< $(LIB_SRC) $(SUP_SRC)

test-interop: $(BUILD)/interop_pppd $(BUILD)/pppd_shim.so
	@echo "== running interop against pppdump and pppd =="
	./$(BUILD)/interop_pppd $(BUILD)

# Interop against KallistiOS libppp, the Dreamcast's PPP stack (openMenu,
# issue #113), built from a KallistiOS checkout's own sources into this
# test alone (host only, never shipped; nothing of KOS is kept in this
# tree): make test-kos KOS_ADDONS=<KallistiOS>/addons
KOS_ADDONS ?=
KOS_SRC    := $(addprefix $(KOS_ADDONS)/libppp/,ppp.c lcp.c pap.c ipcp.c)
KOS_CFLAGS := -std=gnu11 -O1 -w -DPPP_DEBUG -include test/kos_shim/prelude.h \
              -Itest/kos_shim -I$(KOS_ADDONS)/include -I$(KOS_ADDONS)/libppp -Itest
KOS_SHIM   := $(wildcard test/kos_shim/*.h test/kos_shim/*/*.h) test/kos_glue.h
$(BUILD)/kos/%.o: $(KOS_ADDONS)/libppp/%.c $(KOS_SHIM) | $(BUILD)
	@mkdir -p $(@D)
	$(CC) $(KOS_CFLAGS) -c -o $@ $<
$(BUILD)/kos/kos_glue.o: test/kos_glue.c $(KOS_SHIM) | $(BUILD)
	@mkdir -p $(@D)
	$(CC) $(KOS_CFLAGS) -c -o $@ $<
KOS_OBJ := $(patsubst $(KOS_ADDONS)/libppp/%.c,$(BUILD)/kos/%.o,$(KOS_SRC)) $(BUILD)/kos/kos_glue.o
$(BUILD)/interop_kos: test/interop_kos.c test/kos_glue.h $(KOS_OBJ) $(LIB_OBJ) $(LIB_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/interop_kos.c $(KOS_OBJ) $(filter-out $(BUILD)/obj/test/%,$(LIB_OBJ))

.PHONY: test-kos
test-kos:
	@test -n "$(KOS_ADDONS)" -a -f "$(KOS_ADDONS)/libppp/lcp.c" || \
	  { echo "usage: make test-kos KOS_ADDONS=<KallistiOS checkout>/addons"; exit 2; }
	@$(MAKE) --no-print-directory $(BUILD)/interop_kos
	@echo "== running interop against KallistiOS libppp =="
	./$(BUILD)/interop_kos $(KOS_ARGS)

clean:
	rm -rf $(BUILD) build-asan

# ---- fuzz targets (fuzz/, test/fuzz.mk): make fuzz [FUZZ_SECONDS=60], make fuzz-smoke
FUZZ_TARGETS        := fz_session fz_deflate fz_mppc fz_bsd fz_vj fz_mppe
FUZZ_SRC_fz_session := $(LIB_SRC)
FUZZ_SRC_fz_deflate := ppp_deflate.c
FUZZ_SRC_fz_mppc    := ppp_mppc.c
FUZZ_SRC_fz_bsd     := ppp_bsd.c
FUZZ_SRC_fz_vj      := ppp_vj.c ppp.c ppp_lcp.c ppp_auth.c ppp_ipcp.c ppp_ccp.c ppp_data.c ppp_mp.c ppp_md5.c ppp_crypto.c ppp_hdlc.c ppp_fsm.c ppp_deflate.c ppp_mppc.c ppp_bsd.c ppp_mppe.c
FUZZ_SRC_fz_mppe    := ppp_mppe.c ppp_crypto.c ppp_md5.c
FUZZ_MAX_fz_session := 8192
include ../test/fuzz.mk
