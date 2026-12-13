# Host build (Kali). The QNX target build will be added once the
# QNX 6.5.0 SP1 toolchain is available; sources stay C99 for GCC 4.4.

CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -g -Wall -Wextra -Werror -pedantic -Wshadow -Wconversion -Wno-sign-conversion
SAN     := -fsanitize=address,undefined -fno-omit-frame-pointer

SRC     := src/cp_proto.c src/cp_session.c src/cltext.c
BUILD   := build
PRIVATE ?= ../../private
MIB     ?= $(PRIVATE)/M.I.B._More-Incredible-Bash-3.7.1

# libusb runtime is preinstalled on Kali; the matching 1.0.27 header is vendored.
USB_CFLAGS := -Ithird_party/libusb
USB_LIBS   := -l:libusb-1.0.so.0

# QNX 6.5 ARMv7 target build (MIB MMX) via the qnx65-armv7-toolchain Docker image.
# If your shell predates being added to the docker group: make qnx DOCKER="sg docker -c"
QNX_IMG   ?= qnx65-armv7-toolchain:8.5
QNX_CC    := arm-unknown-nto-qnx6.5.0eabi-gcc
QNX_FLAGS := -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Isrc
DOCKER    ?= sh -c
# QNX_DIRECT=1 (set inside Dockerfile.dev): the compiler is here already, run
# through its `qnx` wrapper - same command, same quoting, no inner container
ifdef QNX_DIRECT
QNX_RUN    = sh -c "cd '$(CURDIR)' && qnx sh -c '$(1)'"
else
QNX_RUN    = $(DOCKER) "docker run --rm -v $(CURDIR):/src $(QNX_IMG) sh -c '$(1)'"
endif

.PHONY: tile-check car-rehearsal replay-real stack-check pcmfs-qemu hook hook-j9 hook-qnx ctl-test nv-test carplayd-test all test replay-test qnx sdcard-tools qemu-plan swdec swdec-qemu mock-tests gem3-check h264wp-test clean

all: $(BUILD)/test_proto $(BUILD)/cpcapture

$(BUILD)/test_proto: tests/test_proto.c $(SRC) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -Isrc -o $@ tests/test_proto.c $(SRC)

$(BUILD)/cpcapture: tools/cpcapture.c $(SRC) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) -Isrc $(USB_CFLAGS) -o $@ tools/cpcapture.c $(SRC) $(USB_LIBS)

# End-to-end without a dongle: test clip -> fake dongle stream -> cpcapture -r -> identical H.264
$(BUILD)/decoder_tests/01_cp_high_800x480_30.h264: tools/make_decoder_tests.sh
	tools/make_decoder_tests.sh $(BUILD)/decoder_tests

replay-test: $(BUILD)/cpcapture $(BUILD)/decoder_tests/01_cp_high_800x480_30.h264
	python3 -I tools/mkfakestream.py $(BUILD)/decoder_tests/01_cp_high_800x480_30.h264 $(BUILD)/fake_in.bin
	./$(BUILD)/cpcapture -r $(BUILD)/fake_in.bin -o $(BUILD)/replay
	cmp $(BUILD)/decoder_tests/01_cp_high_800x480_30.h264 $(BUILD)/replay/video.h264 && echo "replay-test: video identical"

$(BUILD):
	mkdir -p $@

# The committed test clips (tests/clips/, see its README) staged where the
# tests read them. This replaces an old, lost clip generator: a fresh clone
# needs no ffmpeg clip generation, so the decoder and carplayd tests just run.
CLIPS := tests/clips
$(BUILD)/h264/.staged: $(wildcard $(CLIPS)/*.h264) $(wildcard $(CLIPS)/expected/*.framecrc) | $(BUILD)
	mkdir -p $(BUILD)/h264 $(BUILD)/expected
	cp $(CLIPS)/*.h264 $(BUILD)/h264/
	cp $(CLIPS)/expected/*.framecrc $(BUILD)/expected/
	touch $@

test: $(BUILD)/test_proto
	./$(BUILD)/test_proto

clean:
	rm -rf $(BUILD)

# H.264 fix-up for the Tegra High-profile/no-weighted-prediction decoder bug (src/h264wp.c):
# rewrite every test stream and check FFmpeg decodes bit-identical pictures; makes W10f/W11f
$(BUILD)/h264wp_file: tools/h264wp_file.c src/h264wp.c src/h264wp.h | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -Isrc -o $@ tools/h264wp_file.c src/h264wp.c

# real iPhone streams (PRIVATE/dongle_tests, recorded with build/cpcapture):
# the four chosen ones, or every recording there if they are not
REAL_H264 ?= $(or $(wildcard $(addprefix $(PRIVATE)/dongle_tests/,cap1/video.h264 cap11/video.h264 \
	cap12/video.h264 cap_dash1/video.h264)),$(wildcard $(PRIVATE)/dongle_tests/*/video.h264))
