# MD Editor — Markdown reader/editor for macOS, written in C.
#
#   make          build build/MDEditor.app
#   make run      build and launch
#   make test     run the Markdown renderer unit tests (ASan + UBSan)
#   make cli      build build/mdrender (Markdown → HTML on the command line)
#   make icon     regenerate resources/AppIcon.icns from the SVG design (needs rsvg-convert)
#   make install  copy the app to /Applications
#   make ipad     build the iPad app for the simulator (needs Xcode + xcodegen)
#   make ipad-run build, install and launch it in the iPad simulator
#   make ipad-test run the iPad editing-command tests on the Mac

APP      := build/MDEditor.app
BIN      := $(APP)/Contents/MacOS/MDEditor
CC       := clang
ARCH     ?= $(shell uname -m)
CFLAGS   := -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -arch $(ARCH) -mmacosx-version-min=12.0
LDFLAGS  := -arch $(ARCH) -mmacosx-version-min=12.0 \
            -framework Cocoa -framework WebKit -framework UniformTypeIdentifiers -framework CoreServices

CORE     := src/buf.c src/markdown.c src/texmath.c
APP_SRC  := $(CORE) src/highlight.c src/i18n.c src/app.c
HEADERS  := $(wildcard src/*.h)
RES      := resources/preview.css resources/preview.js resources/sample.md resources/sample.zh-Hant.md \
            resources/sample.ja.md resources/sample.en.md
LOCALES  := $(wildcard resources/locales/*.lproj/*.strings)

TEST_PORT  ?= 8719
LSREGISTER := /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister

.PHONY: all run test cli selftest icon install clean ipad ipad-project ipad-run ipad-test

all: $(BIN)

$(BIN): $(APP_SRC) $(HEADERS) $(RES) $(LOCALES) resources/Info.plist $(wildcard resources/AppIcon.icns)
	@mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Resources"
	$(CC) $(CFLAGS) -o "$@" $(APP_SRC) $(LDFLAGS)
	cp resources/Info.plist "$(APP)/Contents/Info.plist"
	cp $(RES) "$(APP)/Contents/Resources/"
	cp -R resources/locales/ "$(APP)/Contents/Resources/"
	@if [ -f resources/AppIcon.icns ]; then cp resources/AppIcon.icns "$(APP)/Contents/Resources/"; fi
	codesign --force --sign - "$(APP)" 2>/dev/null || true
	@echo "Built $(APP)"

run: all
	open "$(APP)"

build/test_md: $(CORE) tests/test_md.c $(HEADERS)
	@mkdir -p build
	$(CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -o $@ $(CORE) tests/test_md.c

build/test_i18n: src/i18n.c tests/test_i18n.c src/i18n.h src/app.c
	@mkdir -p build
	$(CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -o $@ src/i18n.c tests/test_i18n.c

test: build/test_md build/test_i18n
	./build/test_md
	./build/test_i18n

cli: build/mdrender

build/mdrender: $(CORE) tools/mdrender.c $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(CORE) tools/mdrender.c

# Drives the real UI (opens the sample, edits, exports, snapshots) and reports.
selftest: all
	@mkdir -p build/selftest/MDEditor.app/Contents/MacOS
	cp -R "$(APP)/Contents/Resources" "$(APP)/Contents/Info.plist" build/selftest/MDEditor.app/Contents/
	plutil -replace CFBundleIdentifier -string local.mdeditor.selftest build/selftest/MDEditor.app/Contents/Info.plist
	@# the test copy must never become the handler for Markdown files
	plutil -remove CFBundleDocumentTypes build/selftest/MDEditor.app/Contents/Info.plist
	@$(LSREGISTER) -u build/selftest/MDEditor.app 2>/dev/null || true
	$(CC) $(CFLAGS) -DMD_SELFTEST -o build/selftest/MDEditor.app/Contents/MacOS/MDEditor $(APP_SRC) $(LDFLAGS)
	cp resources/sample.md build/selftest/sample.md
	@# a local web server for the 打开网址 tests
	@mkdir -p build/selftest/web/docs
	@printf '# Remote\n\n![pic](img.png)\n\n[other](other.md)\n' > build/selftest/web/docs/remote.md
	@printf '# Other\n' > build/selftest/web/docs/other.md
	@cp resources/icon/AppIcon-1024.png build/selftest/web/docs/img.png
	@python3 -m http.server $(TEST_PORT) --bind 127.0.0.1 --directory build/selftest/web >/dev/null 2>&1 & echo $$! > build/selftest/http.pid; sleep 1
	MD_SELFTEST_DIR="$(CURDIR)/build/selftest" MD_SELFTEST_DOC="$(CURDIR)/build/selftest/sample.md" \
	  MD_SELFTEST_HTTP="http://127.0.0.1:$(TEST_PORT)" \
	  build/selftest/MDEditor.app/Contents/MacOS/MDEditor; status=$$?; kill $$(cat build/selftest/http.pid) 2>/dev/null; exit $$status
	@cat build/selftest/report.txt
	@grep -q "SELFTEST OK" build/selftest/report.txt

icon:
	./tools/make_icon.sh

install: all
	rm -rf /Applications/MDEditor.app
	cp -R "$(APP)" /Applications/

# ---- iPad (ios/) -------------------------------------------------------
IOS_SIM  ?= iPad Pro 13-inch (M4)
IOS_APP  := build/ios/Build/Products/Debug-iphonesimulator/MDEditor.app
IOS_SRC  := $(wildcard ios/MDEditor/*.swift ios/MDEditor/*.h)

ipad-project: ios/MDEditor.xcodeproj

ios/MDEditor.xcodeproj: ios/project.yml $(IOS_SRC)
	cd ios && xcodegen generate --quiet
	@touch $@

ipad: ios/MDEditor.xcodeproj
	xcodebuild -quiet -project ios/MDEditor.xcodeproj -scheme MDEditor -configuration Debug \
	  -destination 'generic/platform=iOS Simulator' -derivedDataPath build/ios ARCHS=$(ARCH) build
	@echo "Built $(IOS_APP)"

ipad-run: ipad
	xcrun simctl boot "$(IOS_SIM)" 2>/dev/null || true
	open -a Simulator
	xcrun simctl install "$(IOS_SIM)" "$(IOS_APP)"
	xcrun simctl launch "$(IOS_SIM)" local.mdeditor.ipad

# The editing commands are tested on the Mac, with the real C highlighter.
EDIT_TEST_C := $(CORE) src/highlight.c src/i18n.c
build/edit_tests: ios/MDEditor/MarkdownEdits.swift ios/MDEditor/Core.swift ios/Tests/main.swift ios/MDEditor/Bridging.h $(EDIT_TEST_C) $(HEADERS)
	@mkdir -p build/edit_tests.o
	$(foreach f,$(EDIT_TEST_C),$(CC) -std=gnu11 -O2 -Isrc -c $(f) -o build/edit_tests.o/$(notdir $(f:.c=.o)) &&) true
	swiftc -O -import-objc-header ios/MDEditor/Bridging.h -Xcc -Isrc -o $@ \
	  ios/MDEditor/MarkdownEdits.swift ios/MDEditor/Core.swift ios/Tests/main.swift build/edit_tests.o/*.o

ipad-test: build/edit_tests
	./build/edit_tests

clean:
	rm -rf build
