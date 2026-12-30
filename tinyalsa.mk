# HT8xxV2 only. Prefer the pinned tree, then the original sibling checkout.
TINYALSA_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
TINYALSA_DIR := $(TINYALSA_ROOT)/tinyalsa
TINYALSA_SIBLING := $(abspath $(TINYALSA_ROOT)/../tinyalsa)
ifeq ($(wildcard $(TINYALSA_DIR)/include/tinyalsa/asoundlib.h),)
ifneq ($(wildcard $(TINYALSA_SIBLING)/include/tinyalsa/asoundlib.h),)
TINYALSA_SRC ?= $(TINYALSA_SIBLING)
endif
endif
TINYALSA_SRC ?= $(TINYALSA_DIR)

ifeq ($(and $(wildcard $(TINYALSA_SRC)/include/tinyalsa/asoundlib.h),$(wildcard $(TINYALSA_SRC)/src/Makefile)),)
$(error TinyALSA is not at $(abspath $(TINYALSA_SRC)): run sh fw/setup-tinyalsa.sh from the repository root to fetch it, or build against a checkout with TINYALSA_SRC=/path/to/tinyalsa)
endif
