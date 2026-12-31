# v90d/srv - the server core (telephony + call + status + configuration) and
# the Linux daemon around it.
#   make test       whole calls against the simulated caller, on the host
#   make test-arm   the same cross-built, under qemu
#   make v90d       the daemon for the host;  make v90d-arm  for the box
CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L
LDLIBS  ?= -lm
BUILD   := build
ARM_CC  ?= $(wildcard $(CURDIR)/../toolchain/*/bin/arm-linux-gcc)
QEMU    ?= qemu-arm-static

# -D options in CFLAGS (the bench experiments of live/*.sh) reach the modem too
LIBV90M_DEFS ?= $(filter-out -D_POSIX_C_SOURCE%,$(filter -D%,$(CFLAGS)))
include ../libv90m.mk

# the daemon sees the library's public header only; the tests see its internals
DAEMON_INC := -I. -I../tel -I../dce -I../cfg -I../ppp -I../term -I../fw/drv $(LIBV90M_INC)
INC := -I. -I../tel -I../dce -I../dce/test -I../cfg -I../test -I../ppp -I../ppp/test -I../fw/drv $(LIBV90M_DEV_INC)
PPP_SRC := $(addprefix ../ppp/,ppp_md5.c ppp_crypto.c ppp_hdlc.c ppp_fsm.c ppp_deflate.c ppp_mppc.c ppp_mppe.c ppp_vj.c ppp.c ppp_lcp.c ppp_auth.c ppp_ipcp.c ppp_ccp.c ppp_data.c ppp_mp.c)
CFG_SRC := ../cfg/config.c ../cfg/status.c ../cfg/report.c ../cfg/rating.c ../cfg/sbuf.c ../cfg/pagetop.c ../cfg/wake.c ../cfg/zone.c
# everything portable that goes into the daemon
# (the modem and V.42: libv90modem)
CORE_SRC := srv.c ppptext.c faxstore.c faxcall.c faxlog.c linerep.c diagcap.c dialout.c callspec.c rfc2217.c console.c dclist.c dcnow.c upnp.c saturn.c stun.c bbs.c svc.c bbssig.c ed25519.c telnet.c bbsdial.c line.c ../tel/tel.c ../dce/dce.c ../dce/dce_line.c $(PPP_SRC) $(CFG_SRC)
# test side: the calling DCE and PPP client; the simulated line and caller
# are in the library's dev archive (linked last, after the sources)
SIM_SRC := ../dce/test/caller.c ../ppp/test/pppc.c $(LIBV90M_DEV)
SIM_SRC_ARM := ../dce/test/caller.c ../ppp/test/pppc.c $(LIBV90M_DEV_ARM)
HDRS := $(wildcard *.h ../core/*.h ../tel/*.h ../dce/*.h ../dce/test/*.h ../cfg/*.h ../ppp/*.h ../term/*.h) $(LIBV90M)/include/v90modem.h $(LIBV90M)/include/v90mfax.h
# the terminal menu (shared with Netstalgia's nsdiald)
TERM_SRC := $(addprefix ../term/,tscr.c tart.c guide.c tdir.c tmenu.c)

# The tests' objects: each source that every test compiles with the same
# command ($(CC) $(CFLAGS) $(INC)) is compiled once, in $(OBJ), and the tests
# link the objects in the order the sources had; the ARM twins have their
# own directory. A source from a sibling directory goes under _/
# (../tel/tel.c: $(OBJ)/_/tel/tel.o).
OBJ      := $(BUILD)/obj
OBJ_ARM  := $(BUILD)/obj-arm
src2obj   = $(patsubst %.c,$(1)/%.o,$(subst ../,_/,$(2)))
CORE_OBJ     := $(call src2obj,$(OBJ),$(CORE_SRC))
CORE_OBJ_ARM := $(call src2obj,$(OBJ_ARM),$(CORE_SRC))
SIM_OBJ      := $(call src2obj,$(OBJ),$(filter %.c,$(SIM_SRC))) $(LIBV90M_DEV)
SIM_OBJ_ARM  := $(call src2obj,$(OBJ_ARM),$(filter %.c,$(SIM_SRC_ARM))) $(LIBV90M_DEV_ARM)
$(OBJ)/%.o: %.c $(HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
$(OBJ)/_/%.o: ../%.c $(HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
$(OBJ_ARM)/%.o: %.c $(HDRS)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(INC) -c -o $@ $<
$(OBJ_ARM)/_/%.o: ../%.c $(HDRS)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(INC) -c -o $@ $<

DAEMON_SRC := main.c secondcore.c dialmark.c wideband.c ../fw/drv/rxband.c job.c ntpsvc.c faxsvc.c faxpost.c dcnowsvc.c logout.c diagjson.c diagsvc.c radius.c radsvc.c webtv.c satlink.c bbslink.c lfile.c ppplog.c ppppage.c termsvc.c dialsvc.c comhost.c sersvc.c acts.c actsvc.c l2tp.c dnsrelay.c ra6.c xlat.c clat.c update.c netsvc.c tun.c nat.c ../cfg/httpd.c ../cfg/settings.c ../cfg/firmware.c ../cfg/vpn.c ../cfg/dcprof.c $(CORE_SRC) $(TERM_SRC)
# the firmware's version, shown on the pages: one place, fw/VERSION
VERSION := $(shell cat ../fw/VERSION 2>/dev/null || echo dev)
DAEMON_DEF := -DV90D_VERSION='"$(VERSION)"'
NS_IN := test/ns_call.c tun.c $(filter-out $(call src2obj,$(OBJ),srv.c linerep.c dialout.c ../tel/tel.c ../dce/dce.c ../dce/dce_line.c),$(CORE_OBJ)) $(SIM_OBJ)

RIG_IN := ../rig/pppcall.c $(filter-out $(call src2obj,$(OBJ),srv.c faxcall.c faxlog.c linerep.c svc.c ppptext.c dialout.c ../tel/tel.c $(CFG_SRC)),$(CORE_OBJ)) $(SIM_OBJ)
RIG_IN_ARM := ../rig/pppcall.c $(filter-out $(call src2obj,$(OBJ_ARM),srv.c faxcall.c faxlog.c linerep.c svc.c ppptext.c dialout.c ../tel/tel.c $(CFG_SRC)),$(CORE_OBJ_ARM)) $(SIM_OBJ_ARM)
$(BUILD)/test_rig: test/test_rig.c $(RIG_IN) $(HDRS) ../rig/pppcall.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -I../rig -o $@ test/test_rig.c $(RIG_IN) $(LDLIBS)
$(BUILD)/arm_test_rig: test/test_rig.c $(RIG_IN_ARM) $(HDRS) ../rig/pppcall.h
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -I../rig -static -o $@ test/test_rig.c $(RIG_IN_ARM) $(LDLIBS)

# ---- the start-up recording's TLS (capup.c) --------------------------------
# mbed TLS 2.28.9, the release fw/setup.sh fetches (pinned) for the image's
# OpenVPN, built here with our own small config (capup_config.h, put in
# the tree as its include/mbedtls/config.h, so that the library and all
# that includes its headers see the one configuration). Twice: for the
# host, with a TLS server added for the tests (V90CAPUP_TEST, defined for
# every host object that includes the headers too), and for the box. The
# roots the client trusts (roots/: ISRG Root X1 and X2) are compiled in
# by mkroots.sh.
MBEDTLS_TAR := ../fw/dl/mbedtls-2.28.9.tar.bz2
MBEDTLS_A   := libmbedtls.a libmbedx509.a libmbedcrypto.a
MB_HOST     := $(BUILD)/mbedtls-host
MB_ARM      := $(BUILD)/mbedtls-arm
MB_LIBS     := -lmbedtls -lmbedx509 -lmbedcrypto
# the diagnostic upload test needs mbedtls built from fw/dl; a tree without
# the tarball (a fresh clone before fw/setup.sh) skips it with a notice
DIAGSVC_TEST := $(if $(wildcard $(MBEDTLS_TAR)),$(BUILD)/test_diagsvc)
TLS_HOST    := -DV90CAPUP_TEST -I$(MB_HOST)/include -I$(BUILD)
TLS_HOST_LD := -L$(MB_HOST)/library $(MB_LIBS)
TLS_ARM     := -I$(MB_ARM)/include -I$(BUILD)
TLS_ARM_LD  := -L$(MB_ARM)/library $(MB_LIBS)
CAPUP_DEPS  := capup.c capup.h capup_config.h $(BUILD)/capup_roots.h $(BUILD)/build_epoch.h
# the firmware's build time (UTC seconds), the earliest time of day the box
# takes as set (capup.h): SOURCE_DATE_EPOCH, else the commit's time, else
# 2026-12-01; the header is rewritten only when the value changes
BUILD_EPOCH := $(or $(SOURCE_DATE_EPOCH),$(shell git log -1 --format=%ct 2>/dev/null),1796083200)
# the tests' build time: 2024-01-01, so that their certificates can have
# lapsed after it (srv-lapsed) and before it (srv-expired)
TEST_FLOOR  := -DCAPUP_CLOCK_FLOOR=1704067200L
$(BUILD)/build_epoch.h: FORCE
	@mkdir -p $(BUILD)
	@echo '#define V90D_BUILD_EPOCH $(BUILD_EPOCH)L' > $@.part
	@if cmp -s $@.part $@; then rm -f $@.part; else mv $@.part $@; fi
FORCE:
$(MB_HOST)/.built: $(MBEDTLS_TAR) capup_config.h
	rm -rf $(MB_HOST) && mkdir -p $(MB_HOST)
	tar -xjf $(MBEDTLS_TAR) -C $(MB_HOST) --strip-components=1
	cp capup_config.h $(MB_HOST)/include/mbedtls/config.h
	$(MAKE) -s -C $(MB_HOST)/library CC="$(CC)" CFLAGS="-O2 -DV90CAPUP_TEST" $(MBEDTLS_A)
	touch $@
$(MB_ARM)/.built: $(MBEDTLS_TAR) capup_config.h
	rm -rf $(MB_ARM) && mkdir -p $(MB_ARM)
	tar -xjf $(MBEDTLS_TAR) -C $(MB_ARM) --strip-components=1
	cp capup_config.h $(MB_ARM)/include/mbedtls/config.h
	$(MAKE) -s -C $(MB_ARM)/library CC="$(ARM_CC)" AR="$(dir $(ARM_CC))arm-linux-ar" \
	  CFLAGS="-Os -ffunction-sections -fdata-sections" $(MBEDTLS_A)
	touch $@
# the pages' style sheet and script, gzipped, for ../cfg/httpd.c (made by
# ../cfg/mkpagegz.sh with the build machine's compiler, for the box too)
HOSTCC  ?= cc
PAGE_GZ := $(BUILD)/page_gz.h
$(PAGE_GZ): ../cfg/mkpagegz.sh ../cfg/page.h ../cfg/sbuf.h
	@mkdir -p $(BUILD)
	sh ../cfg/mkpagegz.sh '$(HOSTCC)' $(BUILD) > $@.part && mv $@.part $@
$(BUILD)/capup_roots.h: mkroots.sh roots/isrg-root-x1.pem roots/isrg-root-x2.pem
	@mkdir -p $(BUILD)
	sh mkroots.sh capup_roots roots/isrg-root-x1.pem roots/isrg-root-x2.pem > $@.part && mv $@.part $@
$(BUILD)/capup_testroots.h: mkroots.sh test/tls/root-rsa.pem test/tls/root-ec.pem
	@mkdir -p $(BUILD)
	sh mkroots.sh capup_testroots test/tls/root-rsa.pem test/tls/root-ec.pem > $@.part && mv $@.part $@
# the client on its own, for the tests: trusting the tests' roots, and the
# same with a clock floor in 2100 (every clock "not set")
$(BUILD)/v90capup: $(CAPUP_DEPS) $(BUILD)/capup_testroots.h $(MB_HOST)/.built
	$(CC) $(CFLAGS) $(TLS_HOST) $(TEST_FLOOR) -DV90CAPUP_TEST_ROOTS -o $@ capup.c $(TLS_HOST_LD)
$(BUILD)/v90capup-late: $(CAPUP_DEPS) $(BUILD)/capup_testroots.h $(MB_HOST)/.built
	$(CC) $(CFLAGS) $(TLS_HOST) -DV90CAPUP_TEST_ROOTS -DCAPUP_CLOCK_FLOOR=4102444800L -o $@ capup.c $(TLS_HOST_LD)
# the client as the box has it (ISRG Root X1 and X2), on the host: by hand,
#   build/v90capup-isrg netstalgia.online 443 </dev/null
# checks the real server's chain and sends nothing
$(BUILD)/v90capup-isrg: $(CAPUP_DEPS) $(MB_HOST)/.built
	$(CC) $(CFLAGS) $(TLS_HOST) -o $@ capup.c $(TLS_HOST_LD)

$(BUILD):
	@mkdir -p $@

.PHONY: test test-arm test-ns test-ns-nat test-ns-upnp test-ns-fax test-ns-idle test-ns-tun6 test-ns-late test-ns-sleep test-ns-multilink test-ns-pppd v90d v90d-arm v90d-obi clean
v90d: $(BUILD)/v90d
v90d-arm: $(BUILD)/v90d-arm
$(BUILD)/v90d: $(DAEMON_SRC) $(HDRS) ../fw/VERSION $(LIBV90M_A) $(CAPUP_DEPS) $(MB_HOST)/.built $(PAGE_GZ)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_HOST) -DCAPUP_IN_DAEMON -o $@ $(DAEMON_SRC) capup.c $(LIBV90M_A) $(TLS_HOST_LD) $(LDLIBS)
# the same daemon taking lists signed with the test key (test/bbskeys_test.h), for test/ns_call.c
$(BUILD)/v90d-nstest: $(DAEMON_SRC) $(HDRS) test/bbskeys_test.h ../fw/VERSION $(LIBV90M_A) $(CAPUP_DEPS) $(MB_HOST)/.built $(PAGE_GZ)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_HOST) -DCAPUP_IN_DAEMON -DBBS_SIG_TEST_KEY -o $@ $(DAEMON_SRC) capup.c $(LIBV90M_A) $(TLS_HOST_LD) $(LDLIBS)
# The box's daemon: what nothing calls is left out (--gc-sections: about
# 45 KB, 16 KB compressed: 41 KB of it in the libraries linked in, which
# carry one section per function), for room in the HT802's base partition.
# The modem lies in two parts of its own in the daemon, for the second
# processor core (../core/image.lds). check.py: nothing in them needs
# anything outside them, and the hot functions are where they belong.
CORE2_LD  := -Wl,-u,core_start -Wl,-T,../core/image.lds -L$(BUILD)/core -Wl,-q
$(BUILD)/core/dce_line.o: ../dce/dce_line.c $(HDRS)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(DAEMON_INC) -Os -ffunction-sections -fdata-sections -c -o $@ $<
$(BUILD)/core/core.o: ../core/core.c ../core/core.h ../core/xchg.h $(HDRS)
	@mkdir -p $(@D)
	$(ARM_CC) $(CFLAGS) $(DAEMON_INC) -I../core -Os -c -o $@ $<
$(BUILD)/core/start.o: ../core/start.S ../core/xchg.h
	@mkdir -p $(@D)
	$(ARM_CC) -I../core -c -o $@ $<
CORE2_OBJ := $(BUILD)/core/dce_line.o $(BUILD)/core/core.o $(BUILD)/core/start.o
# which functions of the library go into the second core's instruction memory; it says what stays out
$(BUILD)/core/hot.lds: ../core/hot.py ../core/hot.txt $(LIBV90M_A_ARM)
	@mkdir -p $(@D)
	python3 ../core/hot.py $(dir $(ARM_CC))arm-linux-readelf $(dir $(LIBV90M_A_ARM))obj ../core/hot.txt $@
# core/hot.txt again, for a new version of the library: about 600 calls on the host with counted functions, less than a minute
COUNT := $(LIBV90M_OUT)/count
.PHONY: hot-count
hot-count: $(LIBV90M_A_ARM)
	$(MAKE) -s -C $(LIBV90M) BUILD=$(COUNT) CFLAGS="-std=c99 -O1 -g -finstrument-functions -fno-inline -fno-optimize-sibling-calls -fno-ipa-cp -fno-ipa-sra -fno-partial-inlining" $(COUNT)/libv90modem-fax.a
	$(CC) -std=c99 -O1 -g -static -no-pie -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -I../dce -I../ppp $(LIBV90M_INC) -o $(COUNT)/calls ../core/count/calls.c ../dce/dce_line.c $(COUNT)/libv90modem-fax.a -lm
	python3 ../core/count/count.py $(COUNT)/calls $$(sed -n 's/^VERSION *:= *//p' $(LIBV90M)/Makefile) $(dir $(ARM_CC))arm-linux-readelf $(dir $(LIBV90M_A_ARM))obj ../core/hot.txt
$(BUILD)/v90d-arm: $(DAEMON_SRC) $(HDRS) $(CORE2_OBJ) ../core/image.lds $(BUILD)/core/hot.lds ../core/check.py ../fw/VERSION $(LIBV90M_A_ARM) $(CAPUP_DEPS) $(MB_ARM)/.built $(PAGE_GZ)
	$(ARM_CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_ARM) -DCAPUP_IN_DAEMON -static -Os -ffunction-sections -fdata-sections -Wl,--gc-sections $(CORE2_LD) -o $@.part $(filter-out ../dce/dce_line.c,$(DAEMON_SRC)) $(CORE2_OBJ) capup.c $(LIBV90M_A_ARM) $(TLS_ARM_LD) $(LDLIBS)
	python3 ../core/check.py $(dir $(ARM_CC))arm-linux-readelf $@.part $(BUILD)/core/hot.lds
	$(dir $(ARM_CC))arm-linux-strip -o $@ $@.part && rm $@.part
# the daemon for the Obihai OBi200 (fw/obi): the same, with the shims for its
# Linux 2.6.30 (fw/obi/compat26.c)
v90d-obi: $(BUILD)/v90d-obi
$(BUILD)/v90d-obi: $(DAEMON_SRC) $(HDRS) ../fw/VERSION $(LIBV90M_A_ARM) ../fw/obi/compat26.c $(CAPUP_DEPS) $(MB_ARM)/.built $(PAGE_GZ)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_ARM) -DCAPUP_IN_DAEMON -DHTTPD_FW_UPLOAD_MAX="(16u * 1024u * 1024u + 4096u)" -static -Os -o $@ ../fw/obi/compat26.c $(DAEMON_SRC) capup.c $(LIBV90M_A_ARM) $(TLS_ARM_LD) $(LDLIBS)
	$(dir $(ARM_CC))arm-linux-strip $@
