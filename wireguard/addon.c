// WireGuard addon for the Sonix Player: runs a local WireGuard-over-SOCKS5
// helper (wireproxy, ISC) and turns the player's HTTP proxy on and off.
// Addon wrapper and lifecycle written for this repository (GPL-3.0).
//
// No "unload": "leave" in addon.json: the tunnel stays up when the page is
// left so other addons and the player's HTTP traffic can use it. The library
// is stopped only when the card leaves, the addon files change on the card, or
// the player exits.
#include <stdbool.h>

#include "wireguard/wireguard.h"

#include "src/addon/addon.h"

static lv_obj_t *wireguard_init(const sonix_addon_host_t *host) {
	return wireguard_page_init(host);
}

static bool wireguard_addon_stop(void) {
	return wireguard_stop();
}

static const sonix_addon_t wireguard = {
	.api = SONIX_ADDON_API,
	.title = "WireGuard",
	.init = wireguard_init,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &wireguard : NULL;
}

static const sonix_addon_stop_t wireguard_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = wireguard_addon_stop,
};

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &wireguard_lifecycle : NULL;
}
