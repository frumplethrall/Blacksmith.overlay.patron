# Standalone Blacksmith Patron: overlay.patron (+ companion client libp_overlay_client.dylib)
# Builds strictly against an installed Blacksmith SDK (zero Blacksmith repo access).

BLACKSMITH_SDK      ?= $(HOME)/Library/Application Support/Blacksmith/SDK
PATRONS_INSTALL_DIR ?= $(HOME)/Library/Application Support/Blacksmith/Patrons
DESTDIR             ?=
RELEASE_DIR         ?= $(abspath $(CURDIR)/../..)/Release Build

_BS_SP              := $(subst ,, )
include $(subst $(_BS_SP),\$(_BS_SP),$(BLACKSMITH_SDK))/share/blacksmith-sdk.mk

PATRON_NAME     := overlay
PATRON_TITLE    := Blacksmith Overlay Compositor Patron
PATRON_VERSION  := 0.1.1.0
PATRON_PROVIDES := feature.overlay
PATRON_REQUIRES :=

BUILD          := build
OBJ            := $(BUILD)/obj
BUNDLE         := $(BUILD)/$(PATRON_NAME).patron
BUNDLE_BIN     := $(BUNDLE)/Contents/MacOS/$(PATRON_NAME)
LIB_OVL_CLIENT := $(BUILD)/libp_overlay_client.dylib

C_SRCS      := src/p_overlay_wire.c src/p_overlay_surfaces.c src/p_overlay_input.c src/p_overlay_ipc.c src/p_overlay_core.c
OBJS        := $(patsubst src/%.c,$(OBJ)/%.o,$(C_SRCS))
CLIENT_OBJS := $(OBJ)/p_overlay_wire.o $(OBJ)/p_overlay_client.o
ENTRY_OBJ   := $(OBJ)/p_entry_$(PATRON_NAME).o
LOCAL_INC   := -Iinclude -Isrc

.PHONY: all audit test install release clean

all: $(BUNDLE_BIN) $(LIB_OVL_CLIENT)

$(OBJ) $(BUILD):
	@mkdir -p $@

$(OBJ)/p_overlay_client.o: src/p_overlay_client.c | $(OBJ)
	$(BS_CC) $(BS_HOST_CFLAGS) -fPIC $(LOCAL_INC) -MMD -MP -c $< -o $@

$(OBJ)/%.o: src/%.c | $(OBJ)
	$(BS_CC) $(BS_PATRON_CFLAGS) $(LOCAL_INC) -MMD -MP -c $< -o $@

$(ENTRY_OBJ): $(BS_SDK_ENTRY_C_MK) | $(OBJ)
	$(BS_CC) $(BS_PATRON_CFLAGS) -DBS_PATRON_ENTRY_FN=p_overlay_get_contract_v1 \
		-DBS_PATRON_META_STEM='"overlay"' -DBS_PATRON_META_TITLE='"$(PATRON_TITLE)"' \
		-c "$<" -o $@

$(BUNDLE_BIN): $(OBJS) $(ENTRY_OBJ) $(BS_SDK_HOST_LIB_MK) overlay.test | $(BUILD)
	$(BS_CC) $(BS_PATRON_LDFLAGS) -o $(OBJ)/overlay.bin $(OBJS) $(ENTRY_OBJ) "$(BS_SDK_HOST_LIB)"
	"$(BS_SDK_PACK)" --name "$(PATRON_NAME)" --bin "$(OBJ)/overlay.bin" --out "$(BUNDLE)" \
		--title "$(PATRON_TITLE)" --version "$(PATRON_VERSION)" \
		--min-sdk "$(BS_PATRON_MIN_SDK)" \
		--provides "$(PATRON_PROVIDES)" --test overlay.test
	@rm -f "$(OBJ)/overlay.bin"

$(LIB_OVL_CLIENT): $(CLIENT_OBJS) $(BS_SDK_BELLOWS_LIB_MK) p_overlay_client.exp | $(BUILD)
	$(BS_CC) -arch arm64 -dynamiclib -Wl,-install_name,@rpath/libp_overlay_client.dylib \
		-Wl,-current_version,1.0.3 -Wl,-compatibility_version,1.0.0 \
		-Wl,-exported_symbols_list,p_overlay_client.exp -o $@ $(CLIENT_OBJS) "$(BS_SDK_BELLOWS_LIB)"

