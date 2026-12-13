# MIB1 HIGH CarPlay / Android Auto - the repository's Makefile
#
# For contributors (Docker only; see CONTRIBUTING.md):
#   make dev-image       once: the test container with every tool (first time 10-30 min)
#   make dev-quick       the fast tests (seconds), while you work
#   make dev-check       every test you can run (~9 min), before a pull request
#   make dev-shell       a shell inside the container
#   make dev-release-check  the full release check in it (needs your unit's files)
#
# Without the container (Linux, tools installed yourself):
#   make quick / check   the same tests, run here; make setup makes engine/.venv
#
# Maintainer (with a unit's files, before anything goes to a car):
#   make release-check   everything before a card goes to a car (engine + launcher)
#   make card            the tested card onto CARD=/media/...
#   make release-zip     the download for users (after release-check)
#   make                 the launcher only, into build/card
#   make test            every launcher test (menu, unit's GEM parser, entries, real QNX)
#   make sdcard          the complete SD card folder in build/sdcard (launcher + engine)
#
# ENGINE: the CarPlay engine (engine/; its card folder is built there by
# make sdcard-tools - release-check does it). PRIVATE: the inputs that are never
# published (default ../private, see CONTRIBUTING.md). GEMJAR: the green-menu
# jar of the unit (from its backup). DOCKER: how to call docker for the QNX
# run (e.g. DOCKER="sg docker -c").

