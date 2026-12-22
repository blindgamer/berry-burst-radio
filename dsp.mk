# Berry Burst Radio sound engine demo (included from the Makefile).
#   make dspdemo        build/dspdemo/dsp_demo  (sound engine + catalog + demo only)
#   make dspdemo-run    build and run it: checks every radio, writes build/dspdemo/*.wav and tour.wav
#   make dsp-caltable   measure every radio's loudness calibration and write core/dsp_caltable.h
#                       (after changing any radio or the engine; the demo says when it is out of date)
#   make dsp-salts      after adding researched models: give the newer of any two radios found alike a
#                       new salt in core/dsp_model_table.h, then dsp-caltable and run the demo again
#   make dsp-wincheck   compile the sound engine with mingw-w64 (-c) to check the Windows build
#   make dsp-models     rewrite core/dsp_model_table.h from the research (docs/radio_models_all.json) with
#                       tools/gen_model_table.py; then make dsp-salts
.PHONY: dspdemo dspdemo-run dsp-caltable dsp-salts dsp-wincheck dsp-models

DSP_CXX   := clang++
DSP_FLAGS := -std=c++17 -O2 -Wall -Wextra -Icore
DSP_SRC   := core/radio_dsp.cpp core/profiles.cpp tools/dsp_demo.cpp
DSP_HDR   := core/radio_dsp.h core/dsp_blocks.h core/dsp_profiles.h core/dsp_models.h core/dsp_model_table.h \
             core/dsp_caltable.h
DSP_BIN   := build/dspdemo/dsp_demo

dspdemo: $(DSP_BIN)
$(DSP_BIN): $(DSP_SRC) $(DSP_HDR)
	@mkdir -p $(dir $@)
	$(DSP_CXX) $(DSP_FLAGS) $(DSP_SRC) -o $@

dspdemo-run: $(DSP_BIN)
	$(DSP_BIN) build/dspdemo

dsp-caltable: $(DSP_BIN)
	$(DSP_BIN) --write-caltable core/dsp_caltable.h
	$(MAKE) dspdemo

dsp-models:
	python3 -I tools/gen_model_table.py

# The first run fails the checks it is fixing, so its exit code is ignored; the last one must pass.
dsp-salts: $(DSP_BIN)
	-$(DSP_BIN) build/dspdemo --fix-salts core/dsp_model_table.h
	$(MAKE) dsp-caltable
	$(DSP_BIN) build/dspdemo

dsp-wincheck:
	@mkdir -p build/dspdemo
	x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Icore -c core/radio_dsp.cpp -o build/dspdemo/radio_dsp.win.o
	x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Icore -c core/profiles.cpp -o build/dspdemo/profiles.win.o
