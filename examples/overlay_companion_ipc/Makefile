BLACKSMITH_SDK ?= /Applications/Blacksmith/SDK
OVERLAY_DIR    ?= ../..
CC             := clang

all: companion_app demo_host

companion_app: companion_main.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I$(BLACKSMITH_SDK)/include -I$(OVERLAY_DIR)/include \
		-L$(OVERLAY_DIR)/build -lp_overlay_client \
		-Wl,-rpath,$(abspath $(OVERLAY_DIR)/build) \
		$< -o $@

demo_host: demo_host.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I$(BLACKSMITH_SDK)/include -L$(BLACKSMITH_SDK)/lib -lblacksmith_host \
		-Wl,-rpath,$(abspath $(BLACKSMITH_SDK)/lib) \
		$< -o $@

run: all
	BLACKSMITH_OVERLAY_PATRON=$(abspath $(OVERLAY_DIR)/build/overlay.patron) \
		MTL_DEBUG_LAYER=1 ./demo_host ./companion_app

clean:
	rm -f companion_app demo_host

.PHONY: all run clean
