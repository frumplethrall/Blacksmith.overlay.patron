SDK_DIR ?= ../../../build/sdk
CC      := clang

all: liboverlay_widget.dylib overlay_widget_host

liboverlay_widget.dylib: widget_plugin.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror -dynamiclib \
		-I$(SDK_DIR)/include $< -o $@

overlay_widget_host: host_main.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I$(SDK_DIR)/include -L$(SDK_DIR)/lib -lblacksmith_host \
		-Wl,-rpath,$(abspath $(SDK_DIR)/lib) \
		$< -o $@

run: all
	MTL_DEBUG_LAYER=1 ./overlay_widget_host ./liboverlay_widget.dylib

clean:
	rm -f liboverlay_widget.dylib overlay_widget_host

.PHONY: all run clean
