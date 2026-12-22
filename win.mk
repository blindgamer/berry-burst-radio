# Berry Burst Radio for Windows — cross-compiled on this Mac with Homebrew mingw-w64 (GCC, posix threads).
#   make win   ->  build/win/Berry Burst Radio.exe (+ Self-test.cmd); linked first as build/win/BerryBurstRadio.exe
#                  because make targets cannot contain spaces. Single exe, statically linked, no installer.
#   make win-zip  ->  build/win/Berry Burst Radio for Windows.zip for testers: a "Berry Burst Radio" folder
#                  with the exe, Self-test.cmd and Read Me.txt.
.PHONY: win win-zip

WIN_CXX     := x86_64-w64-mingw32-g++
WIN_WINDRES := x86_64-w64-mingw32-windres
PYTHON      := python3
# On Windows itself (MSYS2 MINGW64 shell): make win WIN_CXX=g++ WIN_WINDRES=windres   (see README.md)
WIN_DEFS    := -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNTDDI_VERSION=0x0A000006 \
               -DNOMINMAX -DWIN32_LEAN_AND_MEAN
WIN_FLAGS   := -std=c++17 -O2 -municode $(WIN_DEFS) -Icore -Iwin -Wall -Wextra -Wno-unused-parameter \
               -Wno-missing-field-initializers -ffunction-sections -fdata-sections
WIN_LIBS    := -static -static-libgcc -static-libstdc++ -mwindows -municode -Wl,--gc-sections \
               -lwinhttp -lws2_32 -lmfuuid -lole32 -loleaut32 -luuid -lcomctl32 -luxtheme -ldwmapi \
               -lshlwapi -lshell32 -lgdi32 -luser32 -lwindowscodecs -lavrt -loleacc -lmsimg32 -lpropsys \
               -lwinmm -lversion -lkernel32
WIN_SRC     := $(wildcard win/*.cpp)
WIN_CORE_OBJ := $(CORE_SRC:%.cpp=build/win/obj/%.o)
WIN_APP_OBJ  := $(WIN_SRC:%.cpp=build/win/obj/%.o)
WIN_RES_OBJ  := build/win/obj/win/resource.o
WIN_ICON     := build/icons/BerryBurstRadio.ico
WIN_EXE      := build/win/BerryBurstRadio.exe

build/win/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(WIN_CXX) $(WIN_FLAGS) -MMD -MP -c $< -o $@

# The icon is optional: without build/icons/BerryBurstRadio.ico the exe gets the standard Windows icon.
# The stamp file makes the resources rebuild when the icon appears or disappears.
WIN_ICON_STAMP := build/win/obj/win/icon-$(if $(wildcard $(WIN_ICON)),yes,no).stamp
$(WIN_ICON_STAMP):
	@mkdir -p $(dir $@)
	@rm -f build/win/obj/win/icon-*.stamp
	@touch $@

$(WIN_RES_OBJ): win/resource.rc win/app.manifest $(wildcard $(WIN_ICON)) $(WIN_ICON_STAMP)
	@mkdir -p $(dir $@)
	$(WIN_WINDRES) -I. $(if $(wildcard $(WIN_ICON)),-DHAVE_ICON) -O coff win/resource.rc -o $@

# Screen readers: every build checks the Windows source first (standard controls only, every control named and a
# Tab stop) and stops if anything would leave NVDA, JAWS or Narrator users stuck. tools/check_win_accessibility.py
WIN_A11Y_STAMP := build/win/obj/accessibility-check.stamp
$(WIN_A11Y_STAMP): tools/check_win_accessibility.py $(WIN_SRC) $(wildcard win/*.h)
	@mkdir -p $(dir $@)
	$(PYTHON) tools/check_win_accessibility.py
	@touch $@

win: $(WIN_EXE)
$(WIN_EXE): $(WIN_A11Y_STAMP) $(WIN_CORE_OBJ) $(WIN_APP_OBJ) $(WIN_RES_OBJ)
	$(WIN_CXX) -o $@ $(WIN_CORE_OBJ) $(WIN_APP_OBJ) $(WIN_RES_OBJ) $(WIN_LIBS)
	cp "$@" "build/win/Berry Burst Radio.exe"
	cp win/Self-test.cmd build/win/Self-test.cmd

-include $(WIN_CORE_OBJ:.o=.d) $(WIN_APP_OBJ:.o=.d)

WIN_ZIP_DIR := build/win/zip/Berry Burst Radio
win-zip: $(WIN_EXE)
	rm -rf build/win/zip "build/win/Berry Burst Radio for Windows.zip"
	mkdir -p "$(WIN_ZIP_DIR)"
	cp "$(WIN_EXE)" "$(WIN_ZIP_DIR)/Berry Burst Radio.exe"
	cp win/Self-test.cmd "$(WIN_ZIP_DIR)/Self-test.cmd"
	cp win/ReadMe.txt "$(WIN_ZIP_DIR)/Read Me.txt"
	cd build/win/zip && zip -q -r -X "../Berry Burst Radio for Windows.zip" "Berry Burst Radio"
	@echo "Tester zip: build/win/Berry Burst Radio for Windows.zip"
