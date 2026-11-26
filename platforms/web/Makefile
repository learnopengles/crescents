# Emscripten + WebGPU build.
#
#   make         build into build/
#   make serve   build, then serve http://localhost:8000 (WebGPU needs
#                localhost or HTTPS; file:// does not work)
#   make dist    build, then assemble the folder to publish in build/dist/;
#                Set SITE_URL to the public page address for absolute share tags.
#   make clean
#
# DEBUG=1 builds the debug page into build/debug/ instead (make DEBUG=1 serve):
# the console views, the pinhole card, pass timings, the ?debug=1 readout and
# the startup log that docs/checks.md uses. The published build has none of them.
#
# Needs Emscripten, Node.js and Python 3 on PATH.

ROOT  := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
SRC   := $(ROOT)/src
ifeq ($(DEBUG),1)
BUILD := build/debug
else
BUILD := build
endif
OBJ   := $(BUILD)/obj
PORT  ?= 8000

SRCS := $(wildcard $(SRC)/core/*.c) \
        $(wildcard $(SRC)/input/*.c) \
        $(wildcard $(SRC)/world/*.c) \
        $(wildcard $(SRC)/audio/*.c) \
        $(wildcard $(SRC)/graphics/*.c) \
        $(wildcard $(SRC)/app/*.c) \
        $(SRC)/platform/gpu_timer.c \
        $(SRC)/platform/platform.c \
        $(SRC)/platform/sokol_impl.c
ifneq ($(DEBUG),1)
SRCS := $(filter-out $(SRC)/world/test_scene.c $(SRC)/platform/gpu_timer.c,$(SRCS))
endif
OBJS := $(patsubst $(SRC)/%.c,$(OBJ)/%.o,$(SRCS))
# The files published beside the page: the textures (tools/prepare_textures.py
# writes them), the poster (tools/capture_poster.mjs), the home-screen icons
# (tools/make_icons.py), the manifest and the licence notices.
MATERIALS := bark lawn stone gravel rock soil wood
TEXTURE_NAMES := $(foreach m,$(MATERIALS),$(addprefix $(m)_,diff.webp nor.webp arm.webp))
ASSET_NAMES := $(TEXTURE_NAMES) poster.jpg apple-touch-icon.png icon-192.png icon-512.png manifest.webmanifest NOTICES.txt
ASSETS := $(addprefix $(BUILD)/,$(ASSET_NAMES))

# Optimise the generated garden and the linked WebAssembly together.
# NDEBUG: sokol without its validation layer and message texts, and the app's
# ASSERT without the condition's text (src/core/assert.h). The prefix map keeps
# the build machine's paths out of the file names an assertion prints.
CFLAGS := -std=c17 -O3 -flto -DNDEBUG -ffile-prefix-map=$(ROOT)/= -Wall -Wextra -Wpedantic \
          -I$(SRC) -I$(ROOT)/third_party/sokol -I$(ROOT)/build/generated \
          --use-port=emdawnwebgpu
ifeq ($(DEBUG),1)
CFLAGS += -DCRESCENTS_DEBUG
endif

# The C functions the page calls (src/platform/platform.c), and those only the
# debug page's console and tools call.
EXPORTS := _main _platform_init_step _platform_release_look_keys _platform_set_eclipse \
           _platform_set_path _platform_set_place _platform_set_ut _platform_set_walker \
           _platform_walker _platform_path_info _platform_set_wind _platform_shadow_k \
           _platform_eclipse_percent _platform_set_fov _platform_fov \
           _platform_set_solar_filter _platform_texture_staging \
           _platform_texture_staging_bytes _platform_texture_ready _platform_set_display \
           _platform_set_sound _platform_set_music _platform_eclipse_travel \
           _platform_eclipse_ut _platform_set_playing _platform_playing \
           _platform_set_play_speed _platform_start _platform_view \
           _platform_local_offset_min _platform_local_zone _platform_share_audio_context
ifeq ($(DEBUG),1)
EXPORTS += _platform_frame_ms _platform_gpu_ms _platform_scene_target _platform_set_debug_view \
           _platform_set_card _platform_shadow_samples _platform_set_sky_debug _platform_set_debug_camera
endif
comma := ,
space := $(subst ,, )

# No heap growth: the app allocates everything once at start. 168 MiB: the
# 88 MiB permanent arena (src/app/app.h) and the rest of the C heap and stack.
# emdawnwebgpu is C++, so the link step uses em++. --closure 1 minifies
# index.js (names the page shares with it are quoted: src/platform/platform.c).
# emmalloc, TextDecoder only, and only the Module fields the page sets
# (INCOMING_MODULE_JS_API) each trim the runtime further.
LDFLAGS := -O3 -flto --closure 1 --use-port=emdawnwebgpu \
           -msimd128 \
           -sENVIRONMENT=web \
           -sINITIAL_MEMORY=176160768 -sALLOW_MEMORY_GROWTH=0 \
           -sMALLOC=emmalloc -sTEXTDECODER=2 \
           -sINCOMING_MODULE_JS_API=canvas,preRun,print,printErr,onRuntimeInitialized,onAbort,instantiateWasm \
           -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(strip $(EXPORTS))) \
           -sEXPORTED_RUNTIME_METHODS=HEAPU8,UTF8ToString,addRunDependency,removeRunDependency

# The page is minified here rather than by em++ (MINIFY_HTML): Emscripten runs
# the same minifier with --remove-tag-whitespace, which runs attributes
# together (invalid HTML, and the share tags must parse for social sites).
# These are its other options, less one for single-file builds.
HTML_MINIFIER = node $(shell em-config EMSCRIPTEN_ROOT)/node_modules/html-minifier-terser/cli.js
HTML_MINIFY := --collapse-whitespace --remove-comments --sort-attributes --sort-class-name \
               --decode-entities --collapse-boolean-attributes --remove-attribute-quotes \
               --remove-redundant-attributes --remove-script-type-attributes \
               --remove-style-link-type-attributes --use-short-doctype --minify-css true \
               --minify-js true

# tools/regen_shaders.sh rewrites all generated headers when any is older
# than a .glsl, the generator or the minifier. Make then recompiles objects
# whose .d files name those headers. Before the first .d exists, each object
# waits for the headers.
GENERATED := $(ROOT)/build/generated/graphics
SHADER_HEADERS := $(patsubst %,$(GENERATED)/shader_%.h,\
                  $(shell sed -n 's/^PROGRAMS="\(.*\)"/\1/p' $(ROOT)/tools/regen_shaders.sh) program_count)

.PHONY: all serve dist clean check-stalks check-seat check-cover
.DELETE_ON_ERROR:
all: $(BUILD)/index.js $(BUILD)/index.html $(ASSETS)

$(GENERATED)/shader_%.h: $(wildcard $(SRC)/graphics/shaders/*.glsl) $(ROOT)/tools/regen_shaders.sh \
                         $(ROOT)/tools/minify_wgsl.py
	@$(ROOT)/tools/regen_shaders.sh
# One run writes them all: under make -j the others wait for the first, and
# the script then finds them fresh.
$(wordlist 2,99,$(SHADER_HEADERS)): | $(firstword $(SHADER_HEADERS))

TREE_SRCS := $(SRC)/world/tree.c $(SRC)/world/tree_mesh.c $(SRC)/core/arena.c $(SRC)/core/math.c
TREE_HEADERS := $(wildcard $(SRC)/core/*.h) $(SRC)/world/tree.h $(SRC)/world/tree_mesh.h $(SRC)/world/garden.h
# The generator runs the same tree code and libm as the page. The page's
# Wasm data section holds only the search's choices, and the page replays
# them. The generator stops if the replay does not give the searched poses.
$(BUILD)/bake_stalks.js: $(ROOT)/tools/bake_stalks.c $(TREE_SRCS) $(TREE_HEADERS) Makefile
	@mkdir -p $(BUILD)
	emcc $(filter-out --use-port=emdawnwebgpu,$(CFLAGS)) -DCRESCENTS_GENERATE_STALKS \
	    -msimd128 -sENVIRONMENT=node -sINITIAL_MEMORY=50331648 -sSINGLE_FILE $(filter %.c,$^) -o $@

$(BUILD)/tree_stalks.h: $(BUILD)/bake_stalks.js
	node $< > $@.tmp && mv $@.tmp $@

check-stalks: $(BUILD)/tree_stalks.h
	@node $(BUILD)/bake_stalks.js > $(BUILD)/tree_stalks.check
	@cmp -s $(BUILD)/tree_stalks.check $< || { echo 'Stale tree_stalks.h. Remove it and rebuild.' >&2; exit 1; }
	@rm $(BUILD)/tree_stalks.check

$(OBJ)/world/tree.o: $(SRC)/world/tree.c Makefile $(BUILD)/tree_stalks.h | check-stalks
	@mkdir -p $(dir $@)
	emcc $(CFLAGS) -DCRESCENTS_BAKED_STALKS -I$(BUILD) -MMD -MP -c $(SRC)/world/tree.c -o $@

SEAT_SRCS := $(ROOT)/tools/bake_seat.c $(TREE_SRCS) $(SRC)/graphics/tree.c $(SRC)/world/eclipse.c \
             $(SRC)/world/garden.c $(SRC)/world/shadow_reach.c
SEAT_HEADERS := $(TREE_HEADERS) $(wildcard $(SRC)/app/*.h $(SRC)/world/*.h $(SRC)/graphics/*.h) \
                $(ROOT)/third_party/sokol/sokol_gfx.h
# The tree is grown by the reference search for this generator too.
$(BUILD)/bake_seat.js: $(SEAT_SRCS) $(SEAT_HEADERS) $(SHADER_HEADERS) Makefile
	@mkdir -p $(BUILD)
	emcc $(filter-out --use-port=emdawnwebgpu,$(CFLAGS)) -DCRESCENTS_GENERATE_SEAT \
	    -msimd128 -sENVIRONMENT=node -sINITIAL_MEMORY=100663296 -sSINGLE_FILE $(SEAT_SRCS) -o $@

$(BUILD)/tree_seat.h: $(BUILD)/bake_seat.js
	node $< > $@.tmp && mv $@.tmp $@

check-seat: $(BUILD)/tree_seat.h
	@node $(BUILD)/bake_seat.js > $(BUILD)/tree_seat.check
	@cmp -s $(BUILD)/tree_seat.check $< || { echo 'Stale tree_seat.h. Remove it and rebuild.' >&2; exit 1; }
	@rm $(BUILD)/tree_seat.check

$(OBJ)/graphics/tree.o: $(SRC)/graphics/tree.c Makefile $(BUILD)/tree_seat.h | check-seat
	@mkdir -p $(dir $@)
	emcc $(CFLAGS) -DCRESCENTS_BAKED_SEAT -I$(BUILD) -MMD -MP -c $(SRC)/graphics/tree.c -o $@

COVER_SRCS := $(ROOT)/tools/bake_cover.c $(TREE_SRCS) $(SRC)/world/garden.c $(SRC)/world/ground.c
$(BUILD)/bake_cover.js: $(COVER_SRCS) $(TREE_HEADERS) Makefile
	@mkdir -p $(BUILD)
	emcc $(filter-out --use-port=emdawnwebgpu,$(CFLAGS)) -DCRESCENTS_GENERATE_COVER \
	    -sENVIRONMENT=node -sINITIAL_MEMORY=50331648 -sSINGLE_FILE $(COVER_SRCS) -o $@

$(BUILD)/ground_cover.h: $(BUILD)/bake_cover.js
	node $< > $@.tmp && mv $@.tmp $@

check-cover: $(BUILD)/ground_cover.h
	@node $(BUILD)/bake_cover.js > $(BUILD)/ground_cover.check
	@cmp -s $(BUILD)/ground_cover.check $< || { echo 'Stale ground_cover.h. Remove it and rebuild.' >&2; exit 1; }
	@rm $(BUILD)/ground_cover.check

$(OBJ)/world/ground.o: $(SRC)/world/ground.c Makefile $(BUILD)/ground_cover.h | check-cover
	@mkdir -p $(dir $@)
	emcc $(CFLAGS) -DCRESCENTS_BAKED_COVER -I$(BUILD) -MMD -MP -c $(SRC)/world/ground.c -o $@

# The mip filter vectorises its linear channels (src/graphics/mips.c).
$(OBJ)/graphics/mips.o: CFLAGS += -msimd128
$(OBJ)/%.o: $(SRC)/%.c Makefile | $(SHADER_HEADERS)
	@mkdir -p $(dir $@)
	emcc $(CFLAGS) -MMD -MP -c $< -o $@

# Emscripten writes index.wasm beside index.js. Repair a partial build.
ifeq ($(wildcard $(BUILD)/index.wasm),)
.PHONY: relink
$(BUILD)/index.js: relink
endif
$(BUILD)/index.js: $(OBJS) Makefile
	em++ $(OBJS) $(LDFLAGS) -o $@

TEXTURE_FILES := $(addprefix assets/,$(TEXTURE_NAMES))
$(BUILD)/index.html: shell.html Makefile $(ROOT)/tools/shell_page.py $(BUILD)/index.js $(TEXTURE_FILES)
	python3 $(ROOT)/tools/shell_page.py $(if $(filter 1,$(DEBUG)),--debug) $< $(BUILD)/index.wasm $(TEXTURE_FILES) > $(BUILD)/page.html.tmp
	$(HTML_MINIFIER) $(BUILD)/page.html.tmp -o $@ $(HTML_MINIFY)
	rm $(BUILD)/page.html.tmp

$(BUILD)/%: assets/%
	@mkdir -p $(BUILD)
	cp $< $@

serve: all
	@python3 $(ROOT)/tools/serve.py $(BUILD) $(PORT)

# Only the share addresses use the public URL. All runtime files stay relative.
DIST := $(BUILD)/dist
export SITE_URL
dist: all
	@test "$(DEBUG)" != 1 || { echo 'dist publishes the release build: run it without DEBUG=1.' >&2; exit 1; }
	python3 $(ROOT)/tools/share_tags.py < $(BUILD)/index.html > $(BUILD)/dist-index.html
	rm -rf $(DIST)
	mkdir -p $(DIST)
	cp $(BUILD)/index.js $(BUILD)/index.wasm $(ASSETS) $(ROOT)/LICENSE $(DIST)/
	mv $(BUILD)/dist-index.html $(DIST)/index.html

clean:
	rm -rf build

-include $(OBJS:.o=.d)
