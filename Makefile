# Berry Burst Radio — builds the Mac app and the Windows exe on this Mac.
#   make mac       build/mac/BerryBurstRadio.app   (install: make install-mac -> /Applications/Berry Burst Radio.app)
#   make mac-zip   build/mac-zip/Berry Burst Radio for Mac.zip (portable: one app for Apple Silicon and Intel Macs)
#   make win       build/win/Berry Burst Radio.exe (cross-compiled with Homebrew mingw-w64; rules in win.mk)
#   make cli       build/cli/wdcli          (Mac command-line test of the whole core)
#   make dspdemo   build/dspdemo/dsp_demo   (renders every radio profile to WAV; rules in dsp.mk)
.PHONY: icons all mac win cli dspdemo clean install-mac mac-zip
all: mac cli

CORE_SRC := $(wildcard core/*.cpp)

# ---------------- Mac ----------------
MAC_CXX   := clang++
MAC_FLAGS := -std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -mmacosx-version-min=11.0 -Icore
MAC_FRAMEWORKS := -framework Cocoa -framework AudioToolbox -framework AudioUnit -framework CoreAudio \
                  -framework MediaPlayer -framework QuartzCore -framework UniformTypeIdentifiers -lcurl
MAC_SRC   := $(wildcard mac/*.mm) $(wildcard mac/*.cpp)
MAC_PLATFORM_SRC := mac/platform_mac.mm
MAC_CORE_OBJ := $(CORE_SRC:%.cpp=build/mac/obj/%.o)
MAC_APP_OBJ  := $(patsubst %.mm,build/mac/obj/%.o,$(patsubst %.cpp,build/mac/obj/%.o,$(MAC_SRC)))
MAC_APP   := build/mac/BerryBurstRadio.app

build/mac/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(MAC_CXX) $(MAC_FLAGS) -MMD -MP -c $< -o $@
build/mac/obj/%.o: %.mm
	@mkdir -p $(dir $@)
	$(MAC_CXX) $(MAC_FLAGS) -fobjc-arc -MMD -MP -c $< -o $@

# App icon (a raspberry wearing headphones, drawn by tools/make_icon.mm): Mac .icns and Windows .ico
ICON_TOOL := build/tools/make_icon
ICNS      := build/icons/BerryBurstRadio.icns
$(ICON_TOOL): tools/make_icon.mm
	@mkdir -p $(dir $@)
	$(MAC_CXX) -std=c++17 -O2 -fobjc-arc -mmacosx-version-min=11.0 $< -framework AppKit -framework ImageIO -o $@
$(ICNS): $(ICON_TOOL)
	@mkdir -p build/icons
	$(ICON_TOOL) build/icons
	iconutil -c icns build/icons/BerryBurstRadio.iconset -o $@
build/icons/BerryBurstRadio.ico: $(ICNS)
icons: $(ICNS)

mac: $(MAC_APP)
$(MAC_APP): $(MAC_CORE_OBJ) $(MAC_APP_OBJ) mac/Info.plist $(ICNS)
	@mkdir -p "$@/Contents/MacOS" "$@/Contents/Resources"
	$(MAC_CXX) $(MAC_FLAGS) $(MAC_CORE_OBJ) $(MAC_APP_OBJ) $(MAC_FRAMEWORKS) -o "$@/Contents/MacOS/Berry Burst Radio"
	cp mac/Info.plist "$@/Contents/Info.plist"
	@if [ -f build/icons/BerryBurstRadio.icns ]; then cp build/icons/BerryBurstRadio.icns "$@/Contents/Resources/BerryBurstRadio.icns"; fi
	codesign --force --sign - "$@" >/dev/null 2>&1 || true

install-mac: $(MAC_APP)
	rm -rf "/Applications/Berry Burst Radio.app"
	ditto "$(MAC_APP)" "/Applications/Berry Burst Radio.app"

# Portable zip for testers: the app built for Apple Silicon and for Intel Macs, joined into one (lipo), signed
# ad hoc, with Read Me.txt and Self-test.command. Nothing is installed; data stays in Application Support.
# Rebuilding overwrites the staged files in place (nothing is deleted; make clean empties build/).
MAC_ARCHS   := arm64 x86_64
MAC_ALL_SRC := $(CORE_SRC) $(MAC_SRC)
mac_arch_objs = $(patsubst %.mm,build/mac-$(1)/obj/%.o,$(patsubst %.cpp,build/mac-$(1)/obj/%.o,$(MAC_ALL_SRC)))
define MAC_ARCH_RULES
build/mac-$(1)/obj/%.o: %.cpp
	@mkdir -p $$(dir $$@)
	$$(MAC_CXX) $$(MAC_FLAGS) -arch $(1) -MMD -MP -c $$< -o $$@
build/mac-$(1)/obj/%.o: %.mm
	@mkdir -p $$(dir $$@)
	$$(MAC_CXX) $$(MAC_FLAGS) -arch $(1) -fobjc-arc -MMD -MP -c $$< -o $$@
build/mac-$(1)/berryburstradio: $$(call mac_arch_objs,$(1))
	$$(MAC_CXX) $$(MAC_FLAGS) -arch $(1) $$^ $$(MAC_FRAMEWORKS) -o $$@
-include $$(patsubst %.o,%.d,$$(call mac_arch_objs,$(1)))
endef
$(foreach a,$(MAC_ARCHS),$(eval $(call MAC_ARCH_RULES,$(a))))

MAC_ZIP_DIR := build/mac-zip/stage/Berry Burst Radio
MAC_ZIP_APP := $(MAC_ZIP_DIR)/Berry Burst Radio.app
mac-zip: $(foreach a,$(MAC_ARCHS),build/mac-$(a)/berryburstradio) mac/Info.plist $(ICNS) mac/ReadMe.txt mac/Self-test.command
	mkdir -p "$(MAC_ZIP_APP)/Contents/MacOS" "$(MAC_ZIP_APP)/Contents/Resources"
	lipo -create $(foreach a,$(MAC_ARCHS),build/mac-$(a)/berryburstradio) -output "$(MAC_ZIP_APP)/Contents/MacOS/Berry Burst Radio"
	cp mac/Info.plist "$(MAC_ZIP_APP)/Contents/Info.plist"
	cp $(ICNS) "$(MAC_ZIP_APP)/Contents/Resources/BerryBurstRadio.icns"
	codesign --force --sign - "$(MAC_ZIP_APP)"
	cp mac/ReadMe.txt "$(MAC_ZIP_DIR)/Read Me.txt"
	cp mac/Self-test.command "$(MAC_ZIP_DIR)/Self-test.command"
	chmod 755 "$(MAC_ZIP_DIR)/Self-test.command"
	cd build/mac-zip/stage && ditto -c -k --norsrc --noextattr --keepParent "Berry Burst Radio" "../Berry Burst Radio for Mac.zip.new"
	mv -f "build/mac-zip/Berry Burst Radio for Mac.zip.new" "build/mac-zip/Berry Burst Radio for Mac.zip"
	@echo "Mac portable zip: build/mac-zip/Berry Burst Radio for Mac.zip"

# Command-line test tool: whole core + Mac platform layer, no UI.
CLI_OBJ := build/mac/obj/tools/wdcli.o build/mac/obj/mac/platform_mac.o
cli: build/cli/wdcli
build/cli/wdcli: $(MAC_CORE_OBJ) $(CLI_OBJ)
	@mkdir -p $(dir $@)
	$(MAC_CXX) $(MAC_FLAGS) $^ $(MAC_FRAMEWORKS) -o $@

-include $(MAC_CORE_OBJ:.o=.d) $(MAC_APP_OBJ:.o=.d) $(CLI_OBJ:.o=.d)

# ---------------- Windows (win.mk) and sound demo (dsp.mk) ----------------
-include win.mk
-include dsp.mk
-include linux.mk

clean:
	rm -rf build/mac build/mac-arm64 build/mac-x86_64 build/mac-zip build/win build/cli build/dspdemo
