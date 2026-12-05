# basi — top-level build
#   make            release build      -> build/basi
#   make debug      ASan + UBSan build  -> build/debug/basi
#   make install    copy to $(PREFIX)/bin (default ~/.local/bin)
#   make uninstall
#   make clean

PREFIX ?= $(HOME)/.local
BUILD  := $(CURDIR)/build
SAN    := -fsanitize=address,undefined -fno-omit-frame-pointer

.PHONY: all core debug install uninstall clean

all: core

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