# The real daemon in a private network namespace (needs unprivileged user
# namespaces): TUN device, NAT rule, HTTP listener, a whole call.
$(BUILD)/ns_call: $(NS_IN) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $(NS_IN) $(LDLIBS)
# The real daemon against the real pppd (test/ns_pppd.c): PPP compression
# with a peer that was not written here. pppd needs /dev/ppp and the
# kernel's ppp_deflate, so this part runs as root (sudo -n) in namespaces of
# its own, and is left out, with a line that says so, where there is no
# pppd, no password-less sudo or no ppp_deflate module.
NSP_IN := test/ns_pppd.c $(filter-out $(call src2obj,$(OBJ),srv.c linerep.c dialout.c ../tel/tel.c ../dce/dce.c ../dce/dce_line.c),$(CORE_OBJ)) $(SIM_OBJ)
$(BUILD)/ns_pppd: $(NSP_IN) $(HDRS) ../ppp/test/gen.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $(NSP_IN) $(LDLIBS)
test-ns-pppd: $(BUILD)/v90d $(BUILD)/ns_pppd
	@if ! command -v pppd >/dev/null 2>&1; then echo "  (no pppd here: the call with the real pppd is not tried)"; \
	 elif ! sudo -n true 2>/dev/null; then echo "  (no sudo without a password: the call with the real pppd is not tried)"; \
	 elif ! sudo -n modprobe ppp_deflate 2>/dev/null || ! sudo -n modprobe ppp_mppe 2>/dev/null; then echo "  (no ppp_deflate or ppp_mppe module in this kernel: the call with the real pppd is not tried)"; \
	 else d=$$(mktemp -d) && { sudo -n unshare -n -m ./$(BUILD)/ns_pppd ./$(BUILD)/v90d $$d; rc=$$?; rm -rf $$d; exit $$rc; }; fi