audit: all
	@test -f $(BUNDLE_BIN) || { echo "[FAIL] missing $(BUNDLE_BIN)"; exit 1; }
	@test -f $(BUNDLE)/Contents/Info.plist || { echo "[FAIL] missing Info.plist"; exit 1; }
	@test -f $(BUNDLE)/Contents/Resources/manifest.conf || { echo "[FAIL] missing manifest.conf"; exit 1; }
	@grep -qx 'version = $(PATRON_VERSION)' $(BUNDLE)/Contents/Resources/manifest.conf || { echo "[FAIL] manifest version != $(PATRON_VERSION)"; exit 1; }
	@grep -qx 'min_sdk_version = $(BS_PATRON_MIN_SDK)' $(BUNDLE)/Contents/Resources/manifest.conf || { echo "[FAIL] manifest min_sdk_version != $(BS_PATRON_MIN_SDK)"; exit 1; }
	@[ "$$(plutil -extract BSFullVersion raw $(BUNDLE)/Contents/Info.plist 2>/dev/null)" = "$(PATRON_VERSION)" ] || { echo "[FAIL] Info.plist BSFullVersion != $(PATRON_VERSION)"; exit 1; }
	@otool -hv $(BUNDLE_BIN) | grep -q 'BUNDLE' || { echo "[FAIL] $(BUNDLE_BIN) is not MH_BUNDLE"; exit 1; }
	@exp=$$(nm -gU $(BUNDLE_BIN) | awk '{print $$3}' | sort); \
	  [ "$$exp" = "_bs_forge_plugin_get_abi_v1" ] || { echo "[FAIL] bad exports: $$exp"; exit 1; }
	@bad_fw=$$(otool -L $(BUNDLE_BIN) | tail -n +2 | grep -E '/System/Library/Frameworks/' || true); \
	  [ -z "$$bad_fw" ] || { echo "[FAIL] forbidden Apple framework: $$bad_fw"; exit 1; }
	@bad_dep=$$(otool -L $(BUNDLE_BIN) | tail -n +2 | grep -vE '^[[:space:]]*(/usr/lib/|@rpath/|@loader_path/)' || true); \
	  [ -z "$$bad_dep" ] || { echo "[FAIL] unexpected dylib dep: $$bad_dep"; exit 1; }
	@otool -L $(BUNDLE_BIN) | tail -n +2 | awk '{print $$1}' | grep -qx '@rpath/blacksmith.bsmith' || { echo "[FAIL] missing @rpath/blacksmith.bsmith dep"; exit 1; }
	@bad_dylib=$$(otool -L $(BUNDLE_BIN) | tail -n +2 | awk '{print $$1}' | grep '\.dylib$$' | grep -vE '^(/System/|/usr/lib/)' || true); \
	  [ -z "$$bad_dylib" ] || { echo "[FAIL] legacy non-system .dylib dep (must use .bsmith): $$bad_dylib"; exit 1; }
	@if nm -u $(BUNDLE_BIN) | grep -E '_bs_(core|host|ingress|window|surface_window|anvil|tongs|cast|smelter)_|_core_(sync|resource|shader|cmd|polish|display)_'; then \
	  echo "[FAIL] forbidden direct Blacksmith internal symbol import!"; exit 1; \
	fi
	@if nm -m $(OBJS) $(ENTRY_OBJ) | grep -E '__DATA,__(data|bss|common)' | grep -v '__DATA,__const' | grep -v 'non-external ltmp'; then \
	  echo "[FAIL] Rule-6 mutable global detected!"; exit 1; \
	fi
	@codesign --verify --deep --strict $(BUNDLE) || { echo "[FAIL] codesign verify failed"; exit 1; }
	@python3 "$(BS_SDK_SOURCE_AUDIT)" --check-source blacksmith-source.json --patron-manifest "$(BUNDLE)/Contents/Resources/manifest.conf" --version-header "$(BS_SDK_INCDIR)/bs_abi_version.h"
	@echo "[PASS] $(PATRON_NAME).patron standalone SDK audit clean (MH_BUNDLE, 1 export, 0 frameworks, 0 globals, source manifest & codesign OK)"
	@bad_ovl=$$(otool -L $(LIB_OVL_CLIENT) | tail -n +2 | grep -vE '^[[:space:]]*(/usr/lib/libSystem\.B\.dylib|@rpath/libp_overlay_client\.dylib)[[:space:]]' || true); \
	  [ -z "$$bad_ovl" ] || { echo "[FAIL] unexpected dep in libp_overlay_client.dylib: $$bad_ovl"; exit 1; }
	@got_ovl=$$(nm -gU $(LIB_OVL_CLIENT) | awk '{print $$3}' | sort); \
	  exp_ovl=$$(sort p_overlay_client.exp); \
	  [ "$$got_ovl" = "$$exp_ovl" ] || { echo "[FAIL] libp_overlay_client.dylib export mismatch"; exit 1; }
	@otool -L $(LIB_OVL_CLIENT) | grep -q 'compatibility version 1\.0\.0, current version 1\.0\.3' || { echo "[FAIL] libp_overlay_client.dylib Mach-O version != 1.0.0/1.0.3"; exit 1; }
	@echo "[PASS] libp_overlay_client.dylib exports 13/13 symbols and links strictly /usr/lib/libSystem.B.dylib"

