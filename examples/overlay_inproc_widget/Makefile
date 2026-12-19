BLACKSMITH_SDK ?= $(HOME)/Library/Application Support/Blacksmith/SDK
SDK_LIBDIR     := $(shell cd "$(BLACKSMITH_SDK)/lib" 2>/dev/null && pwd -P || printf '%s/lib' "$(BLACKSMITH_SDK)")
OVERLAY_DIR    ?= ../..
CC             := clang

all: liboverlay_widget.dylib overlay_widget_host

liboverlay_widget.dylib: widget_plugin.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror -dynamiclib \
		-I"$(BLACKSMITH_SDK)/include" $< -o $@

overlay_widget_host: host_main.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I"$(BLACKSMITH_SDK)/include" "$(BLACKSMITH_SDK)/lib/blacksmith.bsmith" \
		"-Wl,-rpath,$(SDK_LIBDIR)" \
		$< -o $@

run: all
	BLACKSMITH_OVERLAY_PATRON=$(abspath $(OVERLAY_DIR)/build/overlay.patron) \
		MTL_DEBUG_LAYER=1 ./overlay_widget_host ./liboverlay_widget.dylib

clean:
	rm -f liboverlay_widget.dylib overlay_widget_host

.PHONY: all run clean