# The Firmware page end to end takes the image's flash tool built for the
# host and a file that stands for the flash (fw/tools); without python3 or
# fw/ that part is left out.
FW_NV := ../fw/tools/v90nv.host
$(BUILD)/ns_nat: test/ns_nat.c nat.c nat.h job.c job.h tun.c tun.h ../ppp/ppp_hdlc.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/ns_nat.c nat.c job.c tun.c ../ppp/ppp_hdlc.c
test-ns-nat: $(BUILD)/ns_nat
	unshare -Urn ./$(BUILD)/ns_nat
$(BUILD)/ns_upnp: test/ns_upnp.c upnp.c upnp.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/ns_upnp.c upnp.c
test-ns-upnp: $(BUILD)/ns_upnp
	unshare -Urn ./$(BUILD)/ns_upnp $(BUILD)
$(BUILD)/ns_fax: test/ns_fax.c $(CFG_SRC) $(LIBV90M_A) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(INC) -o $@ test/ns_fax.c $(CFG_SRC) $(LIBV90M_A) $(LDLIBS)
test-ns-fax: $(BUILD)/v90d $(BUILD)/ns_fax
	unshare -Urn ./$(BUILD)/ns_fax ./$(BUILD)/v90d $(BUILD)
# the system calls of the daemon while nothing happens
$(BUILD)/ns_idle: test/ns_idle.c $(CFG_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(INC) -o $@ test/ns_idle.c $(CFG_SRC) $(LDLIBS)
test-ns-idle: $(BUILD)/v90d $(BUILD)/ns_idle
	unshare -Urn ./$(BUILD)/ns_idle ./$(BUILD)/v90d $(BUILD)
# no IPv6 on the device of a client
$(BUILD)/ns_tun6: test/ns_tun6.c tun.c $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(INC) -o $@ test/ns_tun6.c tun.c ../ppp/ppp_hdlc.c $(LDLIBS)
test-ns-tun6: $(BUILD)/ns_tun6
	unshare -Urn ./$(BUILD)/ns_tun6
# the lines' blocks answered in time while the receive filter is looked after
$(BUILD)/ns_late: test/ns_late.c ../fw/drv/rxband.c $(CFG_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(INC) -o $@ test/ns_late.c ../fw/drv/rxband.c $(CFG_SRC) $(LDLIBS)
test-ns-late: $(BUILD)/v90d $(BUILD)/ns_late
	unshare -Urnm ./$(BUILD)/ns_late ./$(BUILD)/v90d $(BUILD)
# lines that sleep on hook, against lines that do not
$(BUILD)/ns_sleep: test/ns_sleep.c line.c ../fw/drv/pump.c ../fw/drv/pump.h $(CFG_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(INC) -o $@ test/ns_sleep.c line.c ../fw/drv/pump.c $(CFG_SRC) $(LDLIBS)
test-ns-sleep: $(BUILD)/v90d $(BUILD)/ns_sleep
	unshare -Urn ./$(BUILD)/ns_sleep ./$(BUILD)/v90d $(BUILD)
# a client with two modems on both lines, and the TUN devices when one goes
NSM_IN := test/ns_multilink.c tun.c ../ppp/ppp_hdlc.c $(CFG_SRC)
$(BUILD)/ns_multilink: $(NSM_IN) test/mlclient.h $(LIBV90M_A) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(INC) -o $@ $(NSM_IN) $(LIBV90M_A) $(LDLIBS)
test-ns-multilink: $(BUILD)/v90d $(BUILD)/ns_multilink
	unshare -Urn ./$(BUILD)/ns_multilink ./$(BUILD)/v90d $(BUILD)

test-ns: $(BUILD)/v90d-nstest $(BUILD)/ns_call test-ns-nat test-ns-upnp test-ns-fax test-ns-idle test-ns-tun6 test-ns-late test-ns-sleep test-ns-multilink
	@$(MAKE) -s -C ../fw tools/v90nv.host && python3 ../fw/tools/test_v90nv_boot.py --make-flash $(BUILD)/ns_flash.bin $(BUILD)/ns_new.uimage \
	  || echo "  (no flash tool or no python3: the Firmware page is not tried)"
	unshare -Urn ./$(BUILD)/ns_call ./$(BUILD)/v90d-nstest $(BUILD) $$(test -f $(BUILD)/ns_flash.bin && test -x $(FW_NV) && echo $(FW_NV) $(BUILD)/ns_flash.bin $(BUILD)/ns_new.uimage)
	@rm -f $(BUILD)/ns_flash.bin
	@$(MAKE) -s test-ns-pppd

test: $(BUILD)/test_secondcore $(BUILD)/test_l2tp $(BUILD)/test_reports $(BUILD)/test_srv $(BUILD)/test_tickwork $(BUILD)/test_rig $(BUILD)/test_orig $(BUILD)/test_multilink $(BUILD)/test_dialout $(BUILD)/test_rfc2217 $(BUILD)/test_update $(BUILD)/test_acts $(BUILD)/test_dnsrelay $(BUILD)/test_ra6 $(BUILD)/test_xlat $(BUILD)/test_webtv $(BUILD)/test_wideband $(BUILD)/test_radius $(BUILD)/test_radsvc $(DIAGSVC_TEST) $(BUILD)/test_logout $(BUILD)/test_job $(BUILD)/test_ntpsvc $(BUILD)/test_dcnowsvc $(BUILD)/test_tun $(BUILD)/test_nat $(BUILD)/test_dialsvc $(BUILD)/test_sersvc $(BUILD)/test_ppplog $(BUILD)/test_ppppage $(BUILD)/test_lfile $(BUILD)/test_netsvc $(BUILD)/test_satlink $(BUILD)/test_faxstore $(BUILD)/test_faxsvc $(BUILD)/test_faxpost $(BUILD)/test_faxdec $(BUILD)/test_fax $(BUILD)/test_dialmark
	./$(BUILD)/test_l2tp
	./$(BUILD)/test_faxstore
	./$(BUILD)/test_faxsvc
	./$(BUILD)/test_faxpost
	./$(BUILD)/test_faxdec $(BUILD)
	./$(BUILD)/test_fax
	./$(BUILD)/test_dialmark
	./$(BUILD)/test_reports
	./$(BUILD)/test_srv
	./$(BUILD)/test_tickwork
	./$(BUILD)/test_secondcore
	./$(BUILD)/test_xlat
	./$(BUILD)/test_acts
	./$(BUILD)/test_webtv
	./$(BUILD)/test_wideband
	./$(BUILD)/test_dnsrelay
	./$(BUILD)/test_ra6
	./$(BUILD)/test_update
	./$(BUILD)/test_logout
	./$(BUILD)/test_job
	./$(BUILD)/test_ntpsvc
	./$(BUILD)/test_dcnowsvc
	./$(BUILD)/test_lfile
	./$(BUILD)/test_netsvc
	./$(BUILD)/test_satlink
	./$(BUILD)/test_tun
	./$(BUILD)/test_nat
ifneq ($(DIAGSVC_TEST),)
	./$(BUILD)/test_diagsvc
else
	@echo "test_diagsvc: SKIPPED, $(MBEDTLS_TAR) is not here (fw/setup.sh fetches it)"
endif
	./$(BUILD)/test_rig
	./$(BUILD)/test_orig
	./$(BUILD)/test_multilink
	./$(BUILD)/test_rfc2217
	./$(BUILD)/test_dialout
	./$(BUILD)/test_dialsvc
	./$(BUILD)/test_sersvc
	./$(BUILD)/test_ppplog
	./$(BUILD)/test_ppppage
	./$(BUILD)/test_radius
	./$(BUILD)/test_radsvc
# the same tests under AddressSanitizer and UndefinedBehaviorSanitizer, in a
# build directory of their own; any report fails the run. Warnings are shown
# but not fatal here: gcc's -fsanitize=undefined hides value ranges from its
# warnings and they report what cannot happen (gcc's manual advises against
# -Werror with sanitizers); the plain build keeps -Werror.
ASAN_FLAGS ?= -fsanitize=address,undefined -fno-omit-frame-pointer -O1 -g -Wno-error
.PHONY: test-asan
test-asan:
	@UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(MAKE) BUILD=build-asan CFLAGS="$(CFLAGS) $(ASAN_FLAGS)" test

test-arm: $(BUILD)/arm_test_l2tp $(BUILD)/arm_test_srv $(BUILD)/arm_test_tickwork $(BUILD)/arm_test_rig $(BUILD)/arm_test_orig $(BUILD)/arm_test_multilink $(BUILD)/arm_test_dialout $(BUILD)/arm_test_rfc2217 $(BUILD)/arm_test_update $(BUILD)/arm_test_acts $(BUILD)/arm_test_dnsrelay $(BUILD)/arm_test_ra6 $(BUILD)/arm_test_xlat $(BUILD)/arm_test_webtv $(BUILD)/arm_test_wideband $(BUILD)/arm_test_radius $(BUILD)/arm_test_radsvc $(BUILD)/arm_test_logout $(BUILD)/arm_test_job $(BUILD)/arm_test_ntpsvc $(BUILD)/arm_test_dcnowsvc $(BUILD)/arm_test_tun $(BUILD)/arm_test_nat $(BUILD)/arm_test_dialsvc $(BUILD)/arm_test_sersvc $(BUILD)/arm_test_ppplog $(BUILD)/arm_test_ppppage $(BUILD)/arm_test_lfile $(BUILD)/arm_test_netsvc $(BUILD)/arm_test_satlink $(BUILD)/arm_test_faxstore $(BUILD)/arm_test_faxsvc $(BUILD)/arm_test_fax
	$(QEMU) ./$(BUILD)/arm_test_l2tp
	$(QEMU) ./$(BUILD)/arm_test_faxstore
	$(QEMU) ./$(BUILD)/arm_test_faxsvc
	$(QEMU) ./$(BUILD)/arm_test_fax
	$(QEMU) ./$(BUILD)/arm_test_srv
	$(QEMU) ./$(BUILD)/arm_test_tickwork
	$(QEMU) ./$(BUILD)/arm_test_xlat
	$(QEMU) ./$(BUILD)/arm_test_acts
	$(QEMU) ./$(BUILD)/arm_test_webtv
	$(QEMU) ./$(BUILD)/arm_test_wideband
	$(QEMU) ./$(BUILD)/arm_test_dnsrelay
	$(QEMU) ./$(BUILD)/arm_test_ra6
	$(QEMU) ./$(BUILD)/arm_test_update
	$(QEMU) ./$(BUILD)/arm_test_logout
	$(QEMU) ./$(BUILD)/arm_test_job
	$(QEMU) ./$(BUILD)/arm_test_ntpsvc
	$(QEMU) ./$(BUILD)/arm_test_dcnowsvc
	$(QEMU) ./$(BUILD)/arm_test_lfile
	$(QEMU) ./$(BUILD)/arm_test_netsvc
	$(QEMU) ./$(BUILD)/arm_test_satlink
	$(QEMU) ./$(BUILD)/arm_test_tun
	$(QEMU) ./$(BUILD)/arm_test_nat
	$(QEMU) ./$(BUILD)/arm_test_rig
	$(QEMU) ./$(BUILD)/arm_test_orig
	$(QEMU) ./$(BUILD)/arm_test_multilink
	$(QEMU) ./$(BUILD)/arm_test_rfc2217
	$(QEMU) ./$(BUILD)/arm_test_dialout
	$(QEMU) ./$(BUILD)/arm_test_dialsvc
	$(QEMU) ./$(BUILD)/arm_test_sersvc
	$(QEMU) ./$(BUILD)/arm_test_ppplog
	$(QEMU) ./$(BUILD)/arm_test_ppppage
	$(QEMU) ./$(BUILD)/arm_test_radius
	$(QEMU) ./$(BUILD)/arm_test_radsvc
$(BUILD)/test_dialout: test/test_dialout.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dialout.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_dialout: test/test_dialout.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_dialout.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
# the dial-out modem's glue (dialsvc.c) on a pseudo-terminal for its line
$(BUILD)/test_dialsvc: test/test_dialsvc.c dialsvc.c comhost.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dialsvc.c dialsvc.c comhost.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_dialsvc: test/test_dialsvc.c dialsvc.c comhost.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_dialsvc.c dialsvc.c comhost.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
# a phone port as a modem on a serial port, a whole call at each end
$(BUILD)/test_sersvc: test/test_sersvc.c sersvc.c comhost.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_sersvc.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_sersvc: test/test_sersvc.c sersvc.c comhost.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_sersvc.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
# the PPP log's store and text
$(BUILD)/test_ppplog: test/test_ppplog.c ppplog.c ppptext.c ../cfg/sbuf.c $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_ppplog.c ppptext.c ../cfg/sbuf.c $(LDLIBS)
$(BUILD)/arm_test_ppplog: test/test_ppplog.c ppplog.c ppptext.c ../cfg/sbuf.c $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_ppplog.c ppptext.c ../cfg/sbuf.c $(LDLIBS)
# the PPP pages
$(BUILD)/test_ppppage: test/test_ppppage.c ppppage.c ppplog.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_ppppage.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_ppppage: test/test_ppppage.c ppppage.c ppplog.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_ppppage.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
# the network services and the match server's side, their programs stood in
# for (each test includes its .c and looks at its state)
NETSVC_SRC := nat.c job.c tun.c webtv.c ../cfg/vpn.c
$(BUILD)/test_netsvc: test/test_netsvc.c netsvc.c $(NETSVC_SRC) $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_netsvc.c $(NETSVC_SRC) $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_netsvc: test/test_netsvc.c netsvc.c $(NETSVC_SRC) $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_netsvc.c $(NETSVC_SRC) $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
$(BUILD)/test_satlink: test/test_satlink.c satlink.c job.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_satlink.c job.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_satlink: test/test_satlink.c satlink.c job.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_satlink.c job.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
# the RADIUS client's packets, and the client against a server on 127.0.0.1
RAD_SRC := radius.c ../ppp/ppp_md5.c ../ppp/ppp_crypto.c ../cfg/wake.c
$(BUILD)/test_radius: test/test_radius.c test/radsrv.h radius.c radius.h $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_radius.c $(RAD_SRC) $(LDLIBS)
$(BUILD)/arm_test_radius: test/test_radius.c test/radsrv.h radius.c radius.h $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_radius.c $(RAD_SRC) $(LDLIBS)
# whole calls through the daemon's RADIUS glue (radsvc.c) to a server on 127.0.0.1
$(BUILD)/test_radsvc: test/test_radsvc.c test/radsrv.h radsvc.c radsvc.h radius.c radius.h $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_radsvc.c radsvc.c radius.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_radsvc: test/test_radsvc.c test/radsrv.h radsvc.c radsvc.h radius.c radius.h $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_radsvc.c radsvc.c radius.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
$(BUILD)/test_rfc2217: test/test_rfc2217.c rfc2217.c rfc2217.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_rfc2217.c rfc2217.c $(LDLIBS)
$(BUILD)/arm_test_rfc2217: test/test_rfc2217.c rfc2217.c rfc2217.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_rfc2217.c rfc2217.c $(LDLIBS)
$(BUILD)/test_multilink: test/test_multilink.c test/mlclient.h test/radsrv.h radsvc.c radius.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_multilink.c radsvc.c radius.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_multilink: test/test_multilink.c test/mlclient.h test/radsrv.h radsvc.c radius.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_multilink.c radsvc.c radius.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
$(BUILD)/test_orig: test/test_orig.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_orig.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_orig: test/test_orig.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_orig.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)

$(BUILD)/test_webtv: test/test_webtv.c webtv.c webtv.h bbsdial.c bbsdial.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_webtv.c webtv.c bbsdial.c $(LDLIBS)
$(BUILD)/arm_test_webtv: test/test_webtv.c webtv.c webtv.h bbsdial.c bbsdial.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_webtv.c webtv.c bbsdial.c $(LDLIBS)
$(BUILD)/test_wideband: test/test_wideband.c wideband.c wideband.h ../fw/drv/rxband.c ../fw/drv/rxband.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_wideband.c wideband.c ../fw/drv/rxband.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/arm_test_wideband: test/test_wideband.c wideband.c wideband.h ../fw/drv/rxband.c ../fw/drv/rxband.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_wideband.c wideband.c ../fw/drv/rxband.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/test_acts: test/test_acts.c acts.c acts.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_acts.c acts.c $(LDLIBS)
$(BUILD)/arm_test_acts: test/test_acts.c acts.c acts.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_acts.c acts.c $(LDLIBS)
$(BUILD)/test_dnsrelay: test/test_dnsrelay.c dnsrelay.c dnsrelay.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dnsrelay.c dnsrelay.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/arm_test_dnsrelay: test/test_dnsrelay.c dnsrelay.c dnsrelay.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_dnsrelay.c dnsrelay.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/test_ra6: test/test_ra6.c ra6.c ra6.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_ra6.c ra6.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/arm_test_ra6: test/test_ra6.c ra6.c ra6.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_ra6.c ra6.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/test_xlat: test/test_xlat.c xlat.c xlat.h bbsdial.c bbsdial.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_xlat.c xlat.c bbsdial.c $(LDLIBS)
$(BUILD)/arm_test_xlat: test/test_xlat.c xlat.c xlat.h bbsdial.c bbsdial.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_xlat.c xlat.c bbsdial.c $(LDLIBS)

# A synthetic credential, even when the developer has provisioned a real one.
# test_reports has flags of its own (the daemon's includes, its version,
# sections): its objects are in a directory of their own, compiled with them.
OBJ_REP   := $(BUILD)/obj-reports
REP_SRC   := test/test_reports.c job.c logout.c srv.c ppptext.c faxstore.c faxcall.c faxlog.c faxsvc.c faxpost.c linerep.c diagjson.c diagcap.c diagsvc.c callspec.c dcnowsvc.c ../cfg/httpd.c ../cfg/dcprof.c $(CFG_SRC) ../dce/dce.c ../dce/dce_line.c
REP_OBJ   := $(call src2obj,$(OBJ_REP),$(REP_SRC))
REP_FLAGS := $(CFLAGS) $(DAEMON_INC) -I$(BUILD)/synthetic -I$(BUILD) $(DAEMON_DEF) -ffunction-sections -fdata-sections
REP_DEPS  := main.c logout.h $(HDRS) $(BUILD)/build_epoch.h $(PAGE_GZ) $(BUILD)/synthetic/diagtoken.h
$(BUILD)/synthetic/diagtoken.h: FORCE
	@mkdir -p $(@D)
	@echo '#define FIRMWARE_TOKEN "synthetic"' >$@.part
	@echo '#define FULL_CALL_TOKEN "synthetic-full"' >>$@.part
	@if cmp -s $@.part $@; then rm -f $@.part; else mv $@.part $@; fi
$(OBJ_REP)/%.o: %.c $(REP_DEPS)
	@mkdir -p $(@D)
	$(CC) $(REP_FLAGS) -c -o $@ $<
$(OBJ_REP)/_/%.o: ../%.c $(REP_DEPS)
	@mkdir -p $(@D)
	$(CC) $(REP_FLAGS) -c -o $@ $<
# AddressSanitizer keeps every global it guards, so main.c's unused service
# table would pull in the whole daemon, and dce.c's table for its line half
# all of PPP: the globals of these two files are not guarded.
$(OBJ_REP)/test/test_reports.o $(OBJ_REP)/_/dce/dce.o: REP_FLAGS += $(if $(findstring fsanitize=address,$(CFLAGS)),--param asan-globals=0)
$(BUILD)/test_reports: $(REP_OBJ) $(LIBV90M_A)
	$(CC) $(REP_FLAGS) -Wl,--gc-sections -o $@ $(REP_OBJ) $(LIBV90M_A) $(LDLIBS)

$(BUILD)/test_diagsvc: test/test_diagsvc.c diagsvc.c diagsvc.h job.c ../cfg/config.c ../cfg/sbuf.c $(HDRS) $(BUILD)/v90capup $(BUILD)/v90capup-late $(BUILD)/capup_roots.h $(MB_HOST)/.built $(wildcard test/tls/*.pem)
	$(CC) $(CFLAGS) $(INC) $(TLS_HOST) $(TEST_FLOOR) -o $@ test/test_diagsvc.c diagsvc.c job.c ../cfg/config.c ../cfg/sbuf.c ../cfg/wake.c ../cfg/zone.c $(TLS_HOST_LD) $(LDLIBS)
# the network time, with a script in ntpd's place
NTP_WITH := job.c ../cfg/config.c ../cfg/sbuf.c ../cfg/zone.c ../cfg/wake.c
$(BUILD)/test_ntpsvc: test/test_ntpsvc.c ntpsvc.c ntpsvc.h $(NTP_WITH) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_ntpsvc.c $(NTP_WITH) $(LDLIBS)
$(BUILD)/arm_test_ntpsvc: test/test_ntpsvc.c ntpsvc.c ntpsvc.h $(NTP_WITH) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_ntpsvc.c $(NTP_WITH) $(LDLIBS)
$(BUILD)/test_logout: test/test_logout.c logout.c logout.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_logout.c logout.c $(LDLIBS)
$(BUILD)/arm_test_logout: test/test_logout.c logout.c logout.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_logout.c logout.c $(LDLIBS)
# the daemon's jobs: programs run without fork() (job.h)
$(BUILD)/test_job: test/test_job.c job.c job.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_job.c job.c $(LDLIBS)
$(BUILD)/arm_test_job: test/test_job.c job.c job.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_job.c job.c $(LDLIBS)
# the Dreamcast Now profile's runner: wget children, a fake one here (dcnowsvc.h)
DCNOWSVC_SRC := dcnowsvc.c job.c ../cfg/dcprof.c ../cfg/sbuf.c ../ppp/ppp_md5.c
$(BUILD)/test_dcnowsvc: test/test_dcnowsvc.c $(DCNOWSVC_SRC) dcnowsvc.h job.h ../cfg/dcprof.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dcnowsvc.c $(DCNOWSVC_SRC) $(LDLIBS)
$(BUILD)/arm_test_dcnowsvc: test/test_dcnowsvc.c $(DCNOWSVC_SRC) dcnowsvc.h job.h ../cfg/dcprof.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_dcnowsvc.c $(DCNOWSVC_SRC) $(LDLIBS)
# the lists read through zcat (the image's list of boards is gzipped)
LFILE_SRC := lfile.c job.c bbs.c bbssig.c ed25519.c
$(BUILD)/test_lfile: test/test_lfile.c $(LFILE_SRC) lfile.h job.h bbs.h bbssig.h ../lists/bbs.txt | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_lfile.c $(LFILE_SRC) $(LDLIBS)
$(BUILD)/arm_test_lfile: test/test_lfile.c $(LFILE_SRC) lfile.h job.h bbs.h bbssig.h ../lists/bbs.txt | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_lfile.c $(LFILE_SRC) $(LDLIBS)
# a frame on a terminal (tun.c's PPP way) finished later, never waited for
$(BUILD)/test_tun: test/test_tun.c tun.c tun.h ../ppp/ppp_hdlc.c | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_tun.c tun.c ../ppp/ppp_hdlc.c $(LDLIBS)
$(BUILD)/arm_test_tun: test/test_tun.c tun.c tun.h ../ppp/ppp_hdlc.c | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_tun.c tun.c ../ppp/ppp_hdlc.c $(LDLIBS)
# the nftables batches of nat.c, built and checked, never sent
$(BUILD)/test_nat: test/test_nat.c nat.c nat.h job.c job.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_nat.c job.c $(LDLIBS)
$(BUILD)/arm_test_nat: test/test_nat.c nat.c nat.h job.c job.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_nat.c job.c $(LDLIBS)
$(BUILD)/test_update: test/test_update.c update.c update.h job.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_update.c update.c job.c ../cfg/wake.c $(LDLIBS)
$(BUILD)/arm_test_update: test/test_update.c update.c update.h job.c $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_update.c update.c job.c ../cfg/wake.c $(LDLIBS)
# the store of received faxes
$(BUILD)/test_faxstore: test/test_faxstore.c faxstore.c $(LIBV90M_DEV) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_faxstore.c faxstore.c $(LIBV90M_DEV) $(LDLIBS)
$(BUILD)/arm_test_faxstore: test/test_faxstore.c faxstore.c $(LIBV90M_DEV_ARM) $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_faxstore.c faxstore.c $(LIBV90M_DEV_ARM) $(LDLIBS)
# the fax page's script against the library, with node (on the host only)
$(BUILD)/test_faxdec: test/test_faxdec.c ../cfg/page.h ../test/test.h $(LIBV90M_DEV) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_faxdec.c $(LIBV90M_DEV) $(LDLIBS)
# faxes sent on, the test itself standing for the programs (on the host only:
# under qemu a program cannot start itself again)
FAXPOST_SRC := faxpost.c faxstore.c job.c $(CFG_SRC)
$(BUILD)/test_faxpost: test/test_faxpost.c $(FAXPOST_SRC) $(LIBV90M_DEV) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_faxpost.c $(FAXPOST_SRC) $(LIBV90M_DEV) $(LDLIBS)
# the fax page's side of the daemon
$(BUILD)/test_faxsvc: test/test_faxsvc.c faxsvc.c faxpost.c job.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_faxsvc.c faxsvc.c faxpost.c job.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_faxsvc: test/test_faxsvc.c faxsvc.c faxpost.c job.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_faxsvc.c faxsvc.c faxpost.c job.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
# whole fax calls through the server
$(BUILD)/test_fax: test/test_fax.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_fax.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/test_dialmark: test/test_dialmark.c dialmark.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dialmark.c dialmark.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_fax: test/test_fax.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_fax.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
$(BUILD)/test_srv: test/test_srv.c diagjson.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_srv.c diagjson.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
# the work of one block of the daemon's loop, through two calls
$(BUILD)/test_tickwork: test/test_tickwork.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_tickwork.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
# fixed addresses: the exchange area holds pointers in 32 bits
$(BUILD)/test_secondcore: test/test_secondcore.c secondcore.c ../core/core.c ../fw/drv/core2.c ../fw/drv/pump.c $(CORE_OBJ) $(SIM_OBJ) $(HDRS) $(wildcard ../core/*.h) ../fw/drv/core2.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -DSECONDCORE_TEST -no-pie $(INC) -I../core -o $@ test/test_secondcore.c secondcore.c ../fw/drv/core2.c ../fw/drv/pump.c $(CORE_OBJ) $(SIM_OBJ) $(LDLIBS)
$(BUILD)/arm_test_tickwork: test/test_tickwork.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_tickwork.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
$(BUILD)/arm_test_srv: test/test_srv.c diagjson.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_srv.c diagjson.c $(CORE_OBJ_ARM) $(SIM_OBJ_ARM) $(LDLIBS)
clean:
	rm -rf $(BUILD) build-asan

.PHONY: check-diag-token
$(BUILD)/diagtoken.h: check-diag-token mkdiagtoken.py
	@mkdir -p $(BUILD)
	@python3 mkdiagtoken.py
$(BUILD)/v90d $(BUILD)/v90d-arm $(BUILD)/v90d-obi $(BUILD)/v90d-nstest: $(BUILD)/diagtoken.h

L2TP_TEST := test/test_l2tp.c ../ppp/ppp_hdlc.c ../ppp/ppp_md5.c ../cfg/wake.c
$(BUILD)/test_l2tp: $(L2TP_TEST) l2tp.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $(L2TP_TEST)
$(BUILD)/arm_test_l2tp: $(L2TP_TEST) l2tp.c $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ $(L2TP_TEST)

# ---- fuzz targets (fuzz/, test/fuzz.mk): make fuzz [FUZZ_SECONDS=60], make fuzz-smoke
FUZZ_TARGETS         := fz_dnsrelay fz_radius fz_l2tp fz_ra6 fz_stun fz_upnp fz_saturn fz_xlat fz_telnet fz_lists
FUZZ_SRC_fz_dnsrelay := dnsrelay.c ../cfg/wake.c
FUZZ_SRC_fz_radius   := $(RAD_SRC)
FUZZ_SRC_fz_l2tp     := ../ppp/ppp_hdlc.c ../ppp/ppp_md5.c ../cfg/wake.c
FUZZ_DEP_fz_l2tp     := l2tp.c $(HDRS)
FUZZ_SRC_fz_ra6      := ra6.c ../cfg/wake.c
FUZZ_SRC_fz_stun     := stun.c
FUZZ_SRC_fz_upnp     := upnp.c
FUZZ_SRC_fz_saturn   := saturn.c
FUZZ_SRC_fz_xlat     := xlat.c bbsdial.c
FUZZ_SRC_fz_telnet   := telnet.c rfc2217.c bbs.c
FUZZ_SRC_fz_lists    := bbs.c bbssig.c ed25519.c dclist.c
FUZZ_MAX_fz_radius   := 4200
FUZZ_MAX_fz_lists    := 16384
include ../test/fuzz.mk
