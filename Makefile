.PHONY: debug_sym clean package-s2

PROJNAME ?= BTT-Studio

CONTENTPATH := package/atmosphere/contents/0100000000010000

# ccache only when it is installed (an empty launcher also clears one cached by an earlier configure)
CCACHE := $(shell command -v ccache 2>/dev/null)

# Switch 2: the UDP log to a PC (src/s2/UdpLog.cpp). `make debug S2_UDPLOG=OFF` builds without it (no network use).
S2_UDPLOG ?= ON
# Bisect switches for the Switch 2 console freeze: S2_OVERLAY=OFF (no NVN/ImGui hooks: no menu, no GPU work) and
# S2_GAMEHOOKS=OFF (no game hooks: options, timer, HakoniwaSequence update, controller input).
S2_OVERLAY ?= ON
S2_GAMEHOOKS ?= ON
# S2_MOUSE=OFF: no mouse at all (no nn::hid::InitializeMouse, no Joy-Con mouse init, no mouse reads)
S2_MOUSE ?= ON
# S2_DRAW=OFF: the overlay runs (input, menu) but submits no GPU work
S2_DRAW ?= ON
# S2_OVERLAYINIT=OFF: the overlay creates nothing (no GPU objects, no ImGui); S2_FRAME=OFF: no per-frame work;
# S2_WRAP=OFF: the game's NVN calls are not wrapped at all
S2_OVERLAYINIT ?= ON
S2_FRAME ?= ON
S2_WRAP ?= ON

CMAKE_FLAGS = -G "Ninja"\
			  -DCMAKE_C_COMPILER_LAUNCHER=$(CCACHE) \
			  -DCMAKE_CXX_COMPILER_LAUNCHER=$(CCACHE) \
			  -DBTT_S2_UDPLOG=$(S2_UDPLOG) \
			  -DBTT_S2_OVERLAY=$(S2_OVERLAY) \
			  -DBTT_S2_GAMEHOOKS=$(S2_GAMEHOOKS) \
			  -DBTT_S2_MOUSE=$(S2_MOUSE) \
			  -DBTT_S2_DRAW=$(S2_DRAW) \
			  -DBTT_S2_OVERLAYINIT=$(S2_OVERLAYINIT) \
			  -DBTT_S2_FRAME=$(S2_FRAME) \
			  -DBTT_S2_WRAP=$(S2_WRAP)

debug: format
	cmake $(CMAKE_FLAGS) -DCMAKE_BUILD_TYPE=Debug -DDEBUG=TRUE -S . -B build/debug
	ln -sf build/debug/compile_commands.json .
	cmake --build build/debug

release: clean format
	cmake $(CMAKE_FLAGS) -DCMAKE_BUILD_TYPE=RelWithDebInfo -DDEBUG=FALSE -S . -B build/release
	ln -sf build/release/compile_commands.json .
	cmake --build build/release
	$(MAKE) package

check_symbols:
	python check_symbols.py

# Switch 2 (SMO 1.4.1, kaiHEN): checks imports and bakes the hooks into deploy/0400000000010000/exefs.nsp.
# Run after `make debug` (or pass BUILD=build/release after `make release`).
BUILD ?= build/debug
package-s2:
	tools/s2/package.sh $(BUILD)

format:
	-clear
	python3 config/check_includes.py
	find src include lib/custom  -type f -regex ".*\.[ch]p*" -exec clang-format -i {} '+'

clean:
	rm -rf build package compile_commands.json

# Switch 1 (Atmosphere) package. For Switch 2 use package-s2.
package:
	@echo -e "\n\e[34m\e[1m═══════════Packaging Files══════════\e[0m\e[36m\n"

	@echo - Creating exefs folders
	@mkdir -p $(CONTENTPATH)/exefs/

	@echo - Copying subsdk binaries
	@cp build/release/$(PROJNAME).nso $(CONTENTPATH)/exefs/subsdk4 

	@echo - Copying npdm file
	@cp build/release/main.npdm $(CONTENTPATH)/exefs/main.npdm 

	@echo - Copying NSS debug symbols
	@cp build/release/$(PROJNAME).nss package/$(PROJNAME).nss
	
	@echo - Copying romfs data
	@cp -R romfs/ $(CONTENTPATH)

	@echo - Ziping files

	@cd package; zip -rq $(PROJNAME)-Switch.zip atmosphere
	@mv package/atmosphere package/$(PROJNAME)
	@cd package; zip -rq $(PROJNAME)-SimpleModManager.zip $(PROJNAME)


	@echo -e "\n\e[32m════════════════════════════════════"
	@echo -e "\e[1m         ✓ Build complete!\e[0m"
	@echo -e "\e[32m════════════════════════════════════\e[0m"