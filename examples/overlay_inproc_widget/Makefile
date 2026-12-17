BLACKSMITH_SDK ?= /Applications/Blacksmith/SDK
OVERLAY_DIR    ?= ../..
CC             := clang

all: liboverlay_widget.dylib overlay_widget_host

liboverlay_widget.dylib: widget_plugin.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror -dynamiclib \
		-I$(BLACKSMITH_SDK)/include $< -o $@

overlay_widget_host: host_main.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I$(BLACKSMITH_SDK)/include -L$(BLACKSMITH_SDK)/lib -lblacksmith_host \
		-Wl,-rpath,$(abspath $(BLACKSMITH_SDK)/lib) \
		$< -o $@

run: all
	BLACKSMITH_OVERLAY_PATRON=$(abspath $(OVERLAY_DIR)/build/overlay.patron) \
		MTL_DEBUG_LAYER=1 ./overlay_widget_host ./liboverlay_widget.dylib

clean:
	rm -f liboverlay_widget.dylib overlay_widget_host

.PHONY: all run clean
