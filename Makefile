CC       := clang
ARCH     := arm64
MIN_VER  := 15.0
GLASS_SDK := 26.0
AVAIL    := -Werror=unguarded-availability-new

CFLAGS   := -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) $(AVAIL) \
            -std=c17 -O2 -Wall -Wextra -Wno-unused-parameter \
            -fPIC -MMD -MP \
            -Idylib -Ivendor -Ivendor/dobby/include
LDFLAGS  := -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) \
            -dynamiclib -install_name @rpath/notproton.dylib

FRAMEWORKS := -framework CoreFoundation -framework CoreGraphics -framework ApplicationServices

DOBBY_DIR  := build/dobby
DOBBY_LIBS := $(DOBBY_DIR)/libdobby.a \
              $(DOBBY_DIR)/builtin-plugin/SymbolResolver/libdobby_symbol_resolver.a \
              $(DOBBY_DIR)/builtin-plugin/SymbolResolver/libmacho_ctx_kit.a \
              $(DOBBY_DIR)/builtin-plugin/SymbolResolver/libshared_cache_ctx_kit.a \
              $(DOBBY_DIR)/external/osbase/libosbase.a \
              $(DOBBY_DIR)/external/logging/liblogging.a

SRCS := \
	dylib/core/loader.c \
	dylib/core/macho.c \
	dylib/core/island.c \
	dylib/resolver/anchor.c \
	dylib/resolver/aob.c \
	dylib/resolver/resolver.c \
	dylib/resolver/sigdb.c \
	dylib/util/log.c \
	dylib/util/file.c \
	dylib/util/peicon.c \
	dylib/util/pe.c \
	dylib/hooks/hooks.c \
	dylib/hooks/hook_compat.c \
	dylib/hooks/hook_shortcut.c \
	dylib/hooks/hook_icon.c \
	dylib/hooks/hook_shortcut_bundle.c \
	dylib/hooks/hook_webui.c \
	dylib/hooks/hook_webpatch.c \
	dylib/hooks/hook_spawn.c \
	dylib/hooks/hook_launch.c \
	dylib/hooks/hook_activate.c \
	dylib/hooks/hook_rumble.c \
	dylib/hooks/hook_access.c \
	dylib/hooks/hook_inputgen.c \
	dylib/hooks/hook_ceg.c \
	dylib/feats/ceg.c \
	dylib/feats/compat.c \
	dylib/feats/webui.c \
	dylib/feats/compatsvc.c \
	dylib/feats/defaults.c \
	dylib/feats/compatpage.c \
	dylib/feats/prefixstate.c \
	dylib/feats/usershortcuts.c \
	dylib/feats/conf.c \
	dylib/feats/webpatch.c \
	dylib/feats/pluginlaunch.c \
	dylib/feats/nativeplatform.c \
	vendor/cJSON.c

