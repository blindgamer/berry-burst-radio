# Berry Burst Radio — the Linux version (GTK 3), built in nix-shell (shell.nix) or anywhere with pkg-config.
#   make linux        build/linux/berry-burst-radio
#   make linux-cli    build/linux/wdcli        (command-line test of the whole core: wdcli selftest)
#   make linux-check  build both, then run the self-test and the accessibility check (on a private display)
.PHONY: linux linux-cli linux-check
LX_CXX      ?= g++
LX_PKGS     := gtk+-3.0 atk libcurl libavcodec libavutil libpulse speech-dispatcher
LX_PKG_CFLAGS = $(shell pkg-config --cflags $(LX_PKGS))
LX_PKG_LIBS   = $(shell pkg-config --libs $(LX_PKGS))
LX_FLAGS    := -std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -Icore -pthread
LX_CORE_OBJ := $(CORE_SRC:%.cpp=build/linux/obj/%.o)
LX_UI_SRC   := $(filter-out linux/platform_linux.cpp,$(wildcard linux/*.cpp))
LX_UI_OBJ   := $(LX_UI_SRC:%.cpp=build/linux/obj/%.o)
LX_PLAT_OBJ := build/linux/obj/linux/platform_linux.o
LX_BIN      := build/linux/berry-burst-radio

build/linux/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(LX_CXX) $(LX_FLAGS) $(LX_PKG_CFLAGS) -MMD -MP -c $< -o $@

linux: $(LX_BIN)
$(LX_BIN): $(LX_CORE_OBJ) $(LX_PLAT_OBJ) $(LX_UI_OBJ)
	$(LX_CXX) $(LX_FLAGS) $^ $(LX_PKG_LIBS) -o $@

linux-cli: build/linux/wdcli
build/linux/wdcli: $(LX_CORE_OBJ) $(LX_PLAT_OBJ) build/linux/obj/tools/wdcli.o
	$(LX_CXX) $(LX_FLAGS) $^ $(LX_PKG_LIBS) -o $@

-include $(LX_CORE_OBJ:.o=.d) $(LX_UI_OBJ:.o=.d) $(LX_PLAT_OBJ:.o=.d) build/linux/obj/tools/wdcli.d
