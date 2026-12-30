# The stock system runs 32-bit userspace. Keep its hard-float SDK separate
# from the ARMv5 SDK used by the legacy firmware and emulator tests.
HT_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
HT_TC := $(shell sed -n 's/^TC7=//p' $(HT_ROOT)/fw/setup.sh)
HT_SDK := $(HT_ROOT)/toolchain-ht8xxv2/$(HT_TC)
ARM_CC ?= $(if $(CROSS),$(CROSS)gcc,$(HT_SDK)/bin/arm-linux-gcc)
ifeq ($(ARM_CC),$(HT_SDK)/bin/arm-linux-gcc)
ifeq ($(and $(wildcard $(HT_SDK)/.ready),$(wildcard $(ARM_CC))),)
$(error HT8xxV2 ARMv7 SDK missing or incomplete. Run sh fw/setup.sh --ht8xxv2 from the repository root)
endif
endif