test: all
	$(BS_CC) $(BS_HOST_CFLAGS) -dynamiclib -Wl,-undefined,dynamic_lookup -Iinclude tests/test_p_overlay_plugin.c -o $(BUILD)/libtest_p_overlay_plugin.dylib
	$(BS_CC) $(BS_HOST_CFLAGS) -Iinclude tests/test_p_overlay_gpu.c $(OBJS) $(LIB_OVL_CLIENT) $(BS_HOST_LDFLAGS) -Wl,-rpath,$(CURDIR)/$(BUILD) -Wl,-export_dynamic -o $(BUILD)/test_p_overlay_gpu
	MTL_DEBUG_LAYER=1 $(BUILD)/test_p_overlay_gpu $(BUILD)/libtest_p_overlay_plugin.dylib
	$(MAKE) -C examples/overlay_inproc_widget BLACKSMITH_SDK="$(BLACKSMITH_SDK)" clean run
	$(MAKE) -C examples/overlay_companion_ipc BLACKSMITH_SDK="$(BLACKSMITH_SDK)" clean run

install: all
	@mkdir -p "$(DESTDIR)$(PATRONS_INSTALL_DIR)"
	@rm -rf "$(DESTDIR)$(PATRONS_INSTALL_DIR)/overlay.patron"
	@cp -R "$(BUNDLE)" "$(DESTDIR)$(PATRONS_INSTALL_DIR)/"
	@echo "[OK] Installed overlay.patron -> $(DESTDIR)$(PATRONS_INSTALL_DIR)/"

release: audit
	@mkdir -p "$(RELEASE_DIR)/Patrons" "$(RELEASE_DIR)/SDK/overlay-client" "$(BUILD)/release" "$(BUILD)/overlay-client-sdk"
	@rm -rf "$(RELEASE_DIR)/Patrons/overlay.patron" "$(BUILD)/release/overlay.patron.zip" "$(BUILD)/release/overlay-client-sdk.zip" "$(BUILD)/release/blacksmith-source.json" "$(BUILD)/overlay-client-sdk"
	@mkdir -p "$(BUILD)/overlay-client-sdk"
	@cp -R "$(BUNDLE)" "$(RELEASE_DIR)/Patrons/"
	@codesign --verify --deep --strict "$(RELEASE_DIR)/Patrons/overlay.patron" || { echo "[FAIL] codesign verify failed on released overlay.patron"; exit 1; }
	@cp -f "$(LIB_OVL_CLIENT)" "$(RELEASE_DIR)/SDK/overlay-client/"
	@cp -f include/p_overlay_client.h "$(RELEASE_DIR)/SDK/overlay-client/"
	@cp -f "$(LIB_OVL_CLIENT)" include/p_overlay_client.h "$(BUILD)/overlay-client-sdk/"
	@/usr/bin/ditto -c -k --keepParent "$(BUNDLE)" "$(BUILD)/release/overlay.patron.zip"
	@/usr/bin/ditto -c -k --keepParent "$(BUILD)/overlay-client-sdk" "$(BUILD)/release/overlay-client-sdk.zip"
	@python3 "$(BS_SDK_SOURCE_AUDIT)" --stamp-release \
		--source blacksmith-source.json \
		--out "$(BUILD)/release/blacksmith-source.json" \
		--tag "v$(PATRON_VERSION)" \
		--version "$(PATRON_VERSION)" \
		--asset "patron=$(BUILD)/release/overlay.patron.zip" \
		--asset "client_sdk=$(BUILD)/release/overlay-client-sdk.zip"
	@echo "[OK] Staged overlay.patron release -> $(RELEASE_DIR)/Patrons/overlay.patron & $(BUILD)/release/"

clean:
	rm -rf $(BUILD)

-include $(OBJS:.o=.d) $(OBJ)/p_overlay_client.d
