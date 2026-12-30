# fw/: the image for the box. Kernel (mainline 6.6 plus our board support in
# kernel/), busybox, our daemon, in one zImage with the device tree appended.
#
#   make            build/v90d.zimage (kernel + initramfs + device tree)
#   make DEBUG=1    the same with a root shell on telnet and /dev/mem tools
#   make DEBUG=1 KARGS='...'   more kernel arguments (bring-up: netconsole, initcall_blacklist)
#   make uimage     build/v90d.uimage: the system image, as U-Boot's bootm and
#                   our loader want it, and what `v90nv upgrade` and the
#                   Firmware page take (pass the same DEBUG and KARGS)
#   make release    build/release/v90d-ht802fw.bin and v90d-ht801fw.bin: the
#                   file for each model's stock upgrade page (our own Firmware
#                   page takes either), with a system built here without the
#                   bring-up shell
#   make release ALLOW_DEBUG=1
#                   build/release/v90d-ht80Xfw-bench.bin, for the bench: the
#                   same around the build/v90d.zimage that is there
#   make release DVF9919=1
#                   the HT802 file with a second loader in it, for HT802s on
#                   the DVF9919, and the image with that board's probe in it
#                   (fw/probe; the published release is built so; below)
#   make release-ht812
#                   build/release/v90d-ht812fw.bin, for the HT812; it is not
#                   part of make release (below)
#   make tools      the helpers; make test-v90nv, make test-release: the tests
#   make test-host  the tests of those that run on the build machine alone
#                   (no toolchain, no qemu; the top level's make check-host)
#
# Needs dl/linux-$(KVER).tar.xz and dl/busybox-*.tar.bz2 unpacked under build/
# (see README.md) and the daemon built (make -C ../srv arm).
KVER   := 6.6.63
TOP    := $(abspath ..)
CROSS  := $(patsubst %gcc,%,$(wildcard $(TOP)/toolchain/*/bin/arm-linux-gcc))
LINUX  := $(CURDIR)/build/linux-$(KVER)
KOUT   := $(CURDIR)/build/k-ht802
KMAKE  := $(MAKE) -s -C $(LINUX) O=$(KOUT) ARCH=arm CROSS_COMPILE=$(CROSS)
LIST   := $(CURDIR)/build/initramfs.list
DTB    := $(KOUT)/arch/arm/boot/dts/dspg/dvf99-ht802.dtb
# the HT813's: the same with its Ethernet on a fixed link to its switch
DTB813 := $(KOUT)/arch/arm/boot/dts/dspg/dvf99-ht813.dtb
# the HT801's: the same with one FXS port (a dual SLIC serves port 1 alone)
DTB801 := $(KOUT)/arch/arm/boot/dts/dspg/dvf99-ht801.dtb

# one place for the version: the web pages show it, the image and the
# firmware file carry it
VERSION := $(shell cat $(CURDIR)/VERSION)

# the same sources, the same octets: every time a build writes into the
# image or the firmware file is SOURCE_DATE_EPOCH, by default the time of
# the commit that is checked out (outside git it stays unset and each tool
# takes the time of the build, as before). mkuimage.py, mkgsfw.py (the
# loader's uImage too) and the daemon's build_epoch.h take it; the kernel
# takes it as KBUILD_BUILD_TIMESTAMP (uname -v, and the time of every file
# in the initramfs: kernel/apply.sh has gen_init_cpio give it to the files
# too, not only to directories and links), with a fixed user, host and
# build number
ifeq ($(origin SOURCE_DATE_EPOCH),undefined)
SOURCE_DATE_EPOCH := $(shell git -C $(CURDIR) log -1 --format=%ct 2>/dev/null)
endif
ifneq ($(SOURCE_DATE_EPOCH),)
export SOURCE_DATE_EPOCH
ifeq ($(origin KBUILD_BUILD_TIMESTAMP),undefined)
KBUILD_BUILD_TIMESTAMP := $(shell LC_ALL=C date -u -d @$(SOURCE_DATE_EPOCH) 2>/dev/null || LC_ALL=C date -u -r $(SOURCE_DATE_EPOCH))
endif
export KBUILD_BUILD_TIMESTAMP
endif
KBUILD_BUILD_USER    ?= v90d
KBUILD_BUILD_HOST    ?= v90d
KBUILD_BUILD_VERSION ?= 1
export KBUILD_BUILD_USER KBUILD_BUILD_HOST KBUILD_BUILD_VERSION
# loader/boot.c: v90nv judges the flash by the loader's own tests (it needs
# drv/qspi.c only to link; nothing of it is called)
NV_SRC   := tools/v90nv.c tools/nvflash.c tools/nvimage.c tools/nvboot.c tools/nvprog.c tools/nvhttp.c loader/boot.c drv/qspi.c ../cfg/sbuf.c ../cfg/pagetop.c
NV_FLAGS := -std=gnu99 -Wall -Wextra -Werror -Iloader -Idrv -I../cfg -DV90D_VERSION='"$(VERSION)"' \
            -ffunction-sections -fdata-sections -Wl,--gc-sections

.PHONY: all kernel uimage tools clean-kernel
all: build/v90d.zimage

NV_DEP := $(NV_SRC) tools/nv.h tools/fwserve.h loader/boot.h drv/qspi.h ../cfg/page.h ../cfg/sbuf.h VERSION
# v90nv's CRC-32 against the loader's
tools/test_nvcrc.host: tools/test_nvcrc.c $(NV_DEP)
	cc $(NV_FLAGS) -O2 -I../test -o $@ tools/test_nvcrc.c $(filter-out tools/v90nv.c,$(NV_SRC))
tools/v90nv.host: $(NV_DEP)
	cc $(NV_FLAGS) -O2 -o $@ $(NV_SRC)
tools/v90nv.arm: $(NV_DEP)
	$(CROSS)gcc $(NV_FLAGS) -Os -static -o $@ $(NV_SRC)
	$(CROSS)strip $@
# the same with the HT812's boards and firmware file
tools/v90nv-ht812.host: $(NV_DEP)
	cc $(NV_FLAGS) -DV90D_HT812 -O2 -o $@ $(NV_SRC)
tools/v90nv-ht812.arm: $(NV_DEP)
	$(CROSS)gcc $(NV_FLAGS) -DV90D_HT812 -Os -static -o $@ $(NV_SRC)
	$(CROSS)strip $@

tools: tools/v90nv.host tools/v90nv.arm
	$(CROSS)gcc -Os -static -Wall -o tools/peek.arm tools/peek.c
	$(CROSS)gcc -std=gnu99 -O1 -static -Wall -Wextra -o tools/slicpoke.arm tools/slicpoke.c drv/proslic.c drv/slic.c
	$(CROSS)gcc -std=gnu99 -O1 -static -Wall -Wextra -o tools/tdmpoke.arm tools/tdmpoke.c
	$(CROSS)gcc -std=gnu99 -O1 -static -Wall -Wextra -o tools/fxotool.arm tools/fxotool.c -lm
	$(CROSS)strip tools/peek.arm tools/slicpoke.arm tools/tdmpoke.arm tools/fxotool.arm

# what goes into the image besides the kernel: built first, so that an image
# never carries a flash tool or a daemon older than its sources
.PHONY: parts
ifeq ($(HT8XXV2),1)
.PHONY: ht8xxv2 ht8xxv2-server ht8xxv2-archive
parts: ht8xxv2 ht8xxv2-server ht8xxv2-archive
ht8xxv2:
	$(MAKE) -C ht8xxv2
ht8xxv2-server:
	$(MAKE) -C ../srv HT8XXV2=1 v90d-arm
ht8xxv2-archive:
	$(MAKE) -C ../arch HT8XXV2=1 v90arch-arm
else
parts: tools/v90nv$(if $(HT812),-ht812).arm build/v90d.bbs.gz build/prog/id
	$(MAKE) -s -C ../srv v90d-arm
	$(MAKE) -s -C ../arch v90arch-arm
endif

# the programs that go into the flash partition "prog" and not into the image
# (tools/mkprog.py, prog.sh); the image carries the ID of its own pack
build/prog/id: build/vpn/openvpn tools/mkprog.py
	@mkdir -p build/prog
	python3 tools/mkprog.py build/prog/prog.bin $@ openvpn=build/vpn/openvpn

# the list of boards in the image, gzipped (the initramfs is RAM; the daemon
# reads it through zcat): -9 -n, no name and no time, the same octets from
# every build of the same list
build/v90d.bbs.gz: ../lists/bbs.txt
	@mkdir -p build
	gzip -9 -n -c $< > $@.part && mv $@.part $@

# apply.sh, the defconfig and the list of the initramfs write a file only
# when it changes: the kernel's make goes by the times of its files, and a
# file written again with the same contents would have it compile, link
# and compress the kernel again on every make
kernel: parts
	./kernel/apply.sh $(LINUX)
	cmp -s kernel/ht802_defconfig $(LINUX)/arch/arm/configs/ht802_defconfig || \
	  cp kernel/ht802_defconfig $(LINUX)/arch/arm/configs/ht802_defconfig
	./mkinitramfs.sh $(if $(DEBUG),debug) $(if $(DVF9919),dvf9919) $(if $(HT812),ht812) > $(LIST).part
	@if cmp -s $(LIST).part $(LIST); then rm -f $(LIST).part; else mv $(LIST).part $(LIST); fi
	$(KMAKE) ht802_defconfig
	$(LINUX)/scripts/config --file $(KOUT)/.config --set-str INITRAMFS_SOURCE "$(LIST)"
	$(if $(HT812),$(LINUX)/scripts/config --file $(KOUT)/.config -e MTD_DVF99_QSPI_MX25)
	$(if $(KARGS),$(LINUX)/scripts/config --file $(KOUT)/.config --set-str CMDLINE "$(KARGS)" -d CMDLINE_FROM_BOOTLOADER -e CMDLINE_EXTEND)
	$(KMAKE) olddefconfig
	$(KMAKE) -j$$(nproc) zImage dtbs

build/v90d.zimage: kernel
	cat $(KOUT)/arch/arm/boot/zImage $(DTB) > $@
	cat $(KOUT)/arch/arm/boot/zImage $(DTB813) > build/v90d-ht813.zimage
	cat $(KOUT)/arch/arm/boot/zImage $(DTB801) > build/v90d-ht801.zimage
	@ls -l $@

# legacy uImage, not compressed (the zImage unpacks itself), as the box's
# U-Boot wants it: load and entry 0xC8008000
# the two stages of U-Boot environment (tools/mkenvlist.py, README.md)
UBOOT_BIN := $(TOP)/recon/backup/mtd_uboot.bin
.PHONY: env
env: tools
	@for s in save boot; do python3 tools/mkenvlist.py $(UBOOT_BIN) $$s > build/env-$$s.list && \
	  tools/v90nv.host env-write build/env-$$s.bin build/env-$$s.list && echo build/env-$$s.bin; done

uimage: build/v90d.zimage tools/mkuimage.py
	python3 tools/mkuimage.py build/v90d.zimage build/v90d.uimage $(VERSION)

# The one file an owner uploads on the stock firmware's upgrade page, and
# later on our own Firmware page (DESIGN.md "Release image"; tools/mkgsfw.py;
# loader/).
#   REL_VERSION  what the three parts call themselves: 90. and our version.
#                The stock upgrader writes a part whose version differs from
#                the one it runs; there is no "newer than" rule, and no stock
#                version starts with 90.
#   REL_BITS     hardware bits. The stock value admits every board the stock
#                firmware knows. Once /proc/gxp/dev_info/required_bits of the
#                unit this was proven on is known, put exactly that here and
#                the upgrader of any newer board refuses the file.
# Plain `make release` builds its own system image, without the bring-up
# shell and without extra kernel arguments, into build/release/ (the kernel
# tree is shared, so a bench build after it links the kernel again; the
# bench image build/v90d.uimage itself is not touched). With ALLOW_DEBUG=1
# the image that is in build/ is wrapped as it is, bring-up shell and all,
# under a name that says so.
# The checks after the build: the stock upgrader's own (re-implemented in
# mkgsfw.py verify), the files as they would stand in flash put before
# the loader's deciding part on the host, and the running system's own
# check of a file it is given (v90nv check, on a made-up box).
# A version of four parts (0.18.3.1: a build between two releases) has no
# room after the 90.: its leading 0 gives way (90.18.3.1). Releases are
# 90.0.B.C, so the two never meet; the upgrader asks only for a version
# other than the one it runs.
VER_PARTS   := $(subst ., ,$(VERSION))
REL_VERSION ?= $(if $(word 4,$(VER_PARTS)),$(if $(filter 0,$(word 1,$(VER_PARTS))),90.$(word 2,$(VER_PARTS)).$(word 3,$(VER_PARTS)).$(word 4,$(VER_PARTS)),$(error VERSION $(VERSION): four parts must begin with 0)),90.$(VERSION))
REL_BITS    ?= 0000:0000:0000:7fff
REL         := build/release
REL_FILE    := $(REL)/v90d-ht802fw$(if $(ALLOW_DEBUG),-bench).bin
REL_FILE801 := $(REL)/v90d-ht801fw$(if $(ALLOW_DEBUG),-bench).bin
# the HT813 (BOARDS.md)
REL_FILE813 := $(REL)/v90d-ht813fw$(if $(ALLOW_DEBUG),-bench).bin
REL_ZIMAGE  := $(if $(ALLOW_DEBUG),build/v90d.zimage,$(REL)/v90d.zimage)
REL_ZIMAGE813 := $(if $(ALLOW_DEBUG),build/v90d-ht813.zimage,$(REL)/v90d-ht813.zimage)
REL_ZIMAGE801 := $(if $(ALLOW_DEBUG),build/v90d-ht801.zimage,$(REL)/v90d-ht801.zimage)
# one system image per model: the same zImage, wrapped with a per-model name
# ("v90d ht802 ..." / "v90d ht801 ...") so the running box takes only its own;
# the HT813's and the HT801's carry their own device trees (DTB813, DTB801)
REL_UIMAGE802 := $(if $(ALLOW_DEBUG),build/v90d-ht802-bench.uimage,$(REL)/v90d-ht802.uimage)
REL_UIMAGE801 := $(if $(ALLOW_DEBUG),build/v90d-ht801-bench.uimage,$(REL)/v90d-ht801.uimage)
REL_UIMAGE813 := $(if $(ALLOW_DEBUG),build/v90d-ht813-bench.uimage,$(REL)/v90d-ht813.uimage)
# DVF9919=1: the HT802 file carries a second loader, for HT802s on the
# DVF9919 (board 9610003730A, issue #115; refs/dvf9919-facts.md), built
# with that board's device tree, which it puts in place of the HT802's
# when it starts the one system image. Base and prog are then marked for
# either processor, as the stock HT802 files are. The image (for every
# model) also gets the probe (fw/probe/probe.sh): on that board, with no
# telephone line, a page to take its device tree and kernel log off it
# and to go back to stock; on any other box it ends at once. The published
# release has it since a V3.0A gave dial tone and answered with it (issue
# #115); without it the file and everything in it are the DVF9918's alone.
# An upgrade on our own Firmware page writes base only, so a V3.0A keeps the
# loader, and with it the device tree, of the file it was first installed
# with: a change to that tree reaches it through the stock page alone.
# That loader is made in the release's own recipe, once the kernel is built:
# its tree comes out of the kernel's build (on a clean tree there is none
# before that).
DTB9919     := $(KOUT)/arch/arm/boot/dts/dspg/dvf99-ht802-dvf9919.dtb
LOADER9919  := loader/build/dvf9919/loader.uimage
.PHONY: release release-image loader test-release test-v90nv test-v90nv-host test-host
loader:
	$(MAKE) -C loader
release-image:
	@mkdir -p $(REL)
	$(MAKE) kernel DEBUG= KARGS= LIST=$(CURDIR)/$(REL)/initramfs.list
	cat $(KOUT)/arch/arm/boot/zImage $(DTB) > $(REL)/v90d.zimage
	cat $(KOUT)/arch/arm/boot/zImage $(DTB813) > $(REL)/v90d-ht813.zimage
	cat $(KOUT)/arch/arm/boot/zImage $(DTB801) > $(REL)/v90d-ht801.zimage
release: loader tools/v90nv.host $(if $(ALLOW_DEBUG),,release-image)
	@test -f $(REL_ZIMAGE) || { echo "$(REL_ZIMAGE) is not there: make uimage DEBUG=1 (it builds the kernel)"; exit 1; }
	@test -f $(REL_ZIMAGE813) || { echo "$(REL_ZIMAGE813) is not there: make uimage DEBUG=1 (it builds the kernel)"; exit 1; }
	@test -f $(REL_ZIMAGE801) || { echo "$(REL_ZIMAGE801) is not there: make uimage DEBUG=1 (it builds the kernel)"; exit 1; }
	@if [ -z "$(ALLOW_DEBUG)" ] && grep -q debug.note $(REL)/initramfs.list; then echo "the release image has the bring-up shell in it"; exit 1; fi
	$(if $(DVF9919),$(MAKE) -C loader SOC=dvf9919 DTB=$(DTB9919))
	$(if $(DVF9919),tools/test_dvf9919_tree.sh $(KOUT)/scripts/dtc/dtc $(DTB) $(DTB9919))
	@mkdir -p $(REL)
	python3 tools/mkuimage.py $(REL_ZIMAGE) $(REL_UIMAGE802) $(VERSION) ht802
	python3 tools/mkuimage.py $(REL_ZIMAGE801) $(REL_UIMAGE801) $(VERSION) ht801
	python3 tools/mkuimage.py $(REL_ZIMAGE813) $(REL_UIMAGE813) $(VERSION) ht813
	python3 tools/mkgsfw.py build -o $(REL_FILE) --version $(REL_VERSION) --bits $(REL_BITS) \
	    --core loader/build/loader.uimage --base $(REL_UIMAGE802) --prog build/prog/prog.bin \
	    $(if $(DVF9919),--core-dvf9919 $(LOADER9919))
	python3 tools/mkgsfw.py verify $(REL_FILE)
	$(if $(DVF9919),python3 tools/mkgsfw.py verify $(REL_FILE) --cpu dvf9919)
	$(if $(DVF9919),python3 tools/mkgsfw.py verify $(REL_FILE) --cpu dvf9919 --generation 0 --required-bits 0000:0000:0000:03ff)
	python3 tools/mkgsfw.py build -o $(REL_FILE801) --model ht801 --version $(REL_VERSION) \
	    --core loader/build/loader.uimage --base $(REL_UIMAGE801) --prog build/prog/prog.bin
	python3 tools/mkgsfw.py verify $(REL_FILE801) --model ht801
	python3 tools/mkgsfw.py build -o $(REL_FILE813) --model ht813 --version $(REL_VERSION) \
	    --core loader/build/loader.uimage --base $(REL_UIMAGE813) --prog build/prog/prog.bin
	python3 tools/mkgsfw.py verify $(REL_FILE813) --model ht813
	@python3 tools/mkgsfw.py extract $(REL_FILE) $(REL)/flash > /dev/null
	$(MAKE) -s -C loader release-test CORE=$(CURDIR)/$(REL)/flash/ht802core.bin BASE=$(CURDIR)/$(REL)/flash/ht802base.bin ZIMAGE=$(CURDIR)/$(REL_ZIMAGE)
	$(if $(DVF9919),$(MAKE) -s -C loader release-test SOC=dvf9919 DTB=$(DTB9919) CORE=$(CURDIR)/$(REL)/flash/ht802core.dvf9919.bin BASE=$(CURDIR)/$(REL)/flash/ht802base.bin ZIMAGE=$(CURDIR)/$(REL_ZIMAGE))
	@python3 tools/test_v90nv_boot.py --make-flash $(REL)/box.bin $(REL)/box.uimage && \
	  tools/v90nv.host -f $(REL)/box.bin check $(REL_FILE) && tools/v90nv.host -f $(REL)/box.bin check $(REL_UIMAGE802); \
	  r=$$?; rm -f $(REL)/box.bin $(REL)/box.uimage; exit $$r
	@ls -l $(REL_FILE) $(REL_FILE801) $(REL_FILE813)
	@tools/roomleft.sh -f $(REL_FILE) $(REL_FILE801) $(REL_FILE813)
	@tools/roomleft.sh $(REL_UIMAGE802) $(REL_UIMAGE801) $(REL_UIMAGE813)

# The HT812 (boards 9610005015A and 9610005015B, DVF9919; BOARDS.md). Its
# firmware file is named ht81x and has one core. Its system image has its own
# flash tool (its boards and its file) and its own kernel (one more flash
# chip), and its loader carries two device trees, one for each mode of the
# Ethernet MAC (loader/boot.h, ld_pick_tree).
REL_FILE812   := $(REL)/v90d-ht812fw.bin
REL_ZIMAGE812 := $(REL)/v90d-ht812.zimage
REL_UIMAGE812 := $(REL)/v90d-ht812.uimage
DTB812        := $(KOUT)/arch/arm/boot/dts/dspg/dvf99-ht812.dtb
DTB812GMII    := $(KOUT)/arch/arm/boot/dts/dspg/dvf99-ht812-gmii.dtb
MK812         := $(MAKE) -s -C loader SOC=dvf9919 HT812=1
.PHONY: release-ht812
release-ht812: tools/v90nv-ht812.host
	@mkdir -p $(REL)
	$(MAKE) kernel HT812=1 DEBUG= DVF9919= KARGS= LIST=$(CURDIR)/$(REL)/initramfs-ht812.list
	tools/test_ht812_tree.sh $(KOUT)/scripts/dtc/dtc $(DTB9919) $(DTB812) $(DTB812GMII)
	cat $(KOUT)/arch/arm/boot/zImage $(DTB812) > $(REL_ZIMAGE812)
	$(MK812) DTB=$(DTB812) DTB_RGMII=$(DTB812GMII)
	python3 tools/mkuimage.py $(REL_ZIMAGE812) $(REL_UIMAGE812) $(VERSION) ht812
	python3 tools/mkgsfw.py build -o $(REL_FILE812) --model ht81x --version $(REL_VERSION) \
	    --core loader/build/ht812/loader.uimage --base $(REL_UIMAGE812) --prog build/prog/prog.bin
	python3 tools/mkgsfw.py verify $(REL_FILE812) --model ht81x
	python3 tools/mkgsfw.py verify $(REL_FILE812) --model ht81x --cpu '' --generation 0 --required-bits 0000:0000:0000:000f
	@python3 tools/mkgsfw.py extract $(REL_FILE812) $(REL)/flash-ht812 > /dev/null
	for t in $(DTB812) $(DTB812GMII); do \
	  $(MK812) release-test DTB=$$t CORE=$(CURDIR)/$(REL)/flash-ht812/ht81xcore.bin \
	    BASE=$(CURDIR)/$(REL)/flash-ht812/ht81xbase.bin ZIMAGE=$(CURDIR)/$(REL_ZIMAGE812) || exit 1; done
	$(MAKE) -s -C loader build/flash_decide_ht812
	V90NV=$(CURDIR)/tools/v90nv-ht812.host python3 tools/test_ht812.py $(REL_FILE812) $(REL_UIMAGE812)
	@ls -l $(REL_FILE812)
	@tools/roomleft.sh -f $(REL_FILE812)
	@tools/roomleft.sh $(REL_UIMAGE812)

# the running system's flash tool: the plain commands, and what it does to a
# box (where, confirm, to-stock, upgrade, settings, the web page's two
# actions, power cuts), for the host and for the box's processor under qemu
QEMU ?= qemu-arm-static
test-v90nv-host: tools/v90nv.host tools/test_nvcrc.host
	tools/test_nvcrc.host
	tools/test_v90nv.sh tools/v90nv.host
	@$(MAKE) -s -C loader build/flash_decide build/flash_decide_dvf9919
	python3 tools/test_v90nv_boot.py
	python3 tools/test_v90nv_prog.py
test-v90nv: test-v90nv-host tools/v90nv.arm
	tools/test_v90nv.sh tools/v90nv.arm $(QEMU)
	V90NV="$(QEMU) $(CURDIR)/tools/v90nv.arm" python3 tools/test_v90nv_boot.py
	V90NV="$(QEMU) $(CURDIR)/tools/v90nv.arm" python3 tools/test_v90nv_prog.py

# what of the release can be tested on the build machine alone: the flash
# tool built for it, the firmware file, the box's scripts (loader/ and drv/
# have their own make test)
test-host: test-v90nv-host
	tools/test_confpack.sh
	tools/test_startgood.sh
	tools/test_probe.sh
	tools/test_quiet.sh
	tools/test_bbsfetch.sh
	tools/test_fwupdate.sh
	tools/test_prog.sh
	tools/test_udhcpc.sh
	python3 tools/test_mkgsfw.py
	python3 tools/test_release.py

# everything about the release that can be tested without a box
test-release: test-host test-v90nv
	$(MAKE) -s -C loader test test-arm
