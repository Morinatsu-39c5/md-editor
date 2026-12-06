# MD Editor — Markdown reader/editor for macOS, iPadOS and Windows.
#
#   make          build build/MDEditor.app
#   make run      build and launch
#   make test     run the Markdown renderer unit tests (ASan + UBSan)
#   make cli      build build/mdrender (Markdown → HTML on the command line)
#   make icon     regenerate mac/resources/AppIcon.icns from the SVG design (needs rsvg-convert)
#   make install  copy the app to /Applications
#   make profile  renew the provisioning profile Handoff needs (free teams: every 7 days) and re-sign
#   make ipad     build the iPad simulator app (requires XcodeGen)
#   make ipad-test run the iPad editing tests on the Mac

APP      := build/MDEditor.app
BIN      := $(APP)/Contents/MacOS/MDEditor
CC       := clang
ARCH     ?= $(shell uname -m)
CFLAGS   := -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Ishared/src -arch $(ARCH) -mmacosx-version-min=12.0
LDFLAGS  := -arch $(ARCH) -mmacosx-version-min=12.0 \
            -framework Cocoa -framework WebKit -framework UniformTypeIdentifiers -framework CoreServices

SHARED   := shared/src
CORE     := $(SHARED)/buf.c $(SHARED)/markdown.c $(SHARED)/texmath.c
APP_SRC  := $(CORE) $(SHARED)/highlight.c $(SHARED)/i18n.c $(SHARED)/page_zoom.c mac/app.c
HEADERS  := $(wildcard $(SHARED)/*.h)
RES_DIR  := shared/resources
RES      := $(RES_DIR)/preview.css $(RES_DIR)/preview.js $(wildcard $(RES_DIR)/sample*.md)
MAC_RES  := mac/resources
LOCALES  := $(wildcard $(RES_DIR)/locales/*.lproj/*.strings)
WIN_UI   := win/main.c win/editor.c win/files.c win/find.c

# Handoff only works between apps signed by the same team (the iPad app uses RP988NK65J)
SIGN_ID    ?= Apple Development: aloxhydrogen@icloud.com (K7S738U5U9)
APP_ID     := RP988NK65J.local.mdeditor.app
ENTITLEMENTS := $(MAC_RES)/MDEditor.entitlements
TEST_PORT  ?= 8719
LSREGISTER := /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister

.PHONY: all run test cli selftest icon install clean profile

all: $(BIN)

$(BIN): $(APP_SRC) $(HEADERS) $(RES) $(LOCALES) $(MAC_RES)/Info.plist $(ENTITLEMENTS) $(wildcard $(MAC_RES)/AppIcon.icns)
	@mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Resources"
	$(CC) $(CFLAGS) -o "$@" $(APP_SRC) $(LDFLAGS)
	cp $(MAC_RES)/Info.plist "$(APP)/Contents/Info.plist"
	cp $(RES) "$(APP)/Contents/Resources/"
	cp -R $(RES_DIR)/locales/. "$(APP)/Contents/Resources/"
	@if [ -f $(MAC_RES)/AppIcon.icns ]; then cp $(MAC_RES)/AppIcon.icns "$(APP)/Contents/Resources/"; fi
	@# Handoff needs the team entitlement, which needs the certificate and an embedded
	@# provisioning profile; never sign with the entitlements without the profile (the app would not launch)
	@rm -f "$(APP)/Contents/embedded.provisionprofile"; \
	if security find-identity -v -p codesigning 2>/dev/null | grep -qF "$(SIGN_ID)"; then \
	  prof=$$(mac/tools/find_profile.sh "$(APP_ID)"); \
	  if [ -n "$$prof" ]; then \
	    cp "$$prof" "$(APP)/Contents/embedded.provisionprofile"; \
	    codesign --force --sign "$(SIGN_ID)" --entitlements $(ENTITLEMENTS) "$(APP)"; \
	  else \
	    echo "note: no valid provisioning profile for $(APP_ID), Handoff will not work (run: make profile)"; \
	    codesign --force --sign "$(SIGN_ID)" "$(APP)"; \
	  fi; \
	else \
	  echo "note: \"$(SIGN_ID)\" not found, signing ad hoc (Handoff will not work)"; \
	  codesign --force --sign - "$(APP)" 2>/dev/null || true; \
	fi
	@echo "Built $(APP)"

run: all
	open "$(APP)"

# A free team's provisioning profile lasts 7 days. This has Xcode generate a new
# one for local.mdeditor.app (a tiny helper project, needs xcodegen and the Apple
# ID signed in to Xcode), then re-signs the app with it.
profile:
	cd mac/tools/profile-helper && xcodegen generate --quiet
	xcodebuild -project mac/tools/profile-helper/ProfileHelper.xcodeproj -scheme ProfileHelper \
	  -destination 'platform=macOS,arch=arm64' -derivedDataPath build/profile-helper -allowProvisioningUpdates -quiet build
	@mac/tools/find_profile.sh "$(APP_ID)" || { echo "no valid profile for $(APP_ID) was generated"; exit 1; }
	rm -f "$(BIN)"
	$(MAKE) all

build/test_md: $(CORE) shared/tests/test_md.c $(HEADERS)
	@mkdir -p build
	$(CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -o $@ $(CORE) shared/tests/test_md.c

build/test_i18n: $(SHARED)/i18n.c shared/tests/test_i18n.c $(SHARED)/i18n.h
	@mkdir -p build
	$(CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -o $@ $(SHARED)/i18n.c shared/tests/test_i18n.c

test: build/test_md build/test_i18n
	./build/test_md
	./build/test_i18n $(WIN_UI)

cli: build/mdrender

build/mdrender: $(CORE) shared/tools/mdrender.c $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(CORE) shared/tools/mdrender.c

# Drives the real UI (opens the sample, edits, exports, snapshots) and reports.
selftest: all
	@mkdir -p build/selftest/MDEditor.app/Contents/MacOS
	cp -R "$(APP)/Contents/Resources" "$(APP)/Contents/Info.plist" build/selftest/MDEditor.app/Contents/
	plutil -replace CFBundleIdentifier -string local.mdeditor.selftest build/selftest/MDEditor.app/Contents/Info.plist
	@# the test copy must never become the handler for Markdown files
	plutil -remove CFBundleDocumentTypes build/selftest/MDEditor.app/Contents/Info.plist
	plutil -replace CFBundleName -string "MD Editor 测试版" build/selftest/MDEditor.app/Contents/Info.plist
	@$(LSREGISTER) -u build/selftest/MDEditor.app 2>/dev/null || true
	$(CC) $(CFLAGS) -DMD_SELFTEST -o build/selftest/MDEditor.app/Contents/MacOS/MDEditor $(APP_SRC) $(LDFLAGS)
	cp $(RES_DIR)/sample.md build/selftest/sample.md
	@# a local web server for the 打开网址 tests
	@mkdir -p build/selftest/web/docs
	@printf '# Remote\n\n![pic](img.png)\n\n[other](other.md)\n' > build/selftest/web/docs/remote.md
	@printf '# Other\n' > build/selftest/web/docs/other.md
	@cp $(RES_DIR)/icon/AppIcon-1024.png build/selftest/web/docs/img.png
	@for i in $$(seq 1 300); do printf '第 %d 段\n\n' $$i; done > build/selftest/web/docs/long.md
	@python3 -m http.server $(TEST_PORT) --bind 127.0.0.1 --directory build/selftest/web >/dev/null 2>&1 & echo $$! > build/selftest/http.pid; sleep 1
	MD_SELFTEST_DIR="$(CURDIR)/build/selftest" MD_SELFTEST_DOC="$(CURDIR)/build/selftest/sample.md" \
	  MD_SELFTEST_HTTP="http://127.0.0.1:$(TEST_PORT)" \
	  build/selftest/MDEditor.app/Contents/MacOS/MDEditor; status=$$?; kill $$(cat build/selftest/http.pid) 2>/dev/null; \
	  $(LSREGISTER) -u build/selftest/MDEditor.app 2>/dev/null; exit $$status
	@cat build/selftest/report.txt
	@grep -q "SELFTEST OK" build/selftest/report.txt

icon:
	./mac/tools/make_icon.sh

install: all
	rm -rf /Applications/MDEditor.app
	cp -R "$(APP)" /Applications/

clean:
	rm -rf build

IOS_PROJECT := ipad/MDEditor.xcodeproj
IOS_SIM     ?= iPad Pro 11-inch (M5)
IOS_APP     := build/ios/Build/Products/Debug-iphonesimulator/MDEditor.app
IOS_SRC     := $(wildcard ipad/MDEditor/*.swift ipad/MDEditor/*.h) $(shell find ipad/MDEditor/Assets.xcassets -type f)
IPAD_TEST_C := $(CORE) $(SHARED)/highlight.c $(SHARED)/i18n.c
IPAD_TEST_O := $(patsubst $(SHARED)/%.c,build/ipad-test/%.o,$(IPAD_TEST_C))
IPAD_TEST_SWIFT := $(addprefix ipad/MDEditor/,MarkdownEdits.swift Core.swift PencilRoll.swift HandoffPaths.swift RemoteLinks.swift) ipad/Tests/main.swift

.PHONY: ipad ipad-project ipad-run ipad-test ipad-icon renew renew-status

ipad-project: $(IOS_PROJECT)/project.pbxproj

$(IOS_PROJECT)/project.pbxproj: ipad/project.yml $(IOS_SRC) $(RES) $(LOCALES)
	cd ipad && xcodegen generate --quiet

ipad: ipad-project
	xcodebuild -quiet -project "$(IOS_PROJECT)" -scheme MDEditor -configuration Debug \
	  -destination 'generic/platform=iOS Simulator' -derivedDataPath build/ios ARCHS=$(ARCH) CODE_SIGNING_ALLOWED=NO build
	@echo "Built $(IOS_APP)"

ipad-run: ipad
	xcrun simctl boot "$(IOS_SIM)" 2>/dev/null || true
	open -a Simulator
	xcrun simctl bootstatus "$(IOS_SIM)" -b
	xcrun simctl install "$(IOS_SIM)" "$(IOS_APP)"
	xcrun simctl launch "$(IOS_SIM)" local.mdeditor.ipad

build/ipad-test/%.o: $(SHARED)/%.c $(HEADERS)
	@mkdir -p build/ipad-test
	$(CC) -std=gnu11 -O2 -I$(SHARED) -c $< -o $@

build/ipad-test/edit-tests: $(IPAD_TEST_SWIFT) ipad/MDEditor/Bridging.h $(IPAD_TEST_O) $(HEADERS)
	xcrun swiftc -O -module-cache-path build/ipad-test/module-cache \
	  -import-objc-header ipad/MDEditor/Bridging.h -Xcc -I$(SHARED) -o $@ $(IPAD_TEST_SWIFT) $(IPAD_TEST_O)

ipad-test: build/ipad-test/edit-tests
	./build/ipad-test/edit-tests $(IPAD_TEST_ARGS)

ipad-icon:
	./ipad/tools/make_icon.sh

renew:
	./ipad/tools/renew.sh

renew-status:
	./ipad/tools/renew.sh status