ENGINE ?= engine
PRIVATE ?= ../private
ENGINE_CARD ?= $(ENGINE)/build/sdcard_tools/mibcarplay
PREV_MENU ?= $(ENGINE)/build/sdcard_tools/esd/Launcher-MHIG-sda0.esd
GEMJAR ?= $(firstword $(wildcard $(PRIVATE)/unit_backup/*/*-GEM.jar))
CAR_ENGDEFS ?= build/gem/car/eso/hmi/engdefs
APPIMG ?= $(PRIVATE)/unit_appimg/app.img
BUILD := build

CARD ?= /media/kali/DATA_FAST
# the engine files on the release card (everything the launcher's entries and
# ride mode call; test-card proves nothing is missing)
# No Volkswagen file is on the card: Install makes the patched start files on
# the unit from the unit's own (mibpatch, by fingerprint).
ENGINE_KEEP := carplayd hookctl usbprobe mibpatch imgdump appimg.sh RIDE.txt omxdec vtest.sh vtest.dat
ENGINE_KEEP_HOOK := install.sh uninstall.sh ride_install.sh ride_off.sh ride_ok.sh status.sh enable.sh disable.sh \
	hook.properties mibcp.jar tile_196x200.rgba

.PHONY: all setup quick check launcher test test-menu test-gem test-actions test-qnx sdcard card release-check release-passed release-zip pictures test-actions-run clean \
	dev-image dev-quick dev-check dev-shell dev-release-check

all: launcher

# ---- the dev container (Dockerfile.dev): every tool, pinned to the versions
# the release check passed with. The QNX compiler image is built from the public
# toolchain project at a fixed commit, M.I.B.'s menu file from a fixed tag.
TOOLCHAIN_GIT := https://github.com/luka-dev/qnx65-armv7-toolchain.git\#baa45224f18ae6b13c2e9c77c6663bb8181eb6a1
MIB_GIT       := https://github.com/Mr-MIBonk/M.I.B._More-Incredible-Bash.git\#V3.7.1
QNX_IMAGE     := qnx65-armv7-toolchain:8.5
DEV_IMAGE     := mibcp-dev
DOCKER_SH     := $(or $(DOCKER),sh -c)
# the repository at /work/repo, your private inputs (if any) at /work/private,
# read-only (nothing in the container can change them); your own user, so the
# files it builds are yours; --init: Ctrl-C stops it
# (first: is the container there, and built from this Dockerfile.dev?)
RECIPE := $(shell sha1sum Dockerfile.dev | cut -c1-40)
DEV_RUN = @$(DOCKER_SH) "docker image inspect --format '{{json .Config.Labels}}' $(DEV_IMAGE)" 2>/dev/null | grep -q '$(RECIPE)' || { \
	$(DOCKER_SH) "docker image inspect $(DEV_IMAGE)" > /dev/null 2>&1 \
	  && echo "STOPPED: Dockerfile.dev changed since the test container was built - run: make dev-image (a minute or two)" \
	  || echo "STOPPED: no test container yet - run: make dev-image (once; CONTRIBUTING.md, Start here)"; exit 1; }; \
	$(DOCKER_SH) "docker run --rm --init $(2) --user $$(id -u):$$(id -g) -v '$(CURDIR)':/work/repo \
	$(if $(wildcard $(PRIVATE)),-v '$(abspath $(PRIVATE))':/work/private:ro) $(DEV_IMAGE) $(1)"

dev-image:
	@$(DOCKER_SH) "docker image inspect $(QNX_IMAGE)" > /dev/null 2>&1 && echo "QNX compiler image $(QNX_IMAGE): already built" || { \
	  echo "== building the QNX compiler image (once: GCC from source, 10-30 min)"; \
	  $(DOCKER_SH) "docker buildx build --load --platform linux/amd64 --target base-env --build-arg BASE=base-8.5 -t $(QNX_IMAGE) $(TOOLCHAIN_GIT)"; }
	@echo "== building the test container $(DEV_IMAGE)"
	$(DOCKER_SH) "docker buildx build --load --platform linux/amd64 -f Dockerfile.dev -t $(DEV_IMAGE) \
	  --build-arg TOOLCHAIN_IMAGE=$(QNX_IMAGE) --build-arg RECIPE=$(RECIPE) --build-context toolchain-src=$(TOOLCHAIN_GIT) --build-context mib=$(MIB_GIT) ."

dev-quick:
	$(call DEV_RUN,make quick)

dev-check:
	$(call DEV_RUN,make check)

dev-shell:
	$(call DEV_RUN,bash,-it)

# the full release check in the container (needs your unit's files in PRIVATE).
# Its pass is for the container's tools: make card / release-zip on your own
# computer still want a release check run there.
dev-release-check:
	$(call DEV_RUN,make release-check FORCE=$(FORCE))

# without the container: engine/.venv (ffmpeg for the test videos) and a
# report of what this computer can test; safe to run again
setup:
	PRIVATE="$(PRIVATE)" bash scripts/setup.sh

launcher:
	python3 -I launcher/menu.py $(BUILD)/card

test: test-menu test-gem test-actions test-qnx test-card
	@echo "== all launcher tests passed"

test-menu: launcher
	python3 -I launcher/tests/test_menu.py $(BUILD)/card $(wildcard $(PREV_MENU))

# the unit's own green-menu parser reads our menu together with the car's own
# 87 menu files, as on the unit: 0 errors, our 5 screens loaded
test-gem: launcher
	@test -n "$(GEMJAR)" || { echo "GEMJAR not found (unit backup)"; exit 1; }
	@test -d $(CAR_ENGDEFS) || python3 -I $(ENGINE)/tools/fw/qnx6x.py $(APPIMG) extract $(BUILD)/gem/car /eso/hmi/engdefs > /dev/null
	rm -rf $(BUILD)/gem/all $(BUILD)/gem/cls && mkdir -p $(BUILD)/gem/all $(BUILD)/gem/cls
	cp $(CAR_ENGDEFS)/*.esd $(BUILD)/gem/all/ && cp $(BUILD)/card/esd/Launcher-MHIG-sda0.esd $(BUILD)/gem/all/z_launcher.esd
	javac -cp "$(GEMJAR)" -d $(BUILD)/gem/cls launcher/tests/GemParse.java 2>&1 | grep -v _JAVA_OPTIONS || true
	java -cp "$(GEMJAR):$(BUILD)/gem/cls" GemParse $(BUILD)/gem/all 2>&1 | grep -v _JAVA_OPTIONS > $(BUILD)/gem/parse.txt
	@grep -E "errors =|carplay" $(BUILD)/gem/parse.txt
	@grep -q "errors = 0" $(BUILD)/gem/parse.txt && [ $$(grep -cE "screen [0-9]+: (mib1_high_carplay_androidauto|phone_(install|settings|diagnostics|advanced))$$" $(BUILD)/gem/parse.txt) -eq 5 ] \
	  && echo "PASS the unit's GEM parser: 0 errors, all 5 launcher screens"

test-actions: launcher
	@test -d $(ENGINE_CARD)/hook || { echo "engine card folder missing: build it in $(ENGINE) (make sdcard-tools)"; exit 1; }
	sh launcher/tests/test_actions.sh $(ENGINE_CARD) $(BUILD)/card $(BUILD)/actions bash | grep -vE "^PASS" ; \
	  sh launcher/tests/test_actions.sh $(ENGINE_CARD) $(BUILD)/card $(BUILD)/actions bash > /dev/null
	python3 -I launcher/tests/green_menu.py --check $(BUILD)/card/esd/Launcher-MHIG-sda0.esd $(BUILD)/actions/shots docs/images

# the green-menu pictures in the docs, drawn from the menu file and what the
# entries print in the sandbox (launcher/tests/green_menu.py)
pictures: test-actions-run
	python3 -I launcher/tests/green_menu.py $(BUILD)/card/esd/Launcher-MHIG-sda0.esd $(BUILD)/actions/shots docs/images
test-actions-run: launcher
	@test -d $(ENGINE_CARD)/hook || { echo "engine card folder missing: build it in $(ENGINE) (make sdcard-tools)"; exit 1; }
	sh launcher/tests/test_actions.sh $(ENGINE_CARD) $(BUILD)/card $(BUILD)/actions bash > /dev/null

test-qnx: launcher
	DOCKER="$(DOCKER)" sh launcher/tests/qnx_run.sh $(ENGINE_CARD) $(BUILD)/card $(BUILD)/qnx_launcher.txt
	python3 -I launcher/tests/check_qnx.py $(BUILD)/qnx_launcher.txt | grep -vE "^PASS"; python3 -I launcher/tests/check_qnx.py $(BUILD)/qnx_launcher.txt > /dev/null

# the release card's engine folder: complete for every entry and ride mode,
# no media files
test-card: sdcard
	sh launcher/tests/test_card.sh $(BUILD)/sdcard launcher/act.sh $(ENGINE)/tools/mib | grep -vE "^PASS"; \
	  sh launcher/tests/test_card.sh $(BUILD)/sdcard launcher/act.sh $(ENGINE)/tools/mib > /dev/null

# the SD card: the launcher, its menu at the green-menu link path, the engine
sdcard: launcher
	@test -d $(ENGINE_CARD) || { echo "engine card folder missing: build it in $(ENGINE) (make sdcard-tools)"; exit 1; }
	rm -rf $(BUILD)/sdcard && mkdir -p $(BUILD)/sdcard
	cp -R $(BUILD)/card/MIB1_HIGH_CarPlay_AndroidAuto $(BUILD)/card/esd $(BUILD)/sdcard/
	# only what the phone program, ride mode and the launcher use (not the
	# developer test plans, test programs, videos and sounds: the car's own
	# media player plays WAV files it finds on the card)
	mkdir -p $(BUILD)/sdcard/mibcarplay/hook $(BUILD)/sdcard/mibcarplay/ride
	cd $(ENGINE_CARD) && cp $(ENGINE_KEEP) $(CURDIR)/$(BUILD)/sdcard/mibcarplay/ && \
	  cp $(addprefix hook/,$(ENGINE_KEEP_HOOK)) $(CURDIR)/$(BUILD)/sdcard/mibcarplay/hook/ && \
	  cp ride/supervisor.sh ride/ride.conf $(CURDIR)/$(BUILD)/sdcard/mibcarplay/ride/
	cp launcher/START_HERE.txt $(BUILD)/sdcard/
	cp LICENSE $(BUILD)/sdcard/LICENSE.txt
	@echo "SD card folder: $(BUILD)/sdcard (copy its contents to the card root)"

# for anyone changing the code: what can run here runs, what needs inputs this
# computer lacks (the QNX toolchain, the unit's own files) is listed as
# skipped. Never a substitute for release-check (no PASSED stamp).
# quick: only the fast tests (protocol, controller, menu: seconds).
quick:
	@DOCKER="$(DOCKER)" PRIVATE="$(PRIVATE)" bash launcher/tests/dev_check.sh --quick

check:
	@DOCKER="$(DOCKER)" PRIVATE="$(PRIVATE)" bash launcher/tests/dev_check.sh

# everything before a card goes to the car (launcher/tests/release_check.sh): the
# engine's full suite, its car rehearsal (real QNX in QEMU) and every launcher
# test. Builds once, runs the PC tests and the emulator tests side by side,
# and skips a group only if every file it reads is unchanged since it passed
# (FORCE=1: everything). The result is kept for make card.
release-check:
	@mkdir -p $(BUILD)/release
	DOCKER="$(DOCKER)" FORCE="$(FORCE)" bash launcher/tests/release_check.sh $(ENGINE) $(BUILD)

# the SD card (CARD=mount point): the card's current menu file is kept in
# $(BUILD)/card_backup first; then the launcher, its menu and the engine are
# copied and every file compared; the drive logs and the ride switch stay
# only a card or zip whose inputs are exactly the ones the release check
# passed (checked first, before anything is built or copied)
release-passed:
	@h=$$(bash launcher/tests/release_check.sh --hash $(ENGINE) $(BUILD)); \
	  [ -f $(BUILD)/release/PASSED ] && [ "$$(cat $(BUILD)/release/PASSED)" = "$$h" ] || \
	  { echo "STOPPED: run make release-check first (it has not passed, or files changed since it passed)"; exit 1; }

card: release-passed
	@test -d $(CARD) || { echo "no SD card at $(CARD)"; exit 1; }
	$(MAKE) --no-print-directory sdcard
	mkdir -p $(BUILD)/card_backup
	@if [ -f $(CARD)/esd/Launcher-MHIG-sda0.esd ] && [ ! -f $(BUILD)/card_backup/Launcher-MHIG-sda0.esd ]; then \
	  cp $(CARD)/esd/Launcher-MHIG-sda0.esd $(BUILD)/card_backup/ && echo "the card's previous menu kept: $(BUILD)/card_backup/Launcher-MHIG-sda0.esd"; fi
	mkdir -p $(CARD)/esd
	cp -R $(BUILD)/sdcard/MIB1_HIGH_CarPlay_AndroidAuto $(BUILD)/sdcard/mibcarplay $(CARD)/
	cp $(BUILD)/sdcard/esd/Launcher-MHIG-sda0.esd $(CARD)/esd/
	cp $(BUILD)/sdcard/START_HERE.txt $(BUILD)/sdcard/LICENSE.txt $(CARD)/
	@# engine files on the card that are no longer shipped: listed (not
	@# deleted here); the drive logs, switch, backups and action log are kept
	@cd $(CARD)/mibcarplay && n=0 && for f in $$(find . -type f); do \
	  case "$$f" in ./rides/*|./ride/on|./ride/last_screen|./hook/actions.log|./hook/backup/*|./appimg/*|./results_*) continue ;; esac; \
	  [ -f "$(CURDIR)/$(BUILD)/sdcard/mibcarplay/$$f" ] || { n=$$((n+1)); echo "mibcarplay/$${f#./}"; }; done > $(CURDIR)/$(BUILD)/card_stale.txt; \
	  echo "engine files on the card no longer used: $$(wc -l < $(CURDIR)/$(BUILD)/card_stale.txt) (list: $(BUILD)/card_stale.txt)"
	sync
	@n=0; bad=0; cd $(BUILD)/sdcard && for f in $$(find . -type f); do n=$$((n+1)); cmp -s "$$f" "$(CARD)/$$f" || { bad=$$((bad+1)); echo "DIFF $$f"; }; done; \
	  echo "card: $$n files, $$bad different"; [ $$bad = 0 ]

# the download for everybody (GitHub release): exactly the card the release
# check passed, plus START_HERE.txt - unpack onto an empty SD card. The
# publish check runs first (no private data, no Volkswagen file).
VERSION := $(shell sed -n 's/^VERSION = "\(.*\)"/\1/p' launcher/menu.py)
ZIP := $(BUILD)/MIB1_HIGH_CarPlay_AndroidAuto-v$(VERSION).zip
release-zip: release-passed
	$(MAKE) --no-print-directory sdcard
	python3 -I $(ENGINE)/tools/publish_check.py $(CURDIR) $(CURDIR)/$(BUILD)/sdcard
	cd $(BUILD)/sdcard && zip -q -r -X -FS $(CURDIR)/$(ZIP) .
	cd $(BUILD) && sha256sum $(notdir $(ZIP)) | tee $(notdir $(ZIP)).sha256

clean:
	rm -rf $(BUILD)