h264wp-test: $(BUILD)/h264wp_file $(BUILD)/h264/.staged
	@for s in $(BUILD)/h264/*.h264; do b=$$(basename $$s .h264); \
	  ./$(BUILD)/h264wp_file $$s $(BUILD)/h264wp_$$b.h264 >/dev/null || exit 1; \
	  $(FFMPEG_BIN) -v error -i $$s -f framecrc - | grep -v '^#' > $(BUILD)/h264wp_a.crc; \
	  $(FFMPEG_BIN) -v error -i $(BUILD)/h264wp_$$b.h264 -f framecrc - | grep -v '^#' > $(BUILD)/h264wp_b.crc; \
	  cmp -s $(BUILD)/h264wp_a.crc $(BUILD)/h264wp_b.crc && echo "h264wp-test: $$b identical" || { echo "h264wp-test: $$b DIFFERS"; exit 1; }; \
	  rm -f $(BUILD)/h264wp_$$b.h264; done
	./$(BUILD)/h264wp_file $(BUILD)/h264/W10_high_noweightp.h264 $(BUILD)/h264/W10f_high_noweightp_h264wp.h264
	./$(BUILD)/h264wp_file $(BUILD)/h264/W11_high_noweightp_ref1.h264 $(BUILD)/h264/W11f_high_noweightp_ref1_h264wp.h264
	cp $(BUILD)/expected/W10_high_noweightp.framecrc $(BUILD)/expected/W10f_high_noweightp_h264wp.framecrc
	cp $(BUILD)/expected/W11_high_noweightp_ref1.framecrc $(BUILD)/expected/W11f_high_noweightp_ref1_h264wp.framecrc
	@# the "nothing changed" picture (h264wp_skip, carplayd -n skip): after every
	@# picture of real iPhone streams (long-term references) and the test clips,
	@# the real pictures stay bit-identical and each inserted one equals the one before
	@for s in $(REAL_H264) $(BUILD)/h264/U10_carplaylike_high_L30.h264 $(BUILD)/h264/V07_cplike_high_L30_4slices.h264 \
	    $(BUILD)/h264/W11_high_noweightp_ref1.h264 $(BUILD)/h264/U01_ref_baseline_L30.h264; do \
	  ./$(BUILD)/h264wp_file -p $$s $(BUILD)/skip_a.h264 >/dev/null || exit 1; \
	  ./$(BUILD)/h264wp_file -p -s $$s $(BUILD)/skip_b.h264 | grep -q "skip pictures (0 not possible)" || { echo "h264wp-test: skip pictures missing in $$s"; exit 1; }; \
	  $(FFMPEG_BIN) -v error -xerror -i $(BUILD)/skip_a.h264 -f framecrc - > $(BUILD)/skip_a.crc || exit 1; \
	  $(FFMPEG_BIN) -v error -xerror -i $(BUILD)/skip_b.h264 -f framecrc - > $(BUILD)/skip_b.crc || { echo "h264wp-test: skip stream of $$s does not decode"; exit 1; }; \
	  python3 -I tools/skipcheck.py $(BUILD)/skip_a.crc $(BUILD)/skip_b.crc | sed "s|^|$$s: |" || exit 1; \
	  python3 -I tools/skipcheck.py $(BUILD)/skip_a.crc $(BUILD)/skip_b.crc >/dev/null || exit 1; done
	rm -f $(BUILD)/skip_a.* $(BUILD)/skip_b.*

# GNU C++ runtime pieces NVIDIA's GLSL compiler (libcgdrv.so) expects the executable to export
CXXRT_EXPORT = -Wl,--export-dynamic -Wl,-u,__gxx_personality_v0 -Wl,-u,__cxa_end_cleanup \
  -Wl,-u,_ZTVN10__cxxabiv117__class_type_infoE -Wl,-u,_ZTVN10__cxxabiv120__si_class_type_infoE \
  -Wl,-Bstatic -lsupc++ -lgcc -Wl,-Bdynamic

qnx: $(BUILD)/mibpatch_data.h | $(BUILD)
	mkdir -p $(BUILD)/qnx
	$(call QNX_RUN,$(QNX_CC) $(QNX_FLAGS) -o $(BUILD)/qnx/test_proto tests/test_proto.c $(SRC) && \
	  $(QNX_CC) -std=c99 -O2 -Wall -Wextra -Werror -pedantic -I$(BUILD) -o $(BUILD)/qnx/mibpatch target/mibpatch.c && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -o $(BUILD)/qnx/usbprobe target/usbprobe.c -lusbdi && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Ithird_party/omxil -Isrc -o $(BUILD)/qnx/omxdec target/omxdec.c src/h264wp.c && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -o $(BUILD)/qnx/steprun target/steprun.c && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -o $(BUILD)/qnx/imgdump target/imgdump.c && \
	  $(QNX_CC) -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Isrc -o $(BUILD)/qnx/h264wp_file tools/h264wp_file.c src/h264wp.c && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -o $(BUILD)/qnx/disptest target/disptest.c && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Wno-unused-function -Ithird_party/omxil -Isrc -Itarget -o $(BUILD)/qnx/vidplay target/vidplay.c src/h264wp.c $(CXXRT_EXPORT) && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Isrc -Itarget -o $(BUILD)/qnx/cpdongle target/cpdongle.c target/cp_usb.c $(SRC) -lusbdi && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -o $(BUILD)/qnx/hookctl target/hookctl.c -lsocket && \
	  $(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -o $(BUILD)/qnx/pcmtest target/pcmtest.c -lasound && \
	  $(QNX_CC) -std=gnu99 -O2 -g -Wall -Wextra -Werror -Isrc -Itarget -o $(BUILD)/qnx/nvplay target/nvplay.c target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c src/pcm_conv.c -lasound -lm && \
	  $(QNX_CC) -std=gnu99 -O2 -g -Wall -Wextra -Werror -Isrc -Itarget -o $(BUILD)/qnx/iomplay target/iomplay.c target/iom.c target/cpustat.c && \
	  $(QNX_CC) -std=gnu99 -O2 -g -Wall -Wextra -Werror -Isrc -Itarget -o $(BUILD)/qnx/mictest target/mictest.c target/mic_in.c target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c src/pcm_conv.c -lasound -lm && \
	  $(QNX_CC) -std=gnu99 -O2 -g -Wall -Wextra -Werror -Wno-unused-function -Ithird_party/omxil -Isrc -Itarget -o $(BUILD)/qnx/carplayd \
	    target/carplayd.c target/cp_usb.c target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c target/mic_in.c src/carplay_ctl.c src/pcm_conv.c src/h264wp.c $(SRC) \
	    -lusbdi -lasound -lsocket -lm $(CXXRT_EXPORT))
	file $(BUILD)/qnx/*

# NO_PREREQ=1 (the launcher's release check): the targets below run their own
# step only - it builds hook, qnx and the card folder once beforehand
# SD-card folder with the on-car tools (swdec is included once FFmpeg is built)
SD := $(BUILD)/sdcard_tools/mibcarplay
sdcard-tools: $(BUILD)/h264/.staged $(if $(NO_PREREQ),,qnx h264wp-test hook)
	rm -rf $(BUILD)/sdcard_tools && mkdir -p $(SD)/h264 $(SD)/hook
	cp $(BUILD)/qnx/steprun $(BUILD)/qnx/test_proto $(BUILD)/qnx/usbprobe $(BUILD)/qnx/omxdec \
	   $(BUILD)/qnx/disptest $(BUILD)/qnx/vidplay $(BUILD)/qnx/cpdongle $(BUILD)/qnx/imgdump $(BUILD)/qnx/hookctl $(BUILD)/qnx/pcmtest $(BUILD)/qnx/nvplay $(BUILD)/qnx/carplayd \
	   $(BUILD)/qnx/mictest $(BUILD)/qnx/iomplay $(BUILD)/qnx/mibpatch $(SD)/
	cp $(BUILD)/hook/* tools/mib/hook/install.sh tools/mib/hook/uninstall.sh tools/mib/hook/disable.sh \
	   tools/mib/hook/enable.sh tools/mib/hook/status.sh tools/mib/hook/test.sh tools/mib/hook/audio_test.sh tools/mib/hook/hook.properties \
	   tools/mib/hook/ride_install.sh tools/mib/hook/ride_off.sh tools/mib/hook/ride_ok.sh $(SD)/hook/
	# the MENU tile's picture as the HMI keeps pictures: 196x200 raw RGBA
	python3 -I tools/mib/hook/tile_rgba.py tools/mib/hook/tile.png $(SD)/hook/tile_196x200.rgba
	# ride mode: the supervisor and its settings (the switch ride/on is made by Ride: install only)
	mkdir -p $(SD)/ride && cp tools/mib/ride/supervisor.sh tools/mib/ride/ride.conf $(SD)/ride/
	cp tools/mib/plan_hook.txt tools/mib/RIDE.txt $(SD)/
	# the picture delay test (launcher Phone_Diagnostics): the script and a
	# CarPlay-like test clip, not named .h264: the car's media player would list
	# video files
	cp tools/mib/vtest.sh $(SD)/
	@# (since 2026-12-09 always the generated CarPlay-like clip: a recording of a
	@# real phone screen shows someone's music and routes - not for a public card)
	cp $(BUILD)/h264/U10_carplaylike_high_L30.h264 $(SD)/vtest.dat
	# the owner's real CarPlay picture from the laptop test (not in git): h03_decoder
	cp $(firstword $(wildcard $(PRIVATE)/dongle_tests/cap4/video.h264) $(BUILD)/h264/U10_carplaylike_high_L30.h264) $(SD)/h264/real_carplay.h264
	rm -rf $(BUILD)/instr && python3 tools/make_instruction_videos.py $(FFMPEG_BIN) $(BUILD)/instr && cp $(BUILD)/instr/*.h264 $(SD)/h264/
	-cp $(BUILD)/qnx/swdec $(SD)/ 2>/dev/null
	mkdir -p $(SD)/audio && python3 tools/make_audio_tests.py $(SD)/audio >/dev/null
	cp tools/mib/run_tests.sh tools/mib/appimg.sh tools/mib/dm_restore.sh tools/mib/dm_guard.sh tools/mib/monitor.sh \
	   tools/mib/back_to_car.sh tools/mib/screen.sh tools/mib/plan.txt tools/mib/README_CAR.txt $(SD)/
	mkdir -p $(BUILD)/sdcard_tools/mod && cp tools/mib/command.sh $(BUILD)/sdcard_tools/mod/command.sh
	mkdir -p $(BUILD)/sdcard_tools/esd && python3 tools/mib/gem3_esd.py $(MIB)/esd/Launcher-MHIG-sda0.esd \
	   $(BUILD)/sdcard_tools/esd/Launcher-MHIG-sda0.esd
	cp $(BUILD)/h264/U01_ref_baseline_L30.h264 $(BUILD)/h264/U03_main_L30.h264 \
	   $(BUILD)/h264/U10_carplaylike_high_L30.h264 $(BUILD)/h264/U11_carplaylike_high_L31.h264 \
	   $(BUILD)/h264/V07_cplike_high_L30_4slices.h264 $(BUILD)/h264/V10_cplike_high_L30_60fps.h264 \
	   $(BUILD)/h264/W1*.h264 $(SD)/h264/
	@ls -la $(SD) && du -sh $(SD)

# HMI hook: mibcp.jar (java/build.sh: J9/Java 1.4 checks + PC test) and the
# patched HMI start files made from the unit's originals (S1054 app.img)
LSD_ORIG ?= $(PRIVATE)/unit_appimg/extract/eso/hmi/lsd
# build/hook: what goes on the card (our jar only); build/hookfw: the unit's
# original start files and our patched ones - test inputs only, never on the
# card (Install makes the patched files on the unit: mibpatch)
hook: mibpatch-host | $(BUILD)
	java/build.sh $(LSD_ORIG)/DSITracer.jar java/j9api_s1054.txt
	rm -rf $(BUILD)/hook $(BUILD)/hookfw && mkdir -p $(BUILD)/hook $(BUILD)/hookfw
	python3 tools/mib/hook/make_hook_files.py $(LSD_ORIG)/lsd.sh $(LSD_ORIG)/config/target/bundles.properties $(BUILD)/hookfw
	cp java/build/mibcp.jar $(BUILD)/hook/
	-cp tools/mib/hook/known/lsd.sh.patched.prev-* $(BUILD)/hookfw/ 2>/dev/null   # earlier hook versions (local only, not published)
	MCP_MIBPATCH=$(CURDIR)/$(BUILD)/mibpatch_host tools/mib/hook/test_hook_scripts.sh $(BUILD)/hooktest $(BUILD)/hookfw
	@# every other known firmware whose files are here (build/fwcheck): Install / Remove on its start files too
	@for d in $(BUILD)/fwcheck/*/; do n=$$(basename $$d); [ $$n = S1054 ] && continue; \
	  $(BUILD)/mibpatch_host firmware $$n > /dev/null 2>&1 && [ -f $$d/app/eso/hmi/lsd/lsd.sh ] || continue; \
	  echo "== hook scripts on $$n"; \
	  python3 tools/mib/hook/make_hook_files.py $$d/app/eso/hmi/lsd/lsd.sh $$d/app/eso/hmi/lsd/config/target/bundles.properties $(BUILD)/hookfw_$$n > /dev/null && \
	  MCP_MIBPATCH=$(CURDIR)/$(BUILD)/mibpatch_host tools/mib/hook/test_hook_scripts.sh $(BUILD)/hooktest_$$n $(BUILD)/hookfw_$$n || exit 1; done
	$(MAKE) tile-check

