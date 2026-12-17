SDK_DIR ?= ../../../build/sdk
CC      := clang

all: companion_app demo_host

companion_app: companion_main.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I$(SDK_DIR)/include -L$(SDK_DIR)/lib -lp_overlay_client \
		-Wl,-rpath,$(abspath $(SDK_DIR)/lib) \
		$< -o $@

demo_host: demo_host.c
	$(CC) -arch arm64 -O2 -std=c23 -Wall -Wextra -Werror \
		-I$(SDK_DIR)/include -L$(SDK_DIR)/lib -lblacksmith_host \
		-Wl,-rpath,$(abspath $(SDK_DIR)/lib) \
		$< -o $@

run: all
	MTL_DEBUG_LAYER=1 ./demo_host ./companion_app

clean:
	rm -f companion_app demo_host

.PHONY: all run clean
