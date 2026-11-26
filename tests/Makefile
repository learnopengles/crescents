# Host tests and lints. `make check` is the one command that says "green".

CC     ?= clang
PYTHON ?= python3

ROOT  := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
SRC   := $(ROOT)/src
BUILD := $(ROOT)/tests/build

CFLAGS := -std=c17 -O1 -g -Werror -Wall -Wextra -Wpedantic \
          -fsanitize=address,undefined -fno-omit-frame-pointer -I$(SRC)

# The shared host and reference sources.
PURE_SRCS := $(wildcard $(SRC)/core/*.c) $(wildcard $(SRC)/input/*.c) $(wildcard $(SRC)/world/*.c)

UNIT_BIN := $(BUILD)/unit_tests

.PHONY: check test music lint clean reference
check: $(BUILD)/ground_light.checked test lint
	@echo
	@echo "OK: all tests and lints green."

UNIT_SRCS := $(filter-out $(SRC)/world/life.c $(SRC)/world/plants.c,$(PURE_SRCS)) $(ROOT)/tests/plant_fixture.c $(SRC)/app/zoom.c $(SRC)/graphics/shadow_average.c $(SRC)/graphics/mips.c

$(UNIT_BIN): $(ROOT)/tests/unit_tests.c $(wildcard $(ROOT)/tests/*.h) $(UNIT_SRCS) $(SRC)/world/plants.c $(wildcard $(SRC)/*/*.h)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -DSHADER_DIR='"$(SRC)/graphics/shaders/"' $< $(UNIT_SRCS) -o $@ -lm

reference: $(BUILD)/shadow_reference $(BUILD)/sky_reference

# The host sky sampler runs offline. Clang's short vectors implement GLSL swizzles.
SKY_INPUTS := $(ROOT)/tools/sky_host.py $(ROOT)/tests/sky_tables.cpp $(SRC)/world/sky.c \
              $(SRC)/world/sky.h $(SRC)/world/eclipse.c $(SRC)/world/eclipse.h \
              $(SRC)/graphics/sky.c $(addprefix $(SRC)/graphics/shaders/,sky.glsl sky_common.glsl scene.glsl)
HOST_CLANGXX ?= clang++

$(BUILD)/sky_host.inc: $(SKY_INPUTS)
	@mkdir -p $(BUILD)
	$(PYTHON) $(ROOT)/tools/sky_host.py > $@.tmp && mv $@.tmp $@

$(BUILD)/sky_tables.o: $(BUILD)/sky_host.inc
	$(HOST_CLANGXX) -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(SRC) -I$(BUILD) -c $(ROOT)/tests/sky_tables.cpp -o $@

.PHONY: ground-light
ground-light: $(BUILD)/sky_reference
	$< ground > $(BUILD)/ground_light.tmp
	$(PYTHON) $(ROOT)/tools/sky_host.py --install < $(BUILD)/ground_light.tmp

# Cached input check: a normal warm check does no shader work.
$(BUILD)/ground_light.checked: $(SKY_INPUTS)
	@mkdir -p $(BUILD)
	@$(PYTHON) $(ROOT)/tools/sky_host.py --check && touch $@

$(BUILD)/sky_reference: $(BUILD)/sky_tables.o
$(BUILD)/shadow_reference $(BUILD)/sky_reference: $(BUILD)/%: $(ROOT)/tests/%.c $(PURE_SRCS) $(wildcard $(SRC)/*/*.h)
	@mkdir -p $(BUILD)
	$(CC) -std=c17 -O2 -Werror -Wall -Wextra -Wpedantic -I$(SRC) $< $(PURE_SRCS) $(filter %.o,$^) -o $@ -lm

MUSIC_SRCS := $(wildcard $(SRC)/audio/*.c) $(SRC)/core/arena.c
$(BUILD)/music_tests: $(ROOT)/tests/music_tests.c $(ROOT)/tests/tap.h $(MUSIC_SRCS) $(wildcard $(SRC)/audio/*.h) $(wildcard $(SRC)/core/*.h)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(ROOT)/tests/music_tests.c $(MUSIC_SRCS) -o $@ -lm

music: $(BUILD)/music_tests
	@$(BUILD)/music_tests

test: $(UNIT_BIN) music
	@echo "==> unit_tests"
	@$(UNIT_BIN)

lint:
	@echo "==> lint_layers"
	@cd $(ROOT) && $(PYTHON) tools/lint_layers.py
	@echo "==> lint_no_malloc"
	@cd $(ROOT) && $(PYTHON) tools/lint_no_malloc.py
	@echo "==> lint_sokol_patches"
	@cd $(ROOT) && $(PYTHON) tools/lint_sokol_patches.py

clean:
	rm -rf $(BUILD)