# mibpatch: the start-file helper (target/mibpatch.c) with the fingerprints of
# tools/mib/hook/known_firmwares.txt built in; on the PC: its tests on the real
# firmware files when they are here (build/fwcheck, tools/fw/fwcheck.py)
$(BUILD)/mibpatch_data.h: tools/mib/hook/known_firmwares.txt tools/mib/hook/gen_mibpatch.py tools/mib/hook/make_hook_files.py | $(BUILD)
	python3 tools/mib/hook/gen_mibpatch.py $< $@
# The firmware files those tests use, made from PRIVATE when they are missing
# (a clean build/ or the dev container; seconds): the driven S1054 from the
# unit's backup + app.img, and every other firmware whose update package is
# there. FW_<NAME> = its folder; a firmware without one is not tested.
APPIMG      ?= $(PRIVATE)/unit_appimg/app.img
UNIT_BACKUP ?= $(patsubst %/,%,$(firstword $(wildcard $(PRIVATE)/unit_backup/*/)))
FW_K1540    ?= $(PRIVATE)/MHIG_EU_VW_K1540_1
FWDATA := $(if $(UNIT_BACKUP),$(if $(wildcard $(APPIMG)),$(BUILD)/fwcheck/S1054/profile.json)) \
	$(if $(wildcard $(FW_K1540)),$(BUILD)/fwcheck/K1540/report.txt)
$(BUILD)/fwcheck/S1054/profile.json:
	python3 -I tools/fw/fwcheck.py profile S1054 "$(UNIT_BACKUP):$(APPIMG)" > /dev/null
$(BUILD)/fwcheck/K1540/report.txt: $(BUILD)/fwcheck/S1054/profile.json
	@# the check compares the firmware's libraries with what carplayd uses
	test -f $(BUILD)/qnx/carplayd || $(MAKE) --no-print-directory qnx
	python3 -I tools/fw/fwcheck.py check K1540 "$(FW_K1540)" > /dev/null
mibpatch-host: $(BUILD)/mibpatch_data.h $(FWDATA)
	cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wconversion -Wno-sign-conversion $(SAN) -I$(BUILD) -o $(BUILD)/mibpatch_host target/mibpatch.c
	sh tests/mibpatch_test.sh $(BUILD)/mibpatch_host

# known_firmwares.txt from the locally extracted firmwares (tools/fw/fwcheck.py
# profile/check first); add a firmware here only after its fwcheck report is clean
KNOWN_FW ?= S1054:MHIG_EU_VW_S1054:driven K1540:MHIG_EU_VW_K1540:checked
known:
	python3 tools/mib/hook/make_known.py tools/mib/hook/known_firmwares.txt \
	  $(foreach f,$(KNOWN_FW),$(f):$(BUILD)/fwcheck/$(firstword $(subst :, ,$(f))))

# the MENU tile's picture/caption code (TileLook) against the unit's real skin
# files (mapping.txt, images.mif of skins 1-3, from its app.img)
SKINS := $(BUILD)/fw/skins
APPIMG ?= $(PRIVATE)/unit_appimg/app.img
tile-check:
	@for k in 1 2 3; do for f in mapping.txt images.mif; do [ -f $(SKINS)/eso/hmi/lsd/Resources/skin$$k/$$f ] || \
	  python3 -I tools/fw/qnx6x.py $(APPIMG) extract $(SKINS) /eso/hmi/lsd/Resources/skin$$k/$$f > /dev/null; done; done
	python3 -I tools/mib/hook/tile_rgba.py tools/mib/hook/tile.png $(BUILD)/tile_196x200.rgba
	javac -nowarn -source 8 -target 8 -cp java/build/classes -d $(BUILD)/tilefiles java/test/mibcp/TileFiles.java 2>&1 | grep -v "_JAVA_OPTIONS\|warning" || true
	java -cp java/build/classes:$(BUILD)/tilefiles mibcp.TileFiles $(SKINS)/eso/hmi/lsd/Resources $(BUILD)/tile_196x200.rgba 2>&1 | grep -v _JAVA_OPTIONS | tee $(BUILD)/tile_files.txt
	grep -q "TILE FILES OK" $(BUILD)/tile_files.txt
	@# the caption's text updater: TileLook reads it from the ServiceManager of
	@# a bundle the car really starts (drives 8-13: the skin bundle is not started)
	@a=$$(sed -n 's/.*LSC_SM = "\(.*\)\.ServiceManager".*/\1.Activator/p' java/src/mibcp/TileLook.java); \
	  grep -q "^Bundle.Activator.[0-9]* = $$a$$" $(LSD_ORIG)/config/target/bundles.properties \
	  && echo "PASS tile text: the car starts $$a (its ServiceManager holds the text updater)" \
	  || { echo "FAIL tile text: the car's bundles.properties does not start $$a"; exit 1; }

# CarPlay controller + PCM conversion unit tests
ctl-test: | $(BUILD)
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Isrc -o $(BUILD)/test_ctl tests/test_ctl.c src/carplay_ctl.c src/pcm_conv.c src/cp_proto.c -lm
	./$(BUILD)/test_ctl

# audio_out "nv:" outputs (the MIB's libnvaudio calls) against tests/mocknvaudio.c
nv-test: | $(BUILD)
	cc -std=gnu99 -O1 -g -fPIC -shared -o $(BUILD)/libmocknvaudio.so tests/mocknvaudio.c -lm
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Isrc -Itarget -o $(BUILD)/nvplay_host target/nvplay.c \
	  target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c src/pcm_conv.c -ldl -lpthread -lm
	python3 tests/nvaudio_test.py $(BUILD)
	python3 tests/iom_test.py $(BUILD)
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Isrc -Itarget -o $(BUILD)/mictest_host target/mictest.c \
	  target/mic_in.c target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c src/pcm_conv.c -ldl -lpthread -lm
	python3 tests/mic_test.py $(BUILD)
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Itarget -o $(BUILD)/iomplay_host target/iomplay.c target/iom.c target/cpustat.c -lpthread
	rm -f $(BUILD)/iomplay.log && IOM_MOCK_LOG=$(BUILD)/iomplay.log ./$(BUILD)/iomplay_host -i $(CURDIR)/Makefile -t 1 | grep RESULT
	grep -c "attach_output 100 mixer:MIX_MP1_O 1" $(BUILD)/iomplay.log

# carplayd end to end on the PC: mock dongle (paced), mock decoder, mock GL, fake HMI hook
carplayd-test: mock-tests ctl-test
	$(FFMPEG_BIN) -hide_banner -v error -y -i $(BUILD)/h264/U10_carplaylike_high_L30.h264 -frames:v 240 -c:v libx264 \
	  -profile:v high -g 30 -keyint_min 30 -bf 0 -pix_fmt yuv420p -f h264 $(BUILD)/carplayd_test.h264
	python3 tools/mkfakestream.py $(BUILD)/carplayd_test.h264 $(BUILD)/carplayd_in.bin --siri
	python3 tools/mkfakestream.py $(BUILD)/carplayd_test.h264 $(BUILD)/carplayd_in_aa.bin --android
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -Wno-unused-function $(SAN) -Ithird_party/omxil -Isrc -Itarget $(HOSTQNX) \
	  -o $(BUILD)/carplayd_host target/carplayd.c target/cp_usb.c target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c target/mic_in.c src/carplay_ctl.c src/pcm_conv.c \
	  src/h264wp.c $(SRC) -L$(BUILD) -lmockusbdi -ldl -lpthread -lm -Wl,-rpath,$(CURDIR)/$(BUILD)
	python3 tests/carplayd_test.py $(BUILD)

# The hook inside the unit's own J9 VM (K1540 IFS) with the unit's lsd.jxe, under QEMU
J9BIN ?= $(PRIVATE)/unit_appimg/k1540_jre
LSDJXE ?= $(firstword $(wildcard $(PRIVATE)/unit_backup/*/*-lsd.jxe))
hook-j9: $(if $(NO_PREREQ),,hook)
	mkdir -p $(BUILD)/j9q && install -m 644 $(LSDJXE) $(BUILD)/j9q/lsd.jxe
	DOCKER="$(DOCKER)" tools/qemu/qnxrun.sh -s 150 -l libm.so.2 -l libsocket.so.3 \
	  -c "j9 -jcl:foun11 -Xbootclasspath/a:/proc/boot/lsd.jxe -cp /proc/boot/j9smoke.jar:/proc/boot/mibcp.jar mibcp.J9Smoke" \
	  $(J9BIN)/* $(BUILD)/j9q/lsd.jxe java/build/j9smoke.jar java/build/mibcp.jar | tee $(BUILD)/hook_j9.txt | grep -E "PASS|FAIL|J9SMOKE"
	grep -q "J9SMOKE OK" $(BUILD)/hook_j9.txt

# The original and the patched lsd.sh with the real QNX 6.5 ksh under QEMU in every
# case (not installed / armed / next start / disabled / mount fails / SWDL ...)
hook-qnx: $(if $(NO_PREREQ),,hook)
	DOCKER="$(DOCKER)" STEP_TIMEOUT=300 tools/qemu/qnxrun.sh -s 400 -l ln -l rm -l touch -l cat -l tr -l sync -l sleep \
	  -c "ksh /proc/boot/lsdsh_qnx_test.sh" tools/mib/hook/lsdsh_qnx_test.sh tools/mib/hook/qnxstub/on \
	  tools/mib/hook/qnxstub/mount $(BUILD)/hookfw/lsd.sh.orig $(BUILD)/hookfw/lsd.sh.patched > $(BUILD)/lsdsh_qnx.txt 2>&1 || true
	DOCKER="$(DOCKER)" tools/qemu/qnxrun.sh -s 100 -l ln -l rm -l touch -l cat -l tr -l sync -l sleep -l mkdir -l date \
	  -c "ksh /proc/boot/ride_ok_qnx_test.sh" tools/mib/hook/ride_ok_qnx_test.sh tools/mib/hook/qnxstub/mount \
	  tools/mib/hook/ride_ok.sh >> $(BUILD)/lsdsh_qnx.txt 2>&1 || true
	python3 tools/mib/hook/check_lsdsh.py $(BUILD)/lsdsh_qnx.txt

# Parse the GEM-3.0-compatible M.I.B. menu with the unit's own GEM.jar (from the M.I.B. backup)
GEMJAR ?= $(firstword $(wildcard $(PRIVATE)/unit_backup/*/*-GEM.jar))
gem3-check:
	rm -rf $(BUILD)/gem3 && mkdir -p $(BUILD)/gem3/esd
	python3 tools/mib/gem3_esd.py $(MIB)/esd/Launcher-MHIG-sda0.esd $(BUILD)/gem3/esd/z_Launcher-sda0.esd
	javac -cp "$(GEMJAR)" -d $(BUILD)/gem3 tests/gem3/GemParse.java
	java -cp "$(GEMJAR):$(BUILD)/gem3" GemParse $(BUILD)/gem3/esd 2>&1 | grep -E "errors|Error|screen [0-9]+: (mibcarplay|advanced_settings|run_individual_script)"
	java -cp "$(GEMJAR):$(BUILD)/gem3" GemParse $(BUILD)/gem3/esd 2>&1 | grep -q "errors = 0"

# Dry run of the full car plan on QNX 6.5 under QEMU (hardware-specific steps fail cleanly)
# Stack frames of every car-side function (QNX build): a thread gets 128 KB on
# the MIB (run 10: a 159 KB frame crashed mictest at once); fail above 16 KB
STACK_SRC := src/*.c target/carplayd.c target/cp_usb.c target/audio_out.c target/iom.c target/cpustat.c target/pcmfs.c target/mic_in.c target/iomplay.c \
	target/mictest.c target/nvplay.c target/hookctl.c target/steprun.c
stack-check: | $(BUILD)
	rm -rf $(BUILD)/su && mkdir -p $(BUILD)/su
	$(call QNX_RUN,for f in $(STACK_SRC); do $(QNX_CC) -std=gnu99 -O2 -fstack-usage -Wno-unused-function -Isrc -Itarget -Ithird_party/omxil -c \$$f -o $(BUILD)/su/\$$(basename \$$f .c).o || exit 1; done)
	@cat $(BUILD)/su/*.su | sort -t'	' -k2 -n -r | head -5
	@awk -F'\t' '$$2 > 16384 { print "STACK FAIL " $$1 " " $$2 " bytes"; bad = 1 } END { exit bad }' $(BUILD)/su/*.su && echo "stack-check: every frame <= 16 KB"

# target/pcmfs.c on real QNX: a client reading like io-media's fildes_streamer
# (sniff, seek back, streaming with read timeouts)
pcmfs-qemu: | $(BUILD)
	$(call QNX_RUN,$(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Itarget -o $(BUILD)/qnx/pcmfs_test tests/pcmfs_test.c target/pcmfs.c target/cpustat.c)
	DOCKER="$(DOCKER)" tools/qemu/qnxrun.sh -s 40 -c pcmfs_test $(BUILD)/qnx/pcmfs_test | grep -E "PASS|FAIL|failure"

# The car test plan, unchanged, on real QNX under QEMU with the card's own
# binaries (car-only parts stood in): run before every trip to the car
# Real dongle sessions recorded on the laptop (cpcapture, ../../private/dongle_tests/capN;
# the owner's own data, not in git) through carplayd in the car's mode
# (replay_ctl: the same sessions through the controller with the music as the clock)
# replay_real.py feeds bytes at the average rate (fine for music/Siri, not for
# navigation, whose data rate doubles); replay_ctl uses the music as the clock
DONGLE_CAPS ?= $(wildcard $(PRIVATE)/dongle_tests/cap2 $(PRIVATE)/dongle_tests/cap3 $(PRIVATE)/dongle_tests/cap4)
DONGLE_CAPS_CTL ?= $(wildcard $(PRIVATE)/dongle_tests/cap2 $(PRIVATE)/dongle_tests/cap3 $(PRIVATE)/dongle_tests/cap4 $(PRIVATE)/dongle_tests/cap11 $(PRIVATE)/dongle_tests/cap12)
replay-real: $(if $(NO_PREREQ),,carplayd-test)
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Isrc -o $(BUILD)/replay_ctl tests/replay_ctl.c \
	  src/carplay_ctl.c src/cp_session.c src/cp_proto.c src/pcm_conv.c -lm
	@for c in $(DONGLE_CAPS_CTL); do echo "== $$c (controller)"; ./$(BUILD)/replay_ctl $$c/raw_in.bin | grep -E "REQ|REL|REPLAY|FAIL|replay_ctl:"; \
	  ./$(BUILD)/replay_ctl $$c/raw_in.bin > /dev/null || exit 1; done
	@for c in $(DONGLE_CAPS); do echo "== $$c (carplayd)"; python3 tests/replay_real.py $(BUILD) $$c || exit 1; done

car-rehearsal: $(if $(NO_PREREQ),,sdcard-tools)
	DOCKER="$(DOCKER)" tools/qemu/car_rehearsal.sh $(BUILD)

qemu-plan: qnx $(BUILD)/h264/.staged
	sed 's#h264/##g; s#audio/##g' tools/mib/plan.txt > $(BUILD)/plan_qemu.txt
	DOCKER="$(DOCKER)" tools/qemu/qnxrun.sh -s 150 -l libusbdi.so.2 -P $(BUILD)/plan_qemu.txt \
	  $(BUILD)/qnx/test_proto $(BUILD)/qnx/usbprobe $(BUILD)/qnx/omxdec $(BUILD)/qnx/disptest $(BUILD)/qnx/vidplay \
	  tools/mib/dm_restore.sh tools/mib/dm_guard.sh $(BUILD)/audio/beeps_1.wav \
	  $(BUILD)/qnx/cpdongle $(wildcard $(BUILD)/qnx/swdec) $(BUILD)/h264/U01_ref_baseline_L30.h264 \
	  $(BUILD)/h264/U10_carplaylike_high_L30.h264 $(BUILD)/h264/V10_cplike_high_L30_60fps.h264

# Software-decode benchmark; needs tools/build_ffmpeg_qnx.sh first (third_party/ffmpeg/qnx-out)
swdec: | $(BUILD)
	mkdir -p $(BUILD)/qnx
	$(call QNX_RUN,$(QNX_CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Ithird_party/qnxfix -Ithird_party/ffmpeg/qnx-out/include \
	  -o $(BUILD)/qnx/swdec target/swdec.c -Lthird_party/ffmpeg/qnx-out/lib -lavcodec -lavutil -lm)
	file $(BUILD)/qnx/swdec

# Correctness of the cross-built FFmpeg on QNX: frame checksums vs the PC reference
swdec-qemu: swdec $(BUILD)/h264/.staged
	DOCKER="$(DOCKER)" tools/qemu/qnxrun.sh -s 240 -c "swdec -j 1 -k 5 U10_carplaylike_high_L30.h264" \
	  -c "swdec -j 2 -k 5 U01_ref_baseline_L30.h264" $(BUILD)/qnx/swdec \
	  $(BUILD)/h264/U10_carplaylike_high_L30.h264 $(BUILD)/h264/U01_ref_baseline_L30.h264
	@echo "expected (PC):"; for s in U10_carplaylike_high_L30 U01_ref_baseline_L30; do \
	  grep -v '^#' $(BUILD)/expected/$$s.framecrc | head -5 | awk -F, -v s=$$s '{print s, NR-1, $$NF}'; done

# Exercise the car programs against mocks (no MIB needed):
#  omxdec   vs a fake libnvomx (state machine, port reconfig, checksums)
#  disptest vs fake libKD/EGL/GLES2 (call sequence, pacing, hooks)
#  cpdongle vs a fake libusbdi + simulated dongle (interface choice, session, byte-exact video)
FFMPEG_PY ?= .venv/bin/python
FFMPEG_BIN = $(shell $(FFMPEG_PY) -c "import imageio_ffmpeg;print(imageio_ffmpeg.get_ffmpeg_exe())")
HOSTQNX = -include tests/hostinc/qnxtypes_host.h -Ibuild/hostinc
# The PC builds of the car programs use the unit's graphics/USB headers. They
# are QNX's, so they are not in this repository: they are copied from the
# public QNX toolchain project (make setup downloads it into PRIVATE).
TOOLCHAIN ?= $(PRIVATE)/qnx65-armv7-toolchain
QNX_INC   := $(TOOLCHAIN)/sdp/target/qnx6/usr/include
HOSTINC_H := EGL/egl.h EGL/eglext.h EGL/eglplatform.h GLES2/gl2.h GLES2/gl2ext.h GLES2/gl2platform.h \
	KD/kd.h KD/kdplatform.h KD/kd_qnx_input.h KD/kd_qnx_window.h KHR/khrplatform.h sys/usb100.h sys/usbdi.h
$(BUILD)/hostinc/.staged:
	@test -f $(QNX_INC)/EGL/egl.h || { echo "QNX headers not found in $(TOOLCHAIN) - run: make setup (in the repository root)"; exit 1; }
	for h in $(HOSTINC_H); do mkdir -p $(BUILD)/hostinc/$$(dirname $$h) && cp $(QNX_INC)/$$h $(BUILD)/hostinc/$$h || exit 1; done
	touch $@
$(BUILD)/qemu_U10_60.h264: $(BUILD)/decoder_tests/01_cp_high_800x480_30.h264 $(BUILD)/h264/.staged
	$(FFMPEG_BIN) -v error -y -i $(BUILD)/h264/U10_carplaylike_high_L30.h264 -frames:v 60 -c copy -f h264 $@

mock-tests: replay-test $(BUILD)/h264/.staged $(BUILD)/hostinc/.staged $(BUILD)/qemu_U10_60.h264
	cc -std=gnu99 -O1 -g -fPIC -shared -Ithird_party/omxil -o $(BUILD)/libmockomx.so tests/mockomx.c -lpthread
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Ithird_party/omxil -Isrc -o $(BUILD)/omxdec_asan target/omxdec.c src/h264wp.c -ldl -lpthread
	$(FFMPEG_BIN) -v error -y -i $(BUILD)/h264/U10_carplaylike_high_L30.h264 -frames:v 60 -f rawvideo -pix_fmt yuv420p $(BUILD)/mock_U10.yuv
	MOCKOMX_YUV=$(BUILD)/mock_U10.yuv ASAN_OPTIONS=detect_leaks=0 ./$(BUILD)/omxdec_asan -l $(CURDIR)/$(BUILD)/libmockomx.so -k 5 -T 60 $(BUILD)/qemu_U10_60.h264 | grep -E 'FRAME|verdict'
	@grep -v '^#' $(BUILD)/expected/U10_carplaylike_high_L30.framecrc | head -5 | awk -F, '{print "  expected", $$NF}'
	mkdir -p $(BUILD)/mockgfx && for l in libKD.so libEGL.so libGLESv2.so; do cc -std=gnu99 -O1 -fPIC -shared -o $(BUILD)/mockgfx/$$l tests/mockgfx.c; done
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Ibuild/hostinc -o $(BUILD)/disptest_host target/disptest.c -ldl
	ASAN_OPTIONS=detect_leaks=0 LD_LIBRARY_PATH=$(CURDIR)/$(BUILD)/mockgfx ./$(BUILD)/disptest_host -t 2 -X "echo restore-ran" 2>/dev/null | grep -E 'RESULT|restore-ran'
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -Wno-unused-function $(SAN) -Ithird_party/omxil -Isrc -Ibuild/hostinc -Itarget \
	  -o $(BUILD)/vidplay_host target/vidplay.c src/h264wp.c -ldl -lpthread
	MOCKOMX_YUV=$(BUILD)/mock_U10.yuv ASAN_OPTIONS=detect_leaks=0 LD_LIBRARY_PATH=$(CURDIR)/$(BUILD)/mockgfx ./$(BUILD)/vidplay_host \
	  -l $(CURDIR)/$(BUILD)/libmockomx.so -w -f 120 -T 60 -X "echo restore-ran" $(BUILD)/h264/W10_high_noweightp.h264 2>&1 \
	  | grep -E 'RESULT (shown|h264wp)|adler32|restore-ran'
	@python3 -c "import zlib; d=open('$(BUILD)/mock_U10.yuv','rb').read(576000); \
	  print('  expected planes', *['%08x' % zlib.adler32(p) for p in (d[:384000], d[384000:480000], d[480000:])])"
	# zero-copy (vidplay -E, decoder -> EGL image texture) against the normal path, off-screen (-O):
	# the same picture (PIXELS), every frame shown; refused EGL images are reported, not hung
	for m in "" "-E"; do MOCKOMX_LOOP=1 MOCKOMX_YUV=$(BUILD)/mock_U10.yuv ASAN_OPTIONS=detect_leaks=0 LD_LIBRARY_PATH=$(CURDIR)/$(BUILD)/mockgfx \
	  ./$(BUILD)/vidplay_host -l $(CURDIR)/$(BUILD)/libmockomx.so -O $$m -w -f 120 -T 60 -r 2 $(BUILD)/qemu_U10_60.h264 2>&1 \
	  | grep -E '^PIXELS|RESULT shown' | sed 's/ (zero-copy)//' > $(BUILD)/zc$$m.txt || exit 1; done
	cat $(BUILD)/zc-E.txt
	@# the file's last frame comes with EOS (no length on an EGL buffer: not counted); a live stream has no EOS
	grep PIXELS $(BUILD)/zc.txt > $(BUILD)/zc_p.txt; grep PIXELS $(BUILD)/zc-E.txt > $(BUILD)/zc_pE.txt
	cmp $(BUILD)/zc_p.txt $(BUILD)/zc_pE.txt && test $$(grep -c '^PIXELS' $(BUILD)/zc.txt) = 3 \
	  && grep -q 'shown 11[89] frames' $(BUILD)/zc-E.txt && echo "mock-tests: zero-copy picture identical to the normal path"
	MOCKOMX_NO_EGL=1 MOCKOMX_YUV=$(BUILD)/mock_U10.yuv ASAN_OPTIONS=detect_leaks=0 LD_LIBRARY_PATH=$(CURDIR)/$(BUILD)/mockgfx \
	  ./$(BUILD)/vidplay_host -l $(CURDIR)/$(BUILD)/libmockomx.so -O -E -w -T 20 $(BUILD)/qemu_U10_60.h264 2>&1 | grep -q 'OMX_UseEGLImage #0 failed' \
	  && echo "mock-tests: zero-copy refused -> reported"
	cc -std=gnu99 -O1 -g -fPIC -shared $(HOSTQNX) -o $(BUILD)/libmockusbdi.so tests/mockusbdi.c -lpthread
	cc -std=gnu99 -O1 -g -Wall -Wextra -Werror $(SAN) -Isrc $(HOSTQNX) -Itarget -o $(BUILD)/cpdongle_host target/cpdongle.c target/cp_usb.c $(SRC) \
	  -L$(BUILD) -lmockusbdi -lpthread -Wl,-rpath,$(CURDIR)/$(BUILD)
	rm -rf $(BUILD)/cpd_out && MOCKUSB_STREAM=$(BUILD)/fake_in.bin ASAN_OPTIONS=detect_leaks=0 ./$(BUILD)/cpdongle_host -w 5 -t 25 -o $(BUILD)/cpd_out | grep RESULT
	cmp $(BUILD)/cpd_out/video.h264 $(BUILD)/decoder_tests/01_cp_high_800x480_30.h264 && echo "mock-tests: cpdongle video identical"
	rm -rf $(BUILD)/cpd_out && MOCKUSB_IFCLASS=0 MOCKUSB_STREAM=$(BUILD)/fake_in.bin ASAN_OPTIONS=detect_leaks=0 ./$(BUILD)/cpdongle_host -w 5 -t 25 -o $(BUILD)/cpd_out | grep -E "RESULT|using cfg"
	cmp $(BUILD)/cpd_out/video.h264 $(BUILD)/decoder_tests/01_cp_high_800x480_30.h264 && echo "mock-tests: interface class 0 (AutoKit rule) works too"
