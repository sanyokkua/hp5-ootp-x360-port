# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# Compiles and links a game. mac/build_game.sh runs it (the Command Line Tools' make) inside the work folder, where every path is
# relative, as make knows no spaces in names: src -> the sources, include and libs -> SDL3, gen/ the translated program, obj/.
# Given: CXX, GAME, LIBRARIES (names in libs/), and flags.txt, rewritten only when the flags change. Makes ./game.
# RUNTIME=<folder of sources> stands in for the console (tests/host_stub: a test picture). There is no translated program then, so of the
# game only game.cpp is taken, which must not call the program's functions.

RUNTIME ?= cpu kernel gpu audio
ENGINE := src/engine/x360
OVERLAY := src/overlay
IMGUI := $(OVERLAY)/third_party/imgui

ifeq ($(origin RUNTIME),file)
FOLDERS := $(addprefix $(ENGINE)/,$(RUNTIME))
# the largest first, so that no core waits for one file at the end
GEN := $(shell ls -S gen/*.cpp)
GAME_SOURCES := $(wildcard src/games/$(GAME)/*.cpp src/games/$(GAME)/*.mm)
else
FOLDERS := $(RUNTIME)
GAME_SOURCES := src/games/$(GAME)/game.cpp
endif
SOURCES := $(foreach d,$(FOLDERS) $(ENGINE)/host,$(wildcard $(d)/*.cpp $(d)/*.mm)) $(GAME_SOURCES) \
	$(OVERLAY)/core/overlay_core.cpp $(OVERLAY)/core/overlay_draw.cpp $(OVERLAY)/core/draw_imgui.cpp $(OVERLAY)/core/resolution_scale.cpp \
	$(OVERLAY)/input/input_map.cpp $(OVERLAY)/input/consoles.cpp $(OVERLAY)/sdl/overlay_sdl3.cpp $(OVERLAY)/metal/overlay_metal.mm \
	$(IMGUI)/imgui.cpp $(IMGUI)/imgui_draw.cpp $(IMGUI)/imgui_tables.cpp $(IMGUI)/imgui_widgets.cpp $(IMGUI)/backends/imgui_impl_metal.mm
OBJECTS := $(GEN:%=obj/%.o) $(SOURCES:%=obj/%.o)

game: $(OBJECTS) flags.txt
	@$(CXX) @flags.txt -o $@.part $(OBJECTS) $(LIBRARIES:%=libs/%) \
	  -lz -framework Metal -framework QuartzCore -framework AppKit -framework Foundation -framework CoreGraphics \
	  -framework CoreAudio -framework AudioToolbox -Wl,-rpath,@executable_path/../Frameworks \
	  -Wl,-headerpad_max_install_names && mv $@.part $@

count:
	@echo $(words $(OBJECTS))

# the translated program: whole numbers wrap, a*b+c is not fused, memory is read as any type
obj/gen/%.o: gen/% flags.txt
	@mkdir -p $(@D)
	@$(CXX) @flags.txt -mcpu=apple-m1 -fno-strict-aliasing -ffp-contract=off -fwrapv -fvisibility=hidden -fno-exceptions -MMD -MP -MT $@ -MF $@.d -c $< -o $@.part && mv $@.part $@

obj/%.mm.o: %.mm flags.txt
	@mkdir -p $(@D)
	@$(CXX) @flags.txt -fobjc-arc -MMD -MP -MT $@ -MF $@.d -c $< -o $@.part && mv $@.part $@

obj/%.o: % flags.txt
	@mkdir -p $(@D)
	@$(CXX) @flags.txt -mcpu=apple-m1 -fno-strict-aliasing -ffp-contract=off -fwrapv -MMD -MP -MT $@ -MF $@.d -c $< -o $@.part && mv $@.part $@

-include $(shell find obj -name '*.d' 2>/dev/null)
