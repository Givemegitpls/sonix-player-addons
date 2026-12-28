# WireGuard addon: the SOCKS5-over-userspace-WireGuard helper is a Go program
# (windtf/wireproxy, ISC) built from the pinned commit in tools/sources.json by
# tools/build-helper.py. The target binary goes to wireguard/assets/bin (never
# committed, see .gitignore) and is packed with the addon for the card; the host
# binary lives in build/host/wireguard-native for the simulator.
#
# The player's docker image has no Go compiler. build-helper.py uses Go from
# PATH when it is >= 1.26 and otherwise downloads the pinned go1.27.5 toolchain
# (sha256 checked) into build/native-wireguard, so no image change is required.
wireguard_CFLAGS = -I$(CURDIR)/wireguard \
	-DWG_HELPER_HOST_PATH=\"$(BUILD_DIR)/host/wireguard-native/wireproxy\"

WIREGUARD_HELPER_SRCS = $(CURDIR)/wireguard/tools/build-helper.py \
	$(CURDIR)/wireguard/tools/sources.json

$(BUILD_DIR)/target/wireguard-helper.stamp: $(WIREGUARD_HELPER_SRCS)
	@mkdir -p $(@D)
	python3 $(CURDIR)/wireguard/tools/build-helper.py --target target \
		--work $(BUILD_DIR)/native-wireguard --output $(CURDIR)/wireguard/assets/bin
	@touch $@

$(BUILD_DIR)/host/wireguard-helper.stamp: $(WIREGUARD_HELPER_SRCS)
	@mkdir -p $(@D)
	python3 $(CURDIR)/wireguard/tools/build-helper.py --target host \
		--work $(BUILD_DIR)/native-wireguard --output $(BUILD_DIR)/host/wireguard-native
	@touch $@

$(BUILD_DIR)/target/wireguard.so: | $(BUILD_DIR)/target/wireguard-helper.stamp
$(BUILD_DIR)/host/wireguard.so: | $(BUILD_DIR)/host/wireguard-helper.stamp
