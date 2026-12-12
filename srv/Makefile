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
DAEMON_INC := -I. -I../tel -I../dce -I../cfg -I../ppp -I../term $(LIBV90M_INC)
INC := -I. -I../tel -I../dce -I../dce/test -I../cfg -I../test -I../ppp -I../ppp/test $(LIBV90M_DEV_INC)
PPP_SRC := $(addprefix ../ppp/,ppp_md5.c ppp_crypto.c ppp_hdlc.c ppp_fsm.c ppp_deflate.c ppp_mppc.c ppp_mppe.c ppp_vj.c ppp.c)
CFG_SRC := ../cfg/config.c ../cfg/status.c
# everything portable that goes into the daemon
# (the modem and V.42: libv90modem)
CORE_SRC := srv.c diagcap.c dialout.c callspec.c rfc2217.c console.c dclist.c dcnow.c upnp.c saturn.c stun.c bbs.c svc.c bbssig.c ed25519.c telnet.c bbsdial.c line.c ../tel/tel.c ../dce/dce.c $(PPP_SRC) $(CFG_SRC)
# test side: the calling DCE and PPP client; the simulated line and caller
# are in the library's dev archive (linked last, after the sources)
SIM_SRC := ../dce/test/caller.c ../ppp/test/pppc.c $(LIBV90M_DEV)
SIM_SRC_ARM := ../dce/test/caller.c ../ppp/test/pppc.c $(LIBV90M_DEV_ARM)
HDRS := $(wildcard *.h ../tel/*.h ../dce/*.h ../dce/test/*.h ../cfg/*.h ../ppp/*.h ../term/*.h) $(LIBV90M)/include/v90modem.h
# the terminal menu (shared with Netstalgia's nsdiald)
TERM_SRC := $(addprefix ../term/,tscr.c tart.c guide.c tdir.c tmenu.c)

DAEMON_SRC := main.c diagjson.c diagsvc.c radius.c radsvc.c webtv.c satlink.c bbslink.c termsvc.c dialsvc.c acts.c actsvc.c l2tp.c dnsrelay.c ra6.c xlat.c clat.c update.c netsvc.c tun.c nat.c ../cfg/httpd.c ../cfg/settings.c ../cfg/firmware.c ../cfg/vpn.c $(CORE_SRC) $(TERM_SRC)
# the firmware's version, shown on the pages: one place, fw/VERSION
VERSION := $(shell cat ../fw/VERSION 2>/dev/null || echo dev)
DAEMON_DEF := -DV90D_VERSION='"$(VERSION)"'
NS_SRC := test/ns_call.c tun.c $(filter-out srv.c dialout.c ../tel/tel.c ../dce/dce.c,$(CORE_SRC)) $(SIM_SRC)

RIG_SRC := ../rig/pppcall.c $(filter-out srv.c svc.c dialout.c ../tel/tel.c $(CFG_SRC),$(CORE_SRC)) $(SIM_SRC)
RIG_SRC_ARM := ../rig/pppcall.c $(filter-out srv.c svc.c dialout.c ../tel/tel.c $(CFG_SRC),$(CORE_SRC)) $(SIM_SRC_ARM)
$(BUILD)/test_rig: test/test_rig.c $(RIG_SRC) $(HDRS) ../rig/pppcall.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -I../rig -o $@ test/test_rig.c $(RIG_SRC) $(LDLIBS)
$(BUILD)/arm_test_rig: test/test_rig.c $(RIG_SRC_ARM) $(HDRS) ../rig/pppcall.h
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -I../rig -static -o $@ test/test_rig.c $(RIG_SRC_ARM) $(LDLIBS)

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

.PHONY: test test-arm test-ns test-ns-nat test-ns-upnp test-ns-pppd v90d v90d-arm v90d-obi clean
v90d: $(BUILD)/v90d
v90d-arm: $(BUILD)/v90d-arm
$(BUILD)/v90d: $(DAEMON_SRC) $(HDRS) ../fw/VERSION $(LIBV90M_A) $(CAPUP_DEPS) $(MB_HOST)/.built
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_HOST) -DCAPUP_IN_DAEMON -o $@ $(DAEMON_SRC) capup.c $(LIBV90M_A) $(TLS_HOST_LD) $(LDLIBS)
# the same daemon taking lists signed with the test key (test/bbskeys_test.h), for test/ns_call.c
$(BUILD)/v90d-nstest: $(DAEMON_SRC) $(HDRS) test/bbskeys_test.h ../fw/VERSION $(LIBV90M_A) $(CAPUP_DEPS) $(MB_HOST)/.built
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_HOST) -DCAPUP_IN_DAEMON -DBBS_SIG_TEST_KEY -o $@ $(DAEMON_SRC) capup.c $(LIBV90M_A) $(TLS_HOST_LD) $(LDLIBS)
$(BUILD)/v90d-arm: $(DAEMON_SRC) $(HDRS) ../fw/VERSION $(LIBV90M_A_ARM) $(CAPUP_DEPS) $(MB_ARM)/.built
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_ARM) -DCAPUP_IN_DAEMON -static -Os -o $@ $(DAEMON_SRC) capup.c $(LIBV90M_A_ARM) $(TLS_ARM_LD) $(LDLIBS)
	$(dir $(ARM_CC))arm-linux-strip $@
# the daemon for the Obihai OBi200 (fw/obi): the same, with the shims for its
# Linux 2.6.30 (fw/obi/compat26.c)
v90d-obi: $(BUILD)/v90d-obi
$(BUILD)/v90d-obi: $(DAEMON_SRC) $(HDRS) ../fw/VERSION $(LIBV90M_A_ARM) ../fw/obi/compat26.c $(CAPUP_DEPS) $(MB_ARM)/.built
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(DAEMON_DEF) $(DAEMON_INC) $(TLS_ARM) -DCAPUP_IN_DAEMON -DHTTPD_FW_UPLOAD_MAX="(16u * 1024u * 1024u + 4096u)" -static -Os -o $@ ../fw/obi/compat26.c $(DAEMON_SRC) capup.c $(LIBV90M_A_ARM) $(TLS_ARM_LD) $(LDLIBS)
	$(dir $(ARM_CC))arm-linux-strip $@
# The real daemon in a private network namespace (needs unprivileged user
# namespaces): TUN device, NAT rule, HTTP listener, a whole call.
$(BUILD)/ns_call: $(NS_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $(NS_SRC) $(LDLIBS)
# The real daemon against the real pppd (test/ns_pppd.c): PPP compression
# with a peer that was not written here. pppd needs /dev/ppp and the
# kernel's ppp_deflate, so this part runs as root (sudo -n) in namespaces of
# its own, and is left out, with a line that says so, where there is no
# pppd, no password-less sudo or no ppp_deflate module.
NSP_SRC := test/ns_pppd.c $(filter-out srv.c dialout.c ../tel/tel.c ../dce/dce.c,$(CORE_SRC)) $(SIM_SRC)
$(BUILD)/ns_pppd: $(NSP_SRC) $(HDRS) ../ppp/test/gen.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $(NSP_SRC) $(LDLIBS)
test-ns-pppd: $(BUILD)/v90d $(BUILD)/ns_pppd
	@if ! command -v pppd >/dev/null 2>&1; then echo "  (no pppd here: the call with the real pppd is not tried)"; \
	 elif ! sudo -n true 2>/dev/null; then echo "  (no sudo without a password: the call with the real pppd is not tried)"; \
	 elif ! sudo -n modprobe ppp_deflate 2>/dev/null || ! sudo -n modprobe ppp_mppe 2>/dev/null; then echo "  (no ppp_deflate or ppp_mppe module in this kernel: the call with the real pppd is not tried)"; \
	 else d=$$(mktemp -d) && { sudo -n unshare -n -m ./$(BUILD)/ns_pppd ./$(BUILD)/v90d $$d; rc=$$?; rm -rf $$d; exit $$rc; }; fi

# The Firmware page end to end takes the image's flash tool built for the
# host and a file that stands for the flash (fw/tools); without python3 or
# fw/ that part is left out.
FW_NV := ../fw/tools/v90nv.host
$(BUILD)/ns_nat: test/ns_nat.c nat.c nat.h tun.c tun.h ../ppp/ppp_hdlc.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/ns_nat.c nat.c tun.c ../ppp/ppp_hdlc.c
test-ns-nat: $(BUILD)/ns_nat
	unshare -Urn ./$(BUILD)/ns_nat
$(BUILD)/ns_upnp: test/ns_upnp.c upnp.c upnp.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/ns_upnp.c upnp.c
test-ns-upnp: $(BUILD)/ns_upnp
	unshare -Urn ./$(BUILD)/ns_upnp $(BUILD)

test-ns: $(BUILD)/v90d-nstest $(BUILD)/ns_call test-ns-nat test-ns-upnp
	@$(MAKE) -s -C ../fw tools/v90nv.host && python3 ../fw/tools/test_v90nv_boot.py --make-flash $(BUILD)/ns_flash.bin $(BUILD)/ns_new.uimage \
	  || echo "  (no flash tool or no python3: the Firmware page is not tried)"
	unshare -Urn ./$(BUILD)/ns_call ./$(BUILD)/v90d-nstest $(BUILD) $$(test -f $(BUILD)/ns_flash.bin && test -x $(FW_NV) && echo $(FW_NV) $(BUILD)/ns_flash.bin $(BUILD)/ns_new.uimage)
	@rm -f $(BUILD)/ns_flash.bin
	@$(MAKE) -s test-ns-pppd

test: $(BUILD)/test_l2tp $(BUILD)/test_reports $(BUILD)/test_srv $(BUILD)/test_rig $(BUILD)/test_orig $(BUILD)/test_dialout $(BUILD)/test_rfc2217 $(BUILD)/test_update $(BUILD)/test_acts $(BUILD)/test_dnsrelay $(BUILD)/test_ra6 $(BUILD)/test_xlat $(BUILD)/test_webtv $(BUILD)/test_radius $(BUILD)/test_radsvc $(BUILD)/test_diagsvc
	./$(BUILD)/test_l2tp
	./$(BUILD)/test_reports
	./$(BUILD)/test_srv
	./$(BUILD)/test_xlat
	./$(BUILD)/test_acts
	./$(BUILD)/test_webtv
	./$(BUILD)/test_dnsrelay
	./$(BUILD)/test_ra6
	./$(BUILD)/test_update
	./$(BUILD)/test_diagsvc
	./$(BUILD)/test_rig
	./$(BUILD)/test_orig
	./$(BUILD)/test_rfc2217
	./$(BUILD)/test_dialout
	./$(BUILD)/test_radius
	./$(BUILD)/test_radsvc
test-arm: $(BUILD)/arm_test_l2tp $(BUILD)/arm_test_srv $(BUILD)/arm_test_rig $(BUILD)/arm_test_orig $(BUILD)/arm_test_dialout $(BUILD)/arm_test_rfc2217 $(BUILD)/arm_test_update $(BUILD)/arm_test_acts $(BUILD)/arm_test_dnsrelay $(BUILD)/arm_test_ra6 $(BUILD)/arm_test_xlat $(BUILD)/arm_test_webtv $(BUILD)/arm_test_radius $(BUILD)/arm_test_radsvc
	$(QEMU) ./$(BUILD)/arm_test_l2tp
	$(QEMU) ./$(BUILD)/arm_test_srv
	$(QEMU) ./$(BUILD)/arm_test_xlat
	$(QEMU) ./$(BUILD)/arm_test_acts
	$(QEMU) ./$(BUILD)/arm_test_webtv
	$(QEMU) ./$(BUILD)/arm_test_dnsrelay
	$(QEMU) ./$(BUILD)/arm_test_ra6
	$(QEMU) ./$(BUILD)/arm_test_update
	$(QEMU) ./$(BUILD)/arm_test_rig
	$(QEMU) ./$(BUILD)/arm_test_orig
	$(QEMU) ./$(BUILD)/arm_test_rfc2217
	$(QEMU) ./$(BUILD)/arm_test_dialout
	$(QEMU) ./$(BUILD)/arm_test_radius
	$(QEMU) ./$(BUILD)/arm_test_radsvc
$(BUILD)/test_dialout: test/test_dialout.c $(CORE_SRC) $(SIM_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dialout.c $(CORE_SRC) $(SIM_SRC) $(LDLIBS)
$(BUILD)/arm_test_dialout: test/test_dialout.c $(CORE_SRC) $(SIM_SRC_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_dialout.c $(CORE_SRC) $(SIM_SRC_ARM) $(LDLIBS)
# the RADIUS client's packets, and the client against a server on 127.0.0.1
RAD_SRC := radius.c ../ppp/ppp_md5.c ../ppp/ppp_crypto.c
$(BUILD)/test_radius: test/test_radius.c test/radsrv.h radius.c radius.h $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_radius.c $(RAD_SRC) $(LDLIBS)
$(BUILD)/arm_test_radius: test/test_radius.c test/radsrv.h radius.c radius.h $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_radius.c $(RAD_SRC) $(LDLIBS)
# whole calls through the daemon's RADIUS glue (radsvc.c) to a server on 127.0.0.1
$(BUILD)/test_radsvc: test/test_radsvc.c test/radsrv.h radsvc.c radsvc.h radius.c radius.h $(CORE_SRC) $(SIM_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_radsvc.c radsvc.c radius.c $(CORE_SRC) $(SIM_SRC) $(LDLIBS)
$(BUILD)/arm_test_radsvc: test/test_radsvc.c test/radsrv.h radsvc.c radsvc.h radius.c radius.h $(CORE_SRC) $(SIM_SRC_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_radsvc.c radsvc.c radius.c $(CORE_SRC) $(SIM_SRC_ARM) $(LDLIBS)
$(BUILD)/test_rfc2217: test/test_rfc2217.c rfc2217.c rfc2217.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_rfc2217.c rfc2217.c $(LDLIBS)
$(BUILD)/arm_test_rfc2217: test/test_rfc2217.c rfc2217.c rfc2217.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_rfc2217.c rfc2217.c $(LDLIBS)
$(BUILD)/test_orig: test/test_orig.c $(CORE_SRC) $(SIM_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_orig.c $(CORE_SRC) $(SIM_SRC) $(LDLIBS)
$(BUILD)/arm_test_orig: test/test_orig.c $(CORE_SRC) $(SIM_SRC_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_orig.c $(CORE_SRC) $(SIM_SRC_ARM) $(LDLIBS)

$(BUILD)/test_webtv: test/test_webtv.c webtv.c webtv.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_webtv.c webtv.c $(LDLIBS)
$(BUILD)/arm_test_webtv: test/test_webtv.c webtv.c webtv.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_webtv.c webtv.c $(LDLIBS)
$(BUILD)/test_acts: test/test_acts.c acts.c acts.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_acts.c acts.c $(LDLIBS)
$(BUILD)/arm_test_acts: test/test_acts.c acts.c acts.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_acts.c acts.c $(LDLIBS)
$(BUILD)/test_dnsrelay: test/test_dnsrelay.c dnsrelay.c dnsrelay.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_dnsrelay.c dnsrelay.c $(LDLIBS)
$(BUILD)/arm_test_dnsrelay: test/test_dnsrelay.c dnsrelay.c dnsrelay.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_dnsrelay.c dnsrelay.c $(LDLIBS)
$(BUILD)/test_ra6: test/test_ra6.c ra6.c ra6.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_ra6.c ra6.c $(LDLIBS)
$(BUILD)/arm_test_ra6: test/test_ra6.c ra6.c ra6.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_ra6.c ra6.c $(LDLIBS)
$(BUILD)/test_xlat: test/test_xlat.c xlat.c xlat.h bbsdial.c bbsdial.h | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_xlat.c xlat.c bbsdial.c $(LDLIBS)
$(BUILD)/arm_test_xlat: test/test_xlat.c xlat.c xlat.h bbsdial.c bbsdial.h | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_xlat.c xlat.c bbsdial.c $(LDLIBS)

# A synthetic credential, even when the developer has provisioned a real one.
$(BUILD)/test_reports: test/test_reports.c main.c diagjson.c diagsvc.c $(CORE_SRC) $(HDRS) $(LIBV90M_A) $(BUILD)/build_epoch.h
	@mkdir -p $(BUILD)/synthetic
	@echo '#define FIRMWARE_TOKEN "synthetic"' >$(BUILD)/synthetic/diagtoken.h
	$(CC) $(CFLAGS) $(DAEMON_INC) -I$(BUILD)/synthetic -I$(BUILD) $(DAEMON_DEF) -ffunction-sections -fdata-sections -Wl,--gc-sections -o $@ test/test_reports.c srv.c diagjson.c diagcap.c diagsvc.c $(CFG_SRC) ../dce/dce.c $(LIBV90M_A) $(LDLIBS)

$(BUILD)/test_diagsvc: test/test_diagsvc.c diagsvc.c diagsvc.h ../cfg/config.c $(HDRS) $(BUILD)/v90capup $(BUILD)/v90capup-late $(BUILD)/capup_roots.h $(MB_HOST)/.built $(wildcard test/tls/*.pem)
	$(CC) $(CFLAGS) $(INC) $(TLS_HOST) $(TEST_FLOOR) -o $@ test/test_diagsvc.c diagsvc.c ../cfg/config.c $(TLS_HOST_LD) $(LDLIBS)
$(BUILD)/test_update: test/test_update.c update.c update.h $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_update.c update.c $(LDLIBS)
$(BUILD)/arm_test_update: test/test_update.c update.c update.h $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_update.c update.c $(LDLIBS)
$(BUILD)/test_srv: test/test_srv.c diagjson.c $(CORE_SRC) $(SIM_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ test/test_srv.c diagjson.c $(CORE_SRC) $(SIM_SRC) $(LDLIBS)
$(BUILD)/arm_test_srv: test/test_srv.c diagjson.c $(CORE_SRC) $(SIM_SRC_ARM) $(HDRS)
	@mkdir -p $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ test/test_srv.c diagjson.c $(CORE_SRC) $(SIM_SRC_ARM) $(LDLIBS)
clean:
	rm -rf $(BUILD)

.PHONY: check-diag-token
$(BUILD)/diagtoken.h: check-diag-token mkdiagtoken.py
	@mkdir -p $(BUILD)
	@python3 mkdiagtoken.py
$(BUILD)/v90d $(BUILD)/v90d-arm $(BUILD)/v90d-obi $(BUILD)/v90d-nstest: $(BUILD)/diagtoken.h

L2TP_TEST := test/test_l2tp.c ../ppp/ppp_hdlc.c ../ppp/ppp_md5.c
$(BUILD)/test_l2tp: $(L2TP_TEST) l2tp.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ $(L2TP_TEST)
$(BUILD)/arm_test_l2tp: $(L2TP_TEST) l2tp.c $(HDRS) | $(BUILD)
	$(ARM_CC) $(CFLAGS) $(INC) -static -o $@ $(L2TP_TEST)
