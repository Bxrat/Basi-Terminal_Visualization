# basi core engine (C11, libc + libm only)
# Normally driven by the top-level Makefile; usable standalone too.

CC      ?= cc
OPT     ?= -O2
BUILD   ?= build
# project root: where the vision/ package and .venv live (baked in, overridable at run time by $BASI_ROOT)
ROOT    ?= $(abspath ..)
LDFLAGS ?=

WARN    := -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes
CFLAGS_ALL = -std=c11 -D_GNU_SOURCE -DTV_ROOT='"$(ROOT)"' $(OPT) $(WARN) -MMD -MP $(CFLAGS)
LDLIBS  := -lm

SRC := $(wildcard src/*.c)
OBJ := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(SRC))
BIN := $(BUILD)/basi

.PHONY: all
all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/obj/%.o: src/%.c | $(BUILD)/obj
	$(CC) $(CFLAGS_ALL) -c -o $@ $<

$(BUILD)/obj:
	mkdir -p $@

-include $(OBJ:.o=.d)
