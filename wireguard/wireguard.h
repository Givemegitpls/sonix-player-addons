#ifndef WIREGUARD_H
#define WIREGUARD_H

#include <stdbool.h>

#include "src/addon/addon.h"

// The WireGuard page: starts a local WireGuard-over-SOCKS5 helper, points the
// player's HTTP layer at it, and leaves the tunnel running after the user
// leaves the page. Only the Off toggle and stop() (card removed / player
// exiting) bring it down.
lv_obj_t *wireguard_page_init(const sonix_addon_host_t *host);

// Clears the player's proxy, terminates and reaps the helper, joins the
// worker, removes temp files and forgets every widget pointer. Safe from any
// state, including never started. Returns true: nothing this library started
// is still running when it returns.
bool wireguard_stop(void);

#endif /* WIREGUARD_H */