OUT_DIR     := out
TEST_CC     := $(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -g \
	-Wall -Wextra -Wno-unused-parameter -Idylib

GENERATED_DIR := $(OUT_DIR)/generated
RUN_SCRIPT_H  := $(GENERATED_DIR)/compat_run.h
NATIVE_RUN_H  := $(GENERATED_DIR)/native_run.h
NATIVE_RUN_SH := $(GENERATED_DIR)/native_run.sh
CFLAGS += -I$(GENERATED_DIR)

ARM64_DYLIB := $(OUT_DIR)/notproton.arm64.dylib
X86_STUB    := $(OUT_DIR)/notproton.x86_64.dylib
TARGET      := $(OUT_DIR)/notproton.dylib

OBJS := $(patsubst %.c,$(OUT_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean rebuild dobby deploy dylib dylib-install sigcheck fonts fonts-install app-payload app app-zip \
        anchorcheck callscheck rumblecheck islandcheck inputgencheck sigdb-fixtures webpatch-fixtures peicon-fixtures ceg-check panel-behavior app-tests \
        featcheck featstagecheck runnervariantcheck conf-fixtures confcheck \
        tests-list overlay-shim overlay-shim-install overlay-shim-tests \
        plugin-host plugin-host-install plugin-host-tests patchcheck npload \
        overlay-shim-bench iconmaker icon \
        appinfo ownlaunch ownlaunch-check helpers-install ntdll-resolve bridge runcheck compatcheck envpasscheck \
        compatsvc-check prefixstate-check defaults-check compatpage-check defaults-drift plugin-defaults-parity shortcutcheck scriptcheck envcheck buildcheck settingscheck routecheck bridgecheck gamedrivecheck extdrivecheck launchercheck bundlecheck launch-shell pluginlaunch-check activatecheck access-check nativecheck FORCE

APP_PAYLOAD := app/Sources/NotProtonApp/Resources/payload

all: $(TARGET) $(APP_PAYLOAD)

dylib: $(TARGET)

# SwiftPM's `.copy("Resources/payload")` in Package.swift needs this directory
# to exist
$(APP_PAYLOAD):
	@mkdir -p $(APP_PAYLOAD)

TEST_PATHS := dylib/tests overlay-shim/tests game-space/tests app/Tests

tests-list:
	@for p in $(TEST_PATHS); do echo $$p; done

# A check with no inputs left is reported
SKIP = echo "==> $(1): $(2) not present, skipped"

runcheck:
	@if ! command -v shellcheck >/dev/null 2>&1; then \
		$(call SKIP,runcheck,shellcheck); exit 0; fi; \
	shellcheck dylib/feats/compat_run.sh && sh -n dylib/feats/compat_run.sh && \
	$(MAKE) -s $(NATIVE_RUN_SH) && shellcheck $(NATIVE_RUN_SH) && sh -n $(NATIVE_RUN_SH) && \
	echo "==> runcheck: the run scripts lint and parse clean"

.PHONY: nativecheck
nativecheck: $(NATIVE_RUN_SH)
	@sh dylib/tests/nativecheck.sh $(NATIVE_RUN_SH)

.PHONY: seedcheck
seedcheck:
	@if [ ! -f dylib/tests/seedcheck.sh ]; then $(call SKIP,seedcheck,dylib/tests/seedcheck.sh); exit 0; fi; \
	sh dylib/tests/seedcheck.sh dylib/feats/compat_run.sh

envcheck:
	@if [ ! -f dylib/tests/envcheck.sh ]; then $(call SKIP,envcheck,dylib/tests/envcheck.sh); exit 0; fi; \
	sh dylib/tests/envcheck.sh dylib/feats/compat_run.sh

buildcheck:
	@if [ ! -f dylib/tests/buildcheck.sh ]; then $(call SKIP,buildcheck,dylib/tests/buildcheck.sh); exit 0; fi; \
	sh dylib/tests/buildcheck.sh dylib/feats/compat_run.sh

settingscheck:
	@if [ ! -f dylib/tests/settingscheck.sh ]; then $(call SKIP,settingscheck,dylib/tests/settingscheck.sh); exit 0; fi; \
	sh dylib/tests/settingscheck.sh dylib/feats/compat_run.sh

routecheck:
	@if [ ! -f dylib/tests/routecheck.sh ]; then $(call SKIP,routecheck,dylib/tests/routecheck.sh); exit 0; fi; \
	sh dylib/tests/routecheck.sh dylib/feats/compat_run.sh

bridgecheck:
	@if [ ! -f dylib/tests/bridgecheck.sh ]; then $(call SKIP,bridgecheck,dylib/tests/bridgecheck.sh); exit 0; fi; \
	sh dylib/tests/bridgecheck.sh dylib/feats/compat_run.sh

envpasscheck:
	@if [ ! -f dylib/tests/envpasscheck.sh ]; then \
		$(call SKIP,envpasscheck,dylib/tests/envpasscheck.sh); exit 0; fi; \
	sh dylib/tests/envpasscheck.sh dylib/feats/compat_run.sh

featstagecheck:
	@if [ ! -f dylib/tests/featstagecheck.sh ]; then \
		$(call SKIP,featstagecheck,dylib/tests/featstagecheck.sh); exit 0; fi; \
	sh dylib/tests/featstagecheck.sh dylib/feats/compat_run.sh

runnervariantcheck:
	@if [ ! -f dylib/tests/runnervariantcheck.sh ]; then \
		$(call SKIP,runnervariantcheck,dylib/tests/runnervariantcheck.sh); exit 0; fi; \
	sh dylib/tests/runnervariantcheck.sh dylib/feats/compat_run.sh

gamedrivecheck:
	@if [ ! -f dylib/tests/gamedrivecheck.sh ]; then $(call SKIP,gamedrivecheck,dylib/tests/gamedrivecheck.sh); exit 0; fi; \
	sh dylib/tests/gamedrivecheck.sh dylib/feats/compat_run.sh

extdrivecheck:
	@if [ ! -f dylib/tests/extdrivecheck.sh ]; then $(call SKIP,extdrivecheck,dylib/tests/extdrivecheck.sh); exit 0; fi; \
	sh dylib/tests/extdrivecheck.sh dylib/feats/compat_run.sh

launchercheck:
	@if [ ! -f dylib/tests/launchercheck.sh ]; then $(call SKIP,launchercheck,dylib/tests/launchercheck.sh); exit 0; fi; \
	sh dylib/tests/launchercheck.sh dylib/feats/compat_run.sh

bundlecheck: $(OUT_DIR)/appinfo
	sh dylib/tests/bundlecheck.sh $(APPINFO) dylib/feats/compat_run.sh

.PHONY: mincheck
mincheck:
	@sh dylib/tests/mincheck.sh "$(APP_BUNDLE)" "$(MIN_VER)" "$(GLASS_SDK)"

.PHONY: l10ncheck
l10ncheck:
	@bin=$$(swift build --package-path app -c release --show-bin-path); \
	python3 dylib/tests/l10ncheck.py app/Sources/NotProtonApp/Resources/Localization/Localizable.xcstrings \
		"$$bin/../../Intermediates.noindex/NotProtonApp.build/$$(basename "$$bin")" zh-Hans it de fr

# runcheck checks both run scripts
SCRIPTS := $(shell git ls-files '*.sh' 2>/dev/null | grep -v '^dylib/feats/\(compat\|native\)_run\.sh$$')

scriptcheck:
	@if ! command -v shellcheck >/dev/null 2>&1; then \
		$(call SKIP,scriptcheck,shellcheck); exit 0; fi; \
	if [ -z "$(strip $(SCRIPTS))" ]; then $(call SKIP,scriptcheck,a git checkout); exit 0; fi; \
	for s in $(SCRIPTS); do \
		shellcheck "$$s" || exit 1; \
		sh -n "$$s" || exit 1; \
	done; \
	echo "==> scriptcheck: $(words $(SCRIPTS)) scripts lint and parse clean"

COMPATCHECK := $(OUT_DIR)/compatcheck

compatcheck: $(RUN_SCRIPT_H) $(NATIVE_RUN_H)
	@if [ ! -f dylib/tests/compatcheck.c ]; then $(call SKIP,compatcheck,dylib/tests/compatcheck.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -I$(GENERATED_DIR) \
	  -o $(COMPATCHECK) dylib/tests/compatcheck.c && \
	$(COMPATCHECK)

PREFIXSTATE_CHECK := $(OUT_DIR)/prefixstate-check

prefixstate-check:
	@if [ ! -f dylib/tests/prefixstate-check.c ]; then $(call SKIP,prefixstate-check,dylib/tests/prefixstate-check.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -o $(PREFIXSTATE_CHECK) dylib/tests/prefixstate-check.c && \
	$(PREFIXSTATE_CHECK)

COMPATSVC_CHECK := $(OUT_DIR)/compatsvc-check

compatsvc-check:
	@if [ ! -f dylib/tests/compatsvc-check.c ]; then $(call SKIP,compatsvc-check,dylib/tests/compatsvc-check.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -o $(COMPATSVC_CHECK) dylib/tests/compatsvc-check.c && \
	$(COMPATSVC_CHECK)

DEFAULTS_CHECK := $(OUT_DIR)/defaults-check

$(DEFAULTS_CHECK): dylib/tests/defaults-check.c dylib/feats/defaults.c dylib/feats/defaults.h \
                   dylib/util/buildid.h dylib/util/file.c dylib/util/file.h
	@mkdir -p $(dir $@)
	$(TEST_CC) -o $@ dylib/tests/defaults-check.c dylib/util/file.c

defaults-check: $(DEFAULTS_CHECK)
	@$(DEFAULTS_CHECK)

COMPATPAGE_CHECK := $(OUT_DIR)/compatpage-check

compatpage-check:
	@if [ ! -f dylib/tests/compatpage-check.c ]; then $(call SKIP,compatpage-check,dylib/tests/compatpage-check.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -o $(COMPATPAGE_CHECK) dylib/tests/compatpage-check.c dylib/feats/defaults.c dylib/util/file.c && \
	$(COMPATPAGE_CHECK)

defaults-drift: $(DEFAULTS_CHECK)
	@sh dylib/tests/defaults-drift.sh $(DEFAULTS_CHECK)

plugin-defaults-parity:
	@mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(OUT_DIR)/panel-emit \
	  dylib/tests/panel-behavior/emit.c dylib/feats/conf.c dylib/feats/defaults.c dylib/util/file.c -framework CoreGraphics -framework CoreFoundation && \
	sh dylib/tests/plugin-defaults-parity.sh $(OUT_DIR)/panel-emit

SHORTCUT_BUNDLE_CHECK := $(OUT_DIR)/shortcut-bundle-check
SHORTCUTCHECK         := $(OUT_DIR)/shortcutcheck

shortcutcheck: $(OUT_DIR)/iconmaker
	@if [ ! -f dylib/tests/shortcutcheck.c ]; then $(call SKIP,shortcutcheck,dylib/tests/shortcutcheck.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -o $(SHORTCUT_BUNDLE_CHECK) dylib/tests/shortcut-bundle-check.c && \
	$(SHORTCUT_BUNDLE_CHECK) && \
	$(TEST_CC) -o $(SHORTCUTCHECK) dylib/tests/shortcutcheck.c && \
	$(SHORTCUTCHECK) && \
	python3 dylib/tests/shortcut-launch.py $(OUT_DIR)/iconmaker && \
	python3 dylib/tests/iconcheck.py $(OUT_DIR)/iconmaker

sigcheck:
	@if [ ! -f dylib/tests/sigcheck.py ]; then $(call SKIP,sigcheck,dylib/tests/sigcheck.py); exit 0; fi; \
	python3 dylib/tests/sigcheck.py

# Validates anchors against a real dlopen'd steamclient.dylib
ANCHORCHECK := $(OUT_DIR)/anchorcheck
ANCHORCHECK_SRCS := dylib/tests/anchorcheck.c \
	dylib/core/macho.c dylib/resolver/aob.c dylib/resolver/anchor.c \
	dylib/resolver/resolver.c dylib/resolver/sigdb.c \
	dylib/util/log.c dylib/util/file.c vendor/cJSON.c

$(ANCHORCHECK): $(ANCHORCHECK_SRCS) FORCE
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -Ivendor \
	  -o $@ $(ANCHORCHECK_SRCS)

anchorcheck:
	@if [ ! -f dylib/tests/anchorcheck.c ]; then $(call SKIP,anchorcheck,dylib/tests/anchorcheck.c); exit 0; fi; \
	$(MAKE) -s $(ANCHORCHECK) && $(ANCHORCHECK) && $(MAKE) -s $(RUMBLECHECK) && $(RUMBLECHECK) --live && \
	$(MAKE) -s $(ISLANDCHECK) && $(ISLANDCHECK) --live && \
	$(MAKE) -s $(INPUTGENCHECK) && $(INPUTGENCHECK) --live

CALLSCHECK := $(OUT_DIR)/callscheck
CALLSCHECK_SRCS := dylib/tests/callscheck.c $(filter-out dylib/tests/anchorcheck.c,$(ANCHORCHECK_SRCS))

$(CALLSCHECK): $(CALLSCHECK_SRCS) FORCE
	@mkdir -p $(dir $@)
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -g -O1 \
	  -Wall -Wextra -Wno-unused-parameter -Idylib -Ivendor \
	  -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -o $@ $(CALLSCHECK_SRCS)

callscheck:
	@if [ ! -f dylib/tests/callscheck.c ]; then $(call SKIP,callscheck,dylib/tests/callscheck.c); exit 0; fi; \
	$(MAKE) -s $(CALLSCHECK) && $(CALLSCHECK)

ISLANDCHECK := $(OUT_DIR)/islandcheck
ISLANDCHECK_SRCS := dylib/tests/islandcheck.c dylib/core/island.c dylib/core/macho.c dylib/util/log.c dylib/util/file.c

$(ISLANDCHECK): $(ISLANDCHECK_SRCS) $(DOBBY_LIBS) FORCE
	@mkdir -p $(dir $@)
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -g -O1 \
	  -Wall -Wextra -Wno-unused-parameter -Idylib \
	  -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -o $@ $(ISLANDCHECK_SRCS) $(DOBBY_LIBS) -lc++

islandcheck:
	@if [ ! -f dylib/tests/islandcheck.c ]; then $(call SKIP,islandcheck,dylib/tests/islandcheck.c); exit 0; fi; \
	$(MAKE) -s $(ISLANDCHECK) && $(ISLANDCHECK)

RUMBLECHECK := $(OUT_DIR)/rumblecheck
RUMBLECHECK_SRCS := dylib/tests/rumblecheck.c $(filter-out dylib/tests/anchorcheck.c,$(ANCHORCHECK_SRCS))

$(RUMBLECHECK): $(RUMBLECHECK_SRCS) dylib/hooks/hook_rumble.c FORCE
	@mkdir -p $(dir $@)
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -g -O1 \
	  -Wall -Wextra -Wno-unused-parameter -Idylib -Ivendor \
	  -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -o $@ $(RUMBLECHECK_SRCS) -framework CoreFoundation

rumblecheck:
	@if [ ! -f dylib/tests/rumblecheck.c ]; then $(call SKIP,rumblecheck,dylib/tests/rumblecheck.c); exit 0; fi; \
	$(MAKE) -s $(RUMBLECHECK) && $(RUMBLECHECK)

INPUTGENCHECK := $(OUT_DIR)/inputgencheck
INPUTGENCHECK_SRCS := dylib/tests/inputgencheck.c dylib/core/island.c $(filter-out dylib/tests/anchorcheck.c,$(ANCHORCHECK_SRCS))

$(INPUTGENCHECK): $(INPUTGENCHECK_SRCS) dylib/hooks/hook_inputgen.c FORCE
	@mkdir -p $(dir $@)
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -g -O1 \
	  -Wall -Wextra -Wno-unused-parameter -Idylib -Ivendor \
	  -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -o $@ $(INPUTGENCHECK_SRCS) -framework CoreFoundation

inputgencheck:
	@if [ ! -f dylib/tests/inputgencheck.c ]; then $(call SKIP,inputgencheck,dylib/tests/inputgencheck.c); exit 0; fi; \
	$(MAKE) -s $(INPUTGENCHECK) && $(INPUTGENCHECK)

CONF_FIXTURES := dylib/tests/conf-fixtures
CONFDUMP      := $(OUT_DIR)/confdump

$(CONFDUMP): dylib/tests/confdump.c dylib/feats/conf.c dylib/feats/conf.h dylib/util/file.c dylib/util/file.h
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -o $@ dylib/tests/confdump.c dylib/feats/conf.c dylib/util/file.c

# One corpus, both readers: webpatch.c through confdump, compat_run.sh through its own
# normaliser. A difference between them is a difference between the panel and the launch.
conf-fixtures:
	@if [ ! -d $(CONF_FIXTURES) ] || [ ! -f dylib/tests/confdump.c ]; then \
		$(call SKIP,conf-fixtures,$(CONF_FIXTURES)); exit 0; fi; \
	$(MAKE) -s $(CONFDUMP) || exit 1; \
	ex=$$($(CONFDUMP) examples) || exit 1; \
	printf '%s\n' "$$ex" | grep -q '^== ' || { echo "FAIL: no example confs read"; exit 1; }; \
	bad=$$(printf '%s\n' "$$ex" | grep '^!' || true); \
	[ -z "$$bad" ] || { echo "FAIL: bad example conf"; echo "$$bad"; exit 1; }; \
	tmp=$$(mktemp -d); \
	grep -v '^\#' $(CONF_FIXTURES)/EXPECTED | grep -v '^$$' > $$tmp/want; \
	$(CONFDUMP) $(CONF_FIXTURES) > $$tmp/got || { rm -rf $$tmp; exit 1; }; \
	if ! diff -u $$tmp/want $$tmp/got > $$tmp/diff; then \
		echo "FAIL: webpatch.c's reader does not read the corpus as EXPECTED says"; \
		head -40 $$tmp/diff; rm -rf $$tmp; exit 1; fi; \
	n=$$(grep -c . $$tmp/got); \
	exl=$$($(CONFDUMP) --lang examples/plugins | grep '^!' || true); \
	[ -z "$$exl" ] || { echo "FAIL: bad example translation"; echo "$$exl"; rm -rf $$tmp; exit 1; }; \
	grep -v '^\#' $(CONF_FIXTURES)/LANG_EXPECTED | grep -v '^$$' > $$tmp/want; \
	$(CONFDUMP) --lang $(CONF_FIXTURES)/plugins > $$tmp/got || { rm -rf $$tmp; exit 1; }; \
	if ! diff -u $$tmp/want $$tmp/got > $$tmp/diff; then \
		echo "FAIL: translation files are not read as LANG_EXPECTED says"; \
		head -40 $$tmp/diff; rm -rf $$tmp; exit 1; fi; \
	l=$$(grep -c . $$tmp/got); \
	x=$(CONF_FIXTURES)/xdg; \
	grep -v '^\#' $$x/EXPECTED | grep -v '^$$' > $$tmp/want; \
	$(CONFDUMP) --dirs $$x/base $$x/over > $$tmp/got || { rm -rf $$tmp; exit 1; }; \
	if ! diff -u $$tmp/want $$tmp/got > $$tmp/diff; then \
		echo "FAIL: webpatch.c's reader does not merge the config folder as xdg/EXPECTED says"; \
		head -40 $$tmp/diff; rm -rf $$tmp; exit 1; fi; \
	grep -v '^\#' $$x/TR_EXPECTED | grep -v '^$$' > $$tmp/want; \
	$(CONFDUMP) --tr $$x/base/plugins $$x/over/plugins > $$tmp/got || { rm -rf $$tmp; exit 1; }; \
	if ! diff -u $$tmp/want $$tmp/got > $$tmp/diff; then \
		echo "FAIL: translations are not taken from their plugin's folder as xdg/TR_EXPECTED says"; \
		head -40 $$tmp/diff; rm -rf $$tmp; exit 1; fi; \
	rm -rf $$tmp; \
	echo "==> conf fixtures: $$n normalised lines match EXPECTED, $$l match LANG_EXPECTED, the config folder merges"

confcheck:
	@if [ ! -f dylib/tests/confcheck.sh ]; then \
		$(call SKIP,confcheck,dylib/tests/confcheck.sh); exit 0; fi; \
	$(MAKE) -s $(CONFDUMP) || exit 1; \
	sh dylib/tests/confcheck.sh dylib/feats/compat_run.sh $(CONF_FIXTURES) $(CONFDUMP)

SIGDB_FIXTURES := dylib/tests/sigdb-fixtures

sigdb-fixtures:
	@if [ ! -d $(SIGDB_FIXTURES) ] || [ ! -f dylib/tests/anchorcheck.c ]; then \
		$(call SKIP,sigdb-fixtures,$(SIGDB_FIXTURES)); exit 0; fi; \
	$(MAKE) -s $(ANCHORCHECK) || exit 1; \
	fail=0; n=0; \
	for f in $(SIGDB_FIXTURES)/*.json; do \
		n=$$((n+1)); \
		want=$$(awk -v name="$${f##*/}" '$$2 == name { print $$1 }' $(SIGDB_FIXTURES)/EXPECTED); \
		out=$$($(ANCHORCHECK) "$$f" 2>&1); rc=$$?; \
		if [ $$rc -ge 128 ]; then echo "crashed (rc=$$rc): $$f"; fail=1; continue; fi; \
		if [ $$rc -eq 3 ]; then \
			echo "anchorcheck cannot run here, so none of these fixtures were checked:"; \
			echo "$$out" | tail -1; fail=1; break; fi; \
		if [ -z "$$want" ]; then \
			echo "no expected status in $(SIGDB_FIXTURES)/EXPECTED: $$f"; fail=1; continue; fi; \
		if [ "$$rc" != "$$want" ]; then \
			echo "expected $$want, got $$rc: $$f"; fail=1; fi; \
	done; \
	if [ $$fail -ne 0 ]; then exit 1; fi; \
	echo "==> $$n sigdb fixtures: none crashed, each exited as $(SIGDB_FIXTURES)/EXPECTED records"

PEICON_CHECK := $(OUT_DIR)/peicon-check

$(PEICON_CHECK): dylib/tests/peicon-check.c dylib/util/peicon.c dylib/util/peicon.h \
                 dylib/util/pe.c dylib/util/pe.h
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -o $@ dylib/tests/peicon-check.c dylib/util/peicon.c dylib/util/pe.c

peicon-fixtures:
	@if [ ! -f dylib/tests/peicon-check.c ]; then \
		$(call SKIP,peicon-fixtures,dylib/tests/peicon-check.c); exit 0; fi; \
	$(MAKE) -s $(PEICON_CHECK) || exit 1; \
	tmp=$$(mktemp -d); \
	$(PEICON_CHECK) "$$tmp"; rc=$$?; \
	rm -rf "$$tmp"; \
	if [ $$rc -eq 9 ]; then \
		echo "peicon-check ran out of time, so a hostile resource tree is unbounded"; fi; \
	exit $$rc

CEG_CHECK := $(OUT_DIR)/ceg-check
CEG_CHECK_SRCS := dylib/tests/ceg-check.c dylib/feats/ceg.c dylib/util/pe.c dylib/util/file.c \
                  dylib/util/log.c

$(CEG_CHECK): $(CEG_CHECK_SRCS) dylib/feats/ceg.h dylib/util/a64.h dylib/util/pe.h dylib/util/file.h \
              dylib/util/spawn.h
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -DNP_CEG_CALL_TIMEOUT_S=2 -o $@ $(CEG_CHECK_SRCS)

ceg-check:
	@if [ ! -f dylib/tests/ceg-check.c ]; then $(call SKIP,ceg-check,dylib/tests/ceg-check.c); exit 0; fi; \
	$(MAKE) -s $(CEG_CHECK) && $(CEG_CHECK)

GATECHECK         := $(OUT_DIR)/gatecheck
FEATCHECK         := $(OUT_DIR)/featcheck
WEBPATCH_FIXTURES := dylib/tests/webpatch-fixtures

$(GATECHECK): FORCE dylib/tests/gatecheck.c dylib/feats/webpatch.c dylib/feats/webpatch.h \
              dylib/feats/conf.c dylib/feats/conf.h dylib/feats/defaults.c dylib/feats/defaults.h dylib/util/file.c
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -o $@ dylib/tests/gatecheck.c dylib/feats/conf.c dylib/feats/defaults.c dylib/util/file.c -framework CoreGraphics -framework CoreFoundation

NATIVEPLATFORMCHECK := $(OUT_DIR)/nativeplatformcheck

$(NATIVEPLATFORMCHECK): FORCE dylib/tests/nativeplatformcheck.c dylib/feats/nativeplatform.c dylib/feats/nativeplatform.h dylib/util/file.c
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -DHELPER_TIMEOUT_MS=1000 -o $@ dylib/tests/nativeplatformcheck.c dylib/feats/nativeplatform.c dylib/util/file.c

$(FEATCHECK): FORCE dylib/tests/featcheck.c dylib/feats/webpatch.c dylib/feats/webpatch.h \
              dylib/feats/conf.c dylib/feats/conf.h dylib/feats/defaults.c dylib/feats/defaults.h \
              dylib/util/file.c
	@mkdir -p $(dir $@)
	$(TEST_CC) -O1 -o $@ dylib/tests/featcheck.c dylib/feats/conf.c dylib/feats/defaults.c dylib/util/file.c -framework CoreGraphics -framework CoreFoundation

featcheck:
	@if [ ! -f dylib/tests/featcheck.c ]; then \
		$(call SKIP,featcheck,dylib/tests/featcheck.c); exit 0; fi; \
	$(MAKE) -s $(FEATCHECK) || exit 1; \
	$(FEATCHECK)

webpatch-fixtures:
	@if [ ! -d $(WEBPATCH_FIXTURES) ] || [ ! -f dylib/tests/gatecheck.c ]; then \
		$(call SKIP,webpatch-fixtures,$(WEBPATCH_FIXTURES)); exit 0; fi; \
	$(MAKE) -s $(GATECHECK) || exit 1; \
	$(GATECHECK) || exit 1; \
	fail=0; tmp=$$(mktemp -d); n=0; \
	for good in $(WEBPATCH_FIXTURES)/gates.*.js; do \
		n=$$(( $$n + 1 )); base=$$(basename $$good .js); \
		cat $$good $$good > $$tmp/$$base.doubled.js; \
		head -c $$(( $$(stat -f %z $$good) / 2 )) $$good > $$tmp/$$base.truncated.js; \
		for spec in "$$good:APPLIED" "$$tmp/$$base.doubled.js:REJECTED" \
		            "$$tmp/$$base.truncated.js:REJECTED"; do \
			f=$${spec%:*}; want=$${spec##*:}; \
			out=$$($(GATECHECK) "$$f" 2>&1); rc=$$?; \
			case "$$out" in *WRONG*) echo "$$out"; fail=1 ;; esac; \
			case "$$out" in *$$want*) ;; *) echo "expected $$want: $$out"; fail=1 ;; esac; \
			if [ $$rc -ne 0 ]; then fail=1; fi; \
		done; \
	done; \
	for f in $(WEBPATCH_FIXTURES)/library.*.js; do \
		out=$$($(GATECHECK) --library "$$f" $$tmp/$$(basename $$f .js).out.js 2>&1) || { echo "$$out"; fail=1; }; \
		out=$$($(GATECHECK) --library-literal "$$f" $$tmp/$$(basename $$f .js).literal.out.js 2>&1) || { echo "$$out"; fail=1; }; \
	done; \
	out=$$($(GATECHECK) --older-filter $$tmp/library.older.out.js 2>&1) || { echo "$$out"; fail=1; }; \
	for f in $(WEBPATCH_FIXTURES)/launch.*.js; do \
		b=$$(basename $$f .js); \
		sed -e 's/"showing launch options"/`showing launch options`/' \
		    -e 's/"#AppProperties_LaunchOptionsSection"/`#AppProperties_LaunchOptionsSection`/' $$f > $$tmp/$$b.literal.js; \
		for src in $$f $$tmp/$$b.literal.js; do \
			out=$$($(GATECHECK) --launch "$$src" $$tmp/launch-out.$$(basename $$src) 2>&1) || { echo "$$out"; fail=1; }; \
		done; \
	done; \
	if [ $$fail -eq 0 ]; then \
		if command -v node >/dev/null 2>&1; then \
			node dylib/tests/library-filter/behavior.js $$tmp/library.*.out.js || fail=1; \
			node dylib/tests/launch-picker/behavior.js $$tmp/launch-out.*.js || fail=1; \
			$(GATECHECK) --overlay $(WEBPATCH_FIXTURES)/overlay.js $$tmp/overlay.js && node $$tmp/overlay.js || fail=1; \
		elif [ -n "$$CI" ]; then echo "FAIL: library filter and launch picker need node in CI"; fail=1; \
		else echo "==> library filter and launch picker: node not found, skipped"; fi; \
	fi; \
	rm -rf $$tmp; \
	$(MAKE) -s $(NATIVEPLATFORMCHECK) && $(NATIVEPLATFORMCHECK) || fail=1; \
	if [ $$fail -ne 0 ]; then exit 1; fi; \
	echo "==> gate table and $$n webpatch fixtures: anchors intact, drift refused"

LAUNCH_SHELL := $(OUT_DIR)/launch-shell

launch-shell:
	@if [ ! -f dylib/tests/launch-shell.c ]; then $(call SKIP,launch-shell,dylib/tests/launch-shell.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(LAUNCH_SHELL) dylib/tests/launch-shell.c && \
	$(LAUNCH_SHELL)

PLUGINLAUNCH_CHECK := $(OUT_DIR)/pluginlaunch-check

pluginlaunch-check:
	@if [ ! -f dylib/tests/pluginlaunch-check.c ]; then $(call SKIP,pluginlaunch-check,dylib/tests/pluginlaunch-check.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(PLUGINLAUNCH_CHECK) dylib/tests/pluginlaunch-check.c dylib/feats/conf.c dylib/util/file.c && \
	$(PLUGINLAUNCH_CHECK)

ACTIVATECHECK := $(OUT_DIR)/activatecheck

activatecheck:
	@if [ ! -f dylib/tests/activatecheck.c ]; then $(call SKIP,activatecheck,dylib/tests/activatecheck.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(ACTIVATECHECK) dylib/tests/activatecheck.c -framework AppKit -lobjc && \
	$(ACTIVATECHECK)

SPAWN_ENV := $(OUT_DIR)/spawn-env

spawn-env:
	@if [ ! -f dylib/tests/spawn-env.c ]; then $(call SKIP,spawn-env,dylib/tests/spawn-env.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(SPAWN_ENV) dylib/tests/spawn-env.c && \
	$(SPAWN_ENV)

ACCESS_CHECK := $(OUT_DIR)/access-check

access-check: $(DOBBY_LIBS)
	@if [ ! -f dylib/tests/access-check.c ]; then $(call SKIP,access-check,dylib/tests/access-check.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(ACCESS_CHECK) dylib/tests/access-check.c $(DOBBY_LIBS) $(FRAMEWORKS) -framework IOKit -lc++ && \
	$(ACCESS_CHECK)

SPAWN_LIVE := dylib/tests/spawn-live

spawn-live: $(TARGET)
	@if [ ! -d $(SPAWN_LIVE) ]; then $(call SKIP,spawn-live,$(SPAWN_LIVE)); exit 0; fi; \
	tmp=$$(mktemp -d); trap 'rm -rf $$tmp' EXIT; mkdir -p $$tmp/sub; \
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -O1 -Wall -Wextra \
	  -o $$tmp/child $(SPAWN_LIVE)/child.c || exit 1; \
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -std=c17 -O1 -Wall -Wextra \
	  -o $$tmp/steam_osx $(SPAWN_LIVE)/driver.c || exit 1; \
	cp $$tmp/steam_osx $$tmp/inert; cp $$tmp/child $$tmp/steam_osx_child; \
	cp $$tmp/child $$tmp/sub/steam_osx; \
	cp $$tmp/steam_osx "$$tmp/Steam Helper"; cp $$tmp/child "$$tmp/sub/Steam Helper"; \
	fail=0; \
	for spec in "inert:child:1" "steam_osx:child:0" \
	            "steam_osx:steam_osx_child:0" "steam_osx:sub/steam_osx:1" \
	            "steam_osx:sub/Steam Helper:1" "Steam Helper:child:0" \
	            "Steam Helper:sub/Steam Helper:1" "Steam Helper:child:1:--type=renderer"; do \
		drv=$${spec%%:*}; rest=$${spec#*:}; kid=$${rest%%:*}; rest=$${rest#*:}; \
		want=$${rest%%:*}; arg=$${rest#*:}; [ "$$arg" = "$$rest" ] && arg=""; \
		got=$$(DYLD_INSERT_LIBRARIES=$$PWD/$(TARGET) "$$tmp/$$drv" "$$tmp/$$kid" $$arg 2>/dev/null \
		       | grep -c "/notproton.dylib$$") || true; \
		if [ "$$got" != "$$want" ]; then \
			echo "$$drv $$arg -> $$kid: insert present $$got, wanted $$want"; fail=1; fi; \
	done; \
	printf 'int np_overlay;\n' | $(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) \
	  -dynamiclib -x c -o $$tmp/overlay.dylib - || exit 1; \
	out=$$(DYLD_INSERT_LIBRARIES=$$PWD/$(TARGET) SPAWN_INSERT="$$PWD/$(TARGET):$$tmp/overlay.dylib" \
	       "$$tmp/steam_osx" "$$tmp/child" 2>/dev/null); \
	np=$$(printf '%s\n' "$$out" | grep -c "/notproton.dylib$$"); \
	ov=$$(printf '%s\n' "$$out" | grep -c "/overlay.dylib$$"); \
	if [ "$$np:$$ov" != "0:1" ]; then \
		echo "steam_osx -> native game: insert present $$np, overlay present $$ov, wanted 0 and 1"; fail=1; fi; \
	out=$$(DYLD_INSERT_LIBRARIES=$$PWD/$(TARGET) SPAWN_INSERT="$$PWD/$(TARGET):$$tmp/overlay.dylib" \
	       STEAM_COMPAT_DATA_PATH=$$tmp "$$tmp/steam_osx" "$$tmp/child" 2>/dev/null); \
	ran=$$(printf '%s\n' "$$out" | grep -c "/child$$"); \
	np=$$(printf '%s\n' "$$out" | grep -c "/notproton.dylib$$"); \
	ov=$$(printf '%s\n' "$$out" | grep -c "/overlay.dylib$$"); \
	if [ "$$ran:$$np:$$ov" != "1:0:0" ]; then \
		echo "steam_osx -> compat launch: child ran $$ran, insert present $$np, overlay present $$ov, wanted 1, 0 and 0"; fail=1; fi; \
	if [ $$fail -ne 0 ]; then exit 1; fi; \
	echo "==> spawn live: the hook lands, steam_osx and Steam Helper keep the insert, native games keep the overlay"

APP_TESTS := app/Tests

app-tests:
	@if [ ! -d $(APP_TESTS) ]; then $(call SKIP,app-tests,$(APP_TESTS)); exit 0; fi; \
	cd app && swift test --manifest-cache none --no-parallel

PANEL_TESTS := dylib/tests/panel-behavior
PANEL_SCRIPTS := behavior switching launch-options shell migration localization fex prefix-row live defaults plugin-translations

panel-behavior:
	@if [ ! -d $(PANEL_TESTS) ]; then $(call SKIP,panel-behavior,$(PANEL_TESTS)); exit 0; fi; \
	if ! command -v node >/dev/null 2>&1; then \
		[ -z "$$CI" ] || { echo "FAIL: panel-behavior needs node in CI"; exit 1; }; \
		echo "==> panel-behavior: node not found, skipped"; exit 0; fi; \
	mkdir -p $(OUT_DIR)/panel-logs && \
	$(TEST_CC) -O1 -o $(OUT_DIR)/panel-emit \
	  $(PANEL_TESTS)/emit.c dylib/feats/conf.c dylib/feats/defaults.c dylib/util/file.c -framework CoreGraphics -framework CoreFoundation && \
	$(TEST_CC) -O1 -o $(OUT_DIR)/panel-probe $(PANEL_TESTS)/probe.c && \
	pids=""; for t in $(PANEL_SCRIPTS); do \
	  node $(PANEL_TESTS)/$$t.js $(OUT_DIR)/panel-emit $(CURDIR)/$(OUT_DIR)/panel-probe \
	    > $(OUT_DIR)/panel-logs/$$t.log 2>&1 & pids="$$pids $$t:$$!"; \
	done; \
	fail=0; for p in $$pids; do \
	  wait $${p#*:} || fail=1; cat $(OUT_DIR)/panel-logs/$${p%%:*}.log; \
	done; \
	[ $$fail -eq 0 ] && echo "==> panel behavior: renders as expected, no stale arguments"

CX_ROOT ?= /Applications/CrossOver Preview.app

ntdll-resolve:
	@if [ ! -f ntdll-patch/resolve.py ]; then \
		$(call SKIP,ntdll-resolve,ntdll-patch/resolve.py); exit 0; fi; \
	if ! python3 -c 'import capstone' >/dev/null 2>&1; then \
		echo "==> ntdll-resolve: capstone not found, skipped (pip3 install capstone)"; exit 0; fi; \
	if [ ! -d "$(CX_ROOT)" ]; then \
		echo "==> ntdll-resolve: $(CX_ROOT) not present, skipped (set CX_ROOT)"; exit 0; fi; \
	python3 ntdll-patch/resolve.py "$(CX_ROOT)"

$(ARM64_DYLIB): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -o $@ $^ $(DOBBY_LIBS) $(FRAMEWORKS) -lc++

$(X86_STUB): dylib/stub_x86_64.c
	@mkdir -p $(dir $@)
	$(CC) -arch x86_64 -mmacosx-version-min=$(MIN_VER) $(AVAIL) \
		-dynamiclib -install_name @rpath/notproton.dylib \
		-o $@ $<

$(TARGET): $(ARM64_DYLIB) $(X86_STUB)
	lipo -create $^ -output $@
	codesign -fs - $@
	@echo "==> Built: $@"

$(OUT_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(RUN_SCRIPT_H): dylib/feats/compat_run.sh dylib/embed_script.py
	@mkdir -p $(GENERATED_DIR)
	python3 dylib/embed_script.py $< $@ RUN_SCRIPT

# The tool reads plugins via compat_run.sh's reader.
$(NATIVE_RUN_SH): dylib/feats/native_run.sh dylib/feats/compat_run.sh
	@mkdir -p $(GENERATED_DIR)
	@awk 'FNR == NR { if (/^np_config="[$$][{]XDG_CONFIG_HOME-[}]"$$/) c = 1; if (c) config = config $$0 "\n"; \
		if (c && /^np_config="[$$]np_config\/notproton"$$/) { c = 0; ended = 1 } \
		if (/^np_conf_normalise\(\) \(/) r = 1; if (r) reader = reader $$0 "\n"; \
		if (r && /^np_home_path\(\) \{/) h = 1; if (h && /^}/) r = h = 0; \
		if (/^np_env_reserved\(\) \{/) u = 1; if (u) rules = rules $$0 "\n"; \
		if (u && /^np_feat_for_tool\(\) \{/) t = 1; if (t && /^}/) { u = t = 0; tooled = 1 } next } \
		/^# np-conf-reader$$/ { printf "%s%s", config, reader; done = 1; next } \
		/^# np-plugin-rules$$/ { printf "%s", rules; spliced = 1; next } { print } \
		END { if (!done || reader == "" || !ended || !spliced || !tooled) exit 1 }' dylib/feats/compat_run.sh dylib/feats/native_run.sh > $@.tmp
	@mv $@.tmp $@

$(NATIVE_RUN_H): $(NATIVE_RUN_SH) dylib/embed_script.py
	@mkdir -p $(GENERATED_DIR)
	python3 dylib/embed_script.py $< $@ NATIVE_RUN_SCRIPT

$(OUT_DIR)/dylib/feats/compat.o: $(RUN_SCRIPT_H) $(NATIVE_RUN_H)

SUPPORT_DIR        := $(HOME)/Library/Application Support/notproton
OVERLAY_SHIM_SRC   := overlay-shim/overlay_shim.m
OVERLAY_SHIM_ARM   := $(OUT_DIR)/overlay-shim.arm64.dylib
OVERLAY_SHIM_X86   := $(OUT_DIR)/overlay-shim.x86_64.dylib
OVERLAY_SHIM       := $(OUT_DIR)/overlay-shim.dylib
OVERLAY_SHIM_FLAGS := -mmacosx-version-min=$(MIN_VER) $(AVAIL) -dynamiclib -O2 -Wall -Wextra \
                      -install_name @rpath/overlay-shim.dylib \
                      -framework Metal -framework QuartzCore \
                      -framework CoreGraphics -framework CoreFoundation -framework Foundation
OVERLAY_SHIM_TESTS := overlay-shim/tests
OVERLAY_SHIM_TEST_FLAGS := -mmacosx-version-min=$(MIN_VER) -O2 -Wall -Wextra \
                      -framework Metal -framework Foundation -framework QuartzCore -framework CoreGraphics

overlay-shim: $(OVERLAY_SHIM)

$(OVERLAY_SHIM): $(OVERLAY_SHIM_SRC)
	@mkdir -p $(OUT_DIR)
	$(CC) -arch arm64 $(OVERLAY_SHIM_FLAGS) -o $(OVERLAY_SHIM_ARM) $<
	$(CC) -arch x86_64 $(OVERLAY_SHIM_FLAGS) -o $(OVERLAY_SHIM_X86) $<
	lipo -create $(OVERLAY_SHIM_ARM) $(OVERLAY_SHIM_X86) -output $@
	codesign -fs - $@
	@lipo -info $@

define install_atomically
	@mkdir -p "$$(dirname "$(2)")"
	cp -f "$(1)" "$(2).new"
	mv -f "$(2).new" "$(2)"
endef

overlay-shim-install: $(OVERLAY_SHIM)
	$(call install_atomically,$(OVERLAY_SHIM),$(SUPPORT_DIR)/overlay-shim.dylib)
	@echo "==> Installed: $(SUPPORT_DIR)/overlay-shim.dylib"

PLUGIN_HOST_SRC   := plugin-host/plugin_host.c
PLUGIN_HOST_HDR   := plugin-host/notproton_plugin.h
PLUGIN_HOST_ARM   := $(OUT_DIR)/plugin-host.arm64.dylib
PLUGIN_HOST_X86   := $(OUT_DIR)/plugin-host.x86_64.dylib
PLUGIN_HOST       := $(OUT_DIR)/plugin-host.dylib
UNIX_LIB_FLAGS    := -mmacosx-version-min=$(MIN_VER) $(AVAIL) -std=c17 -dynamiclib -O2 -Wall -Wextra
PLUGIN_HOST_FLAGS := $(UNIX_LIB_FLAGS) -install_name @rpath/plugin-host.dylib
PLUGIN_HOST_TESTS := $(OUT_DIR)/plugin-host-tests

plugin-host: $(PLUGIN_HOST)

$(PLUGIN_HOST): $(PLUGIN_HOST_SRC) $(PLUGIN_HOST_HDR)
	@mkdir -p $(OUT_DIR)
	$(CC) -arch arm64 $(PLUGIN_HOST_FLAGS) -o $(PLUGIN_HOST_ARM) $<
	$(CC) -arch x86_64 $(PLUGIN_HOST_FLAGS) -o $(PLUGIN_HOST_X86) $<
	lipo -create $(PLUGIN_HOST_ARM) $(PLUGIN_HOST_X86) -output $@
	codesign -fs - $@
	@lipo -info $@

NPLOAD := $(OUT_DIR)/npload.so

npload: $(NPLOAD)

$(NPLOAD): plugin-host/npload.c
	@mkdir -p $(OUT_DIR)
	$(CC) -arch arm64 $(UNIX_LIB_FLAGS) -install_name @rpath/npload.so -o $(OUT_DIR)/npload.arm64.so $<
	$(CC) -arch x86_64 $(UNIX_LIB_FLAGS) -install_name @rpath/npload.so -o $(OUT_DIR)/npload.x86_64.so $<
	lipo -create $(OUT_DIR)/npload.arm64.so $(OUT_DIR)/npload.x86_64.so -output $@
	codesign -fs - $@

plugin-host-install: $(PLUGIN_HOST)
	$(call install_atomically,$(PLUGIN_HOST),$(SUPPORT_DIR)/plugin-host.dylib)
	@echo "==> Installed: $(SUPPORT_DIR)/plugin-host.dylib"

PATCHCHECK := $(OUT_DIR)/patchcheck

patchcheck: $(PATCHCHECK)

$(PATCHCHECK): plugin-host/patchcheck.c $(PLUGIN_HOST_SRC) $(PLUGIN_HOST_HDR) dylib/feats/conf.c dylib/feats/conf.h
	@mkdir -p $(OUT_DIR)
	$(CC) -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) $(AVAIL) -std=c17 -O2 -Wall -Wextra \
		-o $@ plugin-host/patchcheck.c dylib/feats/conf.c
	@echo "==> Built $@"

plugin-host-tests: $(PLUGIN_HOST) $(PATCHCHECK)
	@CC="$(CC)" MIN_VER=$(MIN_VER) sh plugin-host/tests/run.sh "$(PLUGIN_HOST_TESTS)" "$(CURDIR)/$(PLUGIN_HOST)" \
		"$(CURDIR)/$(PATCHCHECK)"

overlay-shim-tests: $(OVERLAY_SHIM)
	@if [ ! -d $(OVERLAY_SHIM_TESTS) ]; then \
		$(call SKIP,overlay-shim-tests,$(OVERLAY_SHIM_TESTS)); exit 0; fi; \
	mkdir -p $(OUT_DIR); \
	fail=0; ran=0; skipped=0; \
	for t in device bridge delivery ownership input hookrace; do \
		for a in arm64 x86_64; do \
			$(CC) -arch $$a $(OVERLAY_SHIM_TEST_FLAGS) -o $(OUT_DIR)/$$t.$$a \
				$(OVERLAY_SHIM_TESTS)/$$t.m || exit 1; \
			out=$$(NOTPROTON_OVERLAY_SHIM=$(OVERLAY_SHIM) $(OUT_DIR)/$$t.$$a 2>&1); rc=$$?; \
			case "$$rc" in \
			0) ran=$$((ran+1)); echo "$$out" | sed "s/^/  $$t.$$a /" ;; \
			3|126) skipped=$$((skipped+1)); \
			   echo "  $$t.$$a skipped: $$(echo "$$out" | tail -1)" ;; \
			*) echo "  $$t.$$a exited $$rc:"; echo "$$out" | sed "s/^/    /"; fail=1 ;; \
			esac; \
		done; \
	done; \
	if [ $$fail -ne 0 ]; then exit 1; fi; \
	if [ $$ran -eq 0 ]; then \
		echo "overlay shim tests: all $$skipped skipped, so nothing was checked"; exit 1; fi; \
	echo "==> overlay shim tests: $$ran passed, $$skipped skipped"

overlay-shim-bench:
	@if [ ! -f $(OVERLAY_SHIM_TESTS)/passbench.m ]; then \
		$(call SKIP,overlay-shim-bench,$(OVERLAY_SHIM_TESTS)/passbench.m); exit 0; fi; \
	mkdir -p $(OUT_DIR); \
	for a in arm64 x86_64; do \
		$(CC) -arch $$a $(OVERLAY_SHIM_TEST_FLAGS) -o $(OUT_DIR)/passbench.$$a \
			$(OVERLAY_SHIM_TESTS)/passbench.m || exit 1; \
		printf '  %-8s ' "$$a"; $(OUT_DIR)/passbench.$$a || exit 1; \
	done

ICONMAKER := $(OUT_DIR)/iconmaker

iconmaker: $(ICONMAKER)

$(ICONMAKER): helpers/iconmaker.swift helpers/iconmaker.h dylib/util/peicon.c dylib/util/peicon.h dylib/util/pe.c dylib/util/pe.h helpers/shortcuts.h helpers/shortcuts.c
	@mkdir -p $(OUT_DIR)
	$(CC) -c -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) $(AVAIL) -std=c17 -O2 \
		-Wall -Wextra -o $(OUT_DIR)/peicon-host.o dylib/util/peicon.c
	$(CC) -c -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) $(AVAIL) -std=c17 -O2 \
		-Wall -Wextra -o $(OUT_DIR)/pe-host.o dylib/util/pe.c
	$(CC) -c -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) $(AVAIL) -std=c17 -O2 \
		-Wall -Wextra -o $(OUT_DIR)/shortcuts-host.o helpers/shortcuts.c
	swiftc -O -target $(ARCH)-apple-macos$(MIN_VER) \
		-framework AppKit -import-objc-header helpers/iconmaker.h \
		-o $@ helpers/iconmaker.swift $(OUT_DIR)/peicon-host.o $(OUT_DIR)/pe-host.o $(OUT_DIR)/shortcuts-host.o
	@echo "==> Built $@"

APPINFO := $(OUT_DIR)/appinfo

appinfo: $(APPINFO)

$(APPINFO): helpers/appinfo.swift
	@mkdir -p $(OUT_DIR)
	swiftc -O -target $(ARCH)-apple-macos$(MIN_VER) -o $@ $<
	@echo "==> Built $@"

OWNLAUNCH := $(OUT_DIR)/ownlaunch

ownlaunch: $(OWNLAUNCH)

# Hardened so the Steam Overlay and plugins don't load into ownlaunch before the game.
$(OWNLAUNCH): helpers/ownlaunch.c
	@mkdir -p $(OUT_DIR)
	$(CC) -O2 -arch $(ARCH) -mmacosx-version-min=$(MIN_VER) -Wall -Wextra -o $@ $<
	codesign -f -s - --options runtime $@
	@echo "==> Built $@"

OWNLAUNCH_CHECK := $(OUT_DIR)/ownlaunch-check

ownlaunch-check: $(OWNLAUNCH)
	@if [ ! -f dylib/tests/ownlaunch-check.c ]; then $(call SKIP,ownlaunch-check,dylib/tests/ownlaunch-check.c); exit 0; fi; \
	mkdir -p $(OUT_DIR) && \
	$(TEST_CC) -O1 -o $(OWNLAUNCH_CHECK) dylib/tests/ownlaunch-check.c && \
	cp -f $(OWNLAUNCH_CHECK) $(OWNLAUNCH_CHECK)-hardened && \
	codesign -f -s - --options runtime $(OWNLAUNCH_CHECK)-hardened 2>/dev/null && \
	$(TEST_CC) -O1 -dynamiclib -DOWNLAUNCH_INSERT -o $(OUT_DIR)/ownlaunch-insert.dylib dylib/tests/ownlaunch-check.c && \
	$(OWNLAUNCH_CHECK) $(OWNLAUNCH) $(OUT_DIR)/ownlaunch-insert.dylib

helpers-install: $(ICONMAKER) $(APPINFO) $(OWNLAUNCH)
	$(call install_atomically,$(ICONMAKER),$(SUPPORT_DIR)/iconmaker)
	$(call install_atomically,$(APPINFO),$(SUPPORT_DIR)/appinfo)
	$(call install_atomically,$(OWNLAUNCH),$(SUPPORT_DIR)/ownlaunch)
	@echo "==> Installed: $(SUPPORT_DIR)/{iconmaker,appinfo,ownlaunch}"

dobby:
	@mkdir -p $(DOBBY_DIR)
	cd $(DOBBY_DIR) && cmake "$(CURDIR)/vendor/dobby" \
		-DCMAKE_OSX_ARCHITECTURES=arm64 \
		-DCMAKE_OSX_DEPLOYMENT_TARGET=$(MIN_VER) \
		-DDOBBY_DEBUG=OFF \
		-DDOBBY_GENERATE_SHARED=OFF \
		-G "Unix Makefiles"
	$(MAKE) -C $(DOBBY_DIR) -j$(shell sysctl -n hw.ncpu)

STEAM_APP    ?= $$(p=$$(defaults read com.notproton.NotProton steamAppPath 2>/dev/null); printf '%s' "$${p:-/Applications/Steam.app}")
DEPLOY_DST    = $(STEAM_APP)/Contents/MacOS/notproton.dylib
INSTALL_DST  := $(SUPPORT_DIR)/notproton.dylib

dylib-install: $(TARGET)
	$(call install_atomically,$(TARGET),$(INSTALL_DST))
	@echo "==> Installed: $(INSTALL_DST)"

sigdb-install:
	@mkdir -p "$(SUPPORT_DIR)/signatures/macos.arm64"
	cp -f signatures/macos.arm64/*.json "$(SUPPORT_DIR)/signatures/macos.arm64/"
	@echo "==> Installed: $(SUPPORT_DIR)/signatures/macos.arm64"

LAUNCHABLE_BUNDLES := $(HOME)/Desktop/NotProton.app /Applications/NotProton.app

FONT_FILES := --include='*/' --include='*.ttf' --include='*.ttc' --exclude='*'

fonts-install:
	@if [ ! -d build/fonts ]; then echo "build/fonts is missing, run: $(MAKE) fonts" >&2; exit 1; fi
	@mkdir -p "$(SUPPORT_DIR)/fonts"
	@rsync -a --delete $(FONT_FILES) build/fonts/ "$(SUPPORT_DIR)/fonts/"
	@echo "==> Installed: $(SUPPORT_DIR)/fonts"

deploy: game-space-install $(TARGET) dylib-install sigdb-install fonts-install helpers-install prefix-command-install
	@if [ ! -d "$(STEAM_APP)" ]; then \
		echo "==> deploy: $(STEAM_APP) not found"; exit 1; fi
	$(call install_atomically,$(TARGET),$(DEPLOY_DST))
	@echo "==> Deployed: $(DEPLOY_DST) (restart Steam to load)"
	@for b in $(LAUNCHABLE_BUNDLES); do \
		p=$$(find "$$b" -name notproton.dylib -type f 2>/dev/null | head -1); \
		[ -n "$$p" ] || continue; \
		cmp -s "$$p" "$(DEPLOY_DST)" && continue; \
		echo "==> warning: $$b carries a different notproton.dylib"; \
		echo "==> warning: launching it reverts this deploy, so rebuild it with 'make app'"; \
	done

GAME_SPACE := $(OUT_DIR)/game-space.dylib
GAME_WATCH := $(OUT_DIR)/game-watch
GAME_DISPLAY := $(OUT_DIR)/display.exe
GAME_SOURCES := game-space/driver.c game-space/window.m game-space/camera.m game-space/session.m
GAME_FLAGS := -mmacosx-version-min=$(MIN_VER) $(AVAIL) -fobjc-arc -Wall -Wextra -O2
WINDOWS_CC ?= x86_64-w64-mingw32-gcc

.PHONY: game-space game-space-tests game-space-gui-tests game-space-install
game-space: $(GAME_SPACE) $(GAME_WATCH) $(GAME_DISPLAY)

$(GAME_SPACE): $(GAME_SOURCES) game-space/camera.h game-space/banner.h game-space/session.h game-space/swizzle.h
	@mkdir -p $(@D)
	$(CC) -arch arm64 -arch x86_64 $(GAME_FLAGS) -dynamiclib -fvisibility=hidden \
		-install_name @rpath/game-space.dylib -framework AppKit -framework QuartzCore $(GAME_SOURCES) -o $@
	codesign -fs - $@

$(GAME_WATCH): game-space/session.m game-space/resolution.c game-space/modes.h
	@mkdir -p $(@D)
	$(CC) -arch $(ARCH) $(GAME_FLAGS) -DNP_GAME_WATCH -framework CoreGraphics -framework CoreFoundation \
		game-space/session.m game-space/resolution.c -o $@
	codesign -fs - --options runtime $@

$(GAME_DISPLAY): game-space/display.c game-space/display-fit.h game-space/banner.h
	@mkdir -p $(@D)
	$(WINDOWS_CC) -std=c17 -Os -s -Wall -Wextra -Wl,--subsystem,windows $< -o $@ -luser32 -ladvapi32

$(OUT_DIR)/window-test.exe: game-space/tests/window.c
	@mkdir -p $(@D)
	$(WINDOWS_CC) -std=c17 -Os -s -Wall -Wextra $< -o $@ -luser32 -lgdi32

$(OUT_DIR)/d3d-test.exe: game-space/tests/d3d.c
	@mkdir -p $(@D)
	$(WINDOWS_CC) -std=c17 -Os -s -Wall -Wextra $< -o $@ -ld3d11 -ldxgi -luser32 -lgdi32

$(OUT_DIR)/display-switch.exe: game-space/tests/display-switch.c game-space/display-fit.h
	@mkdir -p $(@D)
	$(WINDOWS_CC) -std=c17 -Os -s -Wall -Wextra $< -o $@ -luser32 -ladvapi32

game-space-tests: $(GAME_SPACE) $(GAME_WATCH)
	$(TEST_CC) -Werror game-space/tests/display.c -o $(OUT_DIR)/display-test
	$(OUT_DIR)/display-test
	python3 game-space/tests/session.py $(GAME_WATCH)
	python3 game-space/tests/modes.py $(GAME_WATCH)
	sh game-space/tests/window-app.sh

game-space-gui-tests: game-space-tests
	sh game-space/tests/session-app.sh $(GAME_WATCH)

.PHONY: game-session game-session-tests game-session-gui-tests game-session-install
game-session: game-space
game-session-tests: game-space-tests
game-session-gui-tests: game-space-gui-tests
game-session-install: game-space-install

game-space-install: game-space
	$(call install_atomically,$(GAME_SPACE),$(SUPPORT_DIR)/bridge/game-space.dylib)
	$(call install_atomically,$(GAME_WATCH),$(SUPPORT_DIR)/bridge/game-watch)
	$(call install_atomically,$(GAME_DISPLAY),$(SUPPORT_DIR)/bridge/display.exe)

WINE_BUILD := scratch/wine-build-dual

WINE_BUILD_ARM64 := scratch/wine-build-arm64

BRIDGE_FILES := \
	$(WINE_BUILD)/programs/steam.exe/x86_64-windows/steam.exe:steam.exe \
	$(WINE_BUILD)/dlls/lsteamclient/x86_64-windows/lsteamclient.dll:x86_64-windows-lsteamclient.dll \
	$(WINE_BUILD)/dlls/lsteamclient/lsteamclient.so:x86_64-unix-lsteamclient.so \
	$(WINE_BUILD_ARM64)/dlls/lsteamclient/lsteamclient.so:aarch64-unix-lsteamclient.so \
	$(WINE_BUILD)/dlls/lsteamclient/i386-windows/lsteamclient.dll:i386-windows-lsteamclient.dll \
	$(NPLOAD):npload.so \
	$(GAME_SPACE):game-space.dylib \
	$(GAME_WATCH):game-watch \
	$(GAME_DISPLAY):display.exe

bridge:
	bridge/setup-wine-tree.sh
	WINE_BUILD="$(CURDIR)/$(WINE_BUILD_ARM64)" HOST=aarch64-apple-darwin \
		HOST_CC="clang -arch arm64" HOST_CXX="clang++ -arch arm64" bridge/setup-wine-tree.sh
	lsteamclient/build.sh
	UNIX_ARCH=arm64 WINE_BUILD="$(CURDIR)/$(WINE_BUILD_ARM64)" lsteamclient/build.sh --unix
	steam-shim/build.sh
	@echo "==> Built the bridge, now run: $(MAKE) app-payload"

fonts:
	fonts/build.sh

app-payload: game-space $(TARGET) $(OVERLAY_SHIM) $(PLUGIN_HOST) $(NPLOAD) $(ICONMAKER) $(APPINFO) $(OWNLAUNCH)
	@mkdir -p "$(APP_PAYLOAD)/signatures/macos.arm64"
	@mkdir -p "$(APP_PAYLOAD)/bridge"
	cp -f $(TARGET) "$(APP_PAYLOAD)/notproton.dylib"
	cp -f $(OVERLAY_SHIM) "$(APP_PAYLOAD)/overlay-shim.dylib"
	cp -f $(PLUGIN_HOST) "$(APP_PAYLOAD)/plugin-host.dylib"
	cp -f $(ICONMAKER) "$(APP_PAYLOAD)/iconmaker"
	cp -f $(APPINFO) "$(APP_PAYLOAD)/appinfo"
	cp -f $(OWNLAUNCH) "$(APP_PAYLOAD)/ownlaunch"
	cp -f dylib/feats/compat_run.sh "$(APP_PAYLOAD)/run"
	cp -f signatures/macos.arm64/*.json "$(APP_PAYLOAD)/signatures/macos.arm64/"
	@set -e; for spec in $(BRIDGE_FILES); do \
		src="$${spec%%:*}"; dst="$(APP_PAYLOAD)/bridge/$${spec##*:}"; \
		if [ -f "$$src" ]; then cp -f "$$src" "$$dst"; \
		elif [ -f "$$dst" ]; then echo "==> keeping staged $${spec##*:}"; \
		else echo "$$src is missing and nothing is staged at $$dst, run: $(MAKE) bridge" >&2; exit 1; fi; \
	done
	@if [ ! -d build/fonts ]; then echo "build/fonts is missing, run: $(MAKE) fonts" >&2; exit 1; fi
	@mkdir -p "$(APP_PAYLOAD)/fonts"
	@rsync -a --delete build/fonts/ "$(APP_PAYLOAD)/fonts/"
	@stamp="$$(git log -1 --format=%ct 2>/dev/null)"; \
	if [ -z "$$stamp" ]; then echo "build-time needs a git checkout" >&2; exit 1; fi; \
	echo "$$stamp" > "$(APP_PAYLOAD)/build-time"
	@echo "==> Staged app payload in $(APP_PAYLOAD)"

APP_BUNDLE  := $(OUT_DIR)/NotProton.app
APP_BUNDLE_PAYLOAD := $(APP_BUNDLE)/Contents/Resources/NotProtonApp_NotProtonApp.bundle/Contents/Resources/payload
APP_ZIP     := $(OUT_DIR)/NotProton.zip
APP_VERSION := $(shell sed -n 's/^\#define NOTPROTON_VERSION "\(.*\)"/\1/p' dylib/version.h)

APP_SIGN_ID ?= -

.PHONY: prefix-command-install
# Records an app bundle that is already built. Building it here would make every deploy
# build the whole app.
prefix-command-install:
	@if [ ! -x "$(APP_BUNDLE)/Contents/MacOS/NotProtonApp" ]; then \
		echo "==> no $(APP_BUNDLE) yet, run make app for rebuilds from Steam"; exit 0; fi; \
	mkdir -p "$(SUPPORT_DIR)" && \
	printf '%s' "$(CURDIR)/$(APP_BUNDLE)/Contents/MacOS/NotProtonApp" > "$(SUPPORT_DIR)/app-executable.new" && \
	mv -f "$(SUPPORT_DIR)/app-executable.new" "$(SUPPORT_DIR)/app-executable"

ICONGEN  := $(OUT_DIR)/icongen
ICON_DOC := $(OUT_DIR)/NotProton.icon
ICON_DIR := $(OUT_DIR)/icon
ICON_CAR := $(ICON_DIR)/Assets.car

icon: $(ICON_CAR)

$(ICONGEN): helpers/icon.swift
	@mkdir -p $(OUT_DIR)
	swiftc -O -o $@ $<
	@echo "==> Built $@"

$(ICON_CAR): $(ICONGEN)
	rm -rf "$(ICON_DOC)" "$(ICON_DIR)"
	$(ICONGEN) "$(ICON_DOC)"
	@mkdir -p "$(ICON_DIR)"
	xcrun actool "$(ICON_DOC)" --compile "$(ICON_DIR)" --platform macosx \
		--minimum-deployment-target 15.0 --app-icon NotProton \
		--output-partial-info-plist "$(ICON_DIR)/partial.plist" >/dev/null
	@echo "==> Built $@"

app: app-payload $(ICON_CAR)
	swift build --package-path app -c release
	rm -rf "$(APP_BUNDLE)"
	@mkdir -p "$(APP_BUNDLE)/Contents/MacOS" "$(APP_BUNDLE)/Contents/Resources"
	cp app/Info.plist "$(APP_BUNDLE)/Contents/Info.plist"
	/usr/libexec/PlistBuddy -c \
		"Set :CFBundleShortVersionString $(APP_VERSION)" -c \
		"Set :CFBundleVersion $(APP_VERSION)" \
		"$(APP_BUNDLE)/Contents/Info.plist"
	cp "$$(swift build --package-path app -c release --show-bin-path)/NotProtonApp" \
		"$(APP_BUNDLE)/Contents/MacOS/NotProtonApp"
	@mkdir -p "$(APP_BUNDLE)/Contents/Frameworks"
	ditto "$$(swift build --package-path app -c release --show-bin-path)/Sparkle.framework" \
		"$(APP_BUNDLE)/Contents/Frameworks/Sparkle.framework"
	install_name_tool -add_rpath @executable_path/../Frameworks \
		"$(APP_BUNDLE)/Contents/MacOS/NotProtonApp"
	xcrun vtool -set-build-version macos $(MIN_VER) "$$(xcrun --sdk macosx --show-sdk-version)" \
		-replace -output "$(APP_BUNDLE)/Contents/MacOS/NotProtonApp" \
		"$(APP_BUNDLE)/Contents/MacOS/NotProtonApp"
	cp -R "$$(swift build --package-path app -c release --show-bin-path)/NotProtonApp_NotProtonApp.bundle" \
		"$(APP_BUNDLE)/Contents/Resources/"
	cp -R "$(APP_BUNDLE)/Contents/Resources/NotProtonApp_NotProtonApp.bundle/Contents/Resources/"*.lproj \
		"$(APP_BUNDLE)/Contents/Resources/"
	cp "$(ICON_DIR)/Assets.car" "$(ICON_DIR)/NotProton.icns" \
		"$(APP_BUNDLE)/Contents/Resources/"
	@missing=$$(cd "$(APP_PAYLOAD)" && find . -type f ! -name '.DS_Store' | sed 's|^\./||' \
		| while read -r rel; do \
			[ -s "$(CURDIR)/$(APP_BUNDLE_PAYLOAD)/$$rel" ] || echo "$$rel"; \
		done); \
	if [ -n "$$missing" ]; then \
		echo "==> the bundle is missing staged payload, so the app would ship without it:" >&2; \
		echo "$$missing" | sed 's/^/        /' >&2; \
		echo "==> rm -rf app/.build/out and build again" >&2; \
		exit 1; \
	fi
	@echo "==> Payload complete in the bundle"
	codesign -f -s "$(APP_SIGN_ID)" "$(APP_BUNDLE)"
	codesign --verify --strict "$(APP_BUNDLE)"
	@echo "==> Built $(APP_BUNDLE) ($(APP_VERSION))"

app-zip: app
	rm -f "$(APP_ZIP)"
	ditto -c -k --keepParent "$(APP_BUNDLE)" "$(APP_ZIP)"
	@echo "==> Wrote $(APP_ZIP)"

clean:
	rm -rf $(OUT_DIR)

rebuild: clean all

-include $(DEPS)

FORCE:
