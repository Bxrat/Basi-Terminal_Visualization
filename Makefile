# basi — top-level build
#   make            release build      -> build/basi, build/native/libbasi_vision.so
#   make debug      ASan + UBSan build  -> build/debug/basi
#   make install    copy to $(PREFIX)/bin (default ~/.local/bin)
#   make uninstall
#   make clean

PREFIX ?= $(HOME)/.local
BUILD  := $(CURDIR)/build
SAN    := -fsanitize=address,undefined -fno-omit-frame-pointer
# engine kernels for the vision worker (vision/native), loaded through ctypes
NATIVE_SRC := vision/native/kernels.c
NATIVE_LIB := $(BUILD)/native/libbasi_vision.so
NATIVE_CFLAGS := -std=c11 -D_GNU_SOURCE -O3 -pthread -fPIC -shared -Wall -Wextra -Wpedantic -Wshadow \
                 -Wstrict-prototypes -Wmissing-prototypes

.PHONY: all core native debug install uninstall clean

all: core native

native: $(NATIVE_LIB)

$(NATIVE_LIB): $(NATIVE_SRC)
	@mkdir -p $(dir $@)
	$(CC) $(NATIVE_CFLAGS) -o $@ $< -lm -lpthread

core:
	$(MAKE) -C core BUILD=$(BUILD)

debug:
	$(MAKE) -C core BUILD=$(BUILD)/debug OPT="-O0 -g3 $(SAN)" LDFLAGS="$(SAN)"

install: core
	install -Dm755 $(BUILD)/basi $(PREFIX)/bin/basi

uninstall:
	rm -f $(PREFIX)/bin/basi

clean:
	rm -rf $(BUILD)
