# fw/drv: the line driver. The parts that are plain C (the sample pump, the
# SLIC bring-up sequence) are tested here on the host and under qemu; the
# kernel glue is built with the kernel (see fw/README.md).
CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Werror
ARM_CC  ?= $(wildcard $(CURDIR)/../../toolchain/*/bin/arm-linux-gcc)
QEMU    ?= qemu-arm-static
BUILD   := build
TESTS   := test_pump test_proslic test_slic test_ring test_obiring test_qspi test_daa
SRC     := pump.c proslic.c slic.c slicring.c obiring.c rxband.c slic_rxband.c daa.c qspi.c test/chipsim.c test/qspisim.c
# test_pump compares the pump's tables with the modem's G.711 (libv90modem)
include ../../libv90m.mk
.PHONY: test test-arm clean
$(BUILD):
	@mkdir -p $(BUILD)
# the sources are compiled once, into objects that every test links (the
# ARM twins have their own directory)
OBJ     := $(SRC:%.c=$(BUILD)/obj/%.o)
OBJ_ARM := $(SRC:%.c=$(BUILD)/obj-arm/%.o)
$(BUILD)/obj/%.o: %.c $(wildcard *.h test/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I../../test $(LIBV90M_INC) -I. -c -o $@ $<
$(BUILD)/obj-arm/%.o: %.c $(wildcard *.h test/*.h)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) -I../../test $(LIBV90M_INC) -I. -c -o $@ $<
.SECONDARY: $(OBJ) $(OBJ_ARM)
# the flash driver with the HT812's additional chip
$(BUILD)/test_qspi_ht812: test/test_qspi.c qspi.c test/qspisim.c $(wildcard *.h test/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -DV90D_HT812 -I../../test -I. -o $@ test/test_qspi.c qspi.c test/qspisim.c
$(BUILD)/%: test/%.c $(OBJ) $(wildcard *.h test/*.h) $(LIBV90M_A) | $(BUILD)
	$(CC) $(CFLAGS) -I../../test $(LIBV90M_INC) -I. -o $@ $< $(OBJ) $(LIBV90M_A) -lm
$(BUILD)/arm_%: test/%.c $(OBJ_ARM) $(wildcard *.h test/*.h) $(LIBV90M_A_ARM) | $(BUILD)
	$(ARM_CC) $(CFLAGS) -static -I../../test $(LIBV90M_INC) -I. -o $@ $< $(OBJ_ARM) $(LIBV90M_A_ARM) -lm
test: $(addprefix $(BUILD)/,$(TESTS)) $(BUILD)/test_qspi_ht812
	@for t in $(TESTS) test_qspi_ht812; do ./$(BUILD)/$$t || exit 1; done
test-arm: $(addprefix $(BUILD)/arm_,$(TESTS))
	@for t in $(TESTS); do $(QEMU) ./$(BUILD)/arm_$$t || exit 1; done
clean:
	rm -rf $(BUILD)
