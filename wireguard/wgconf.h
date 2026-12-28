#ifndef WIREGUARD_WGCONF_H
#define WIREGUARD_WGCONF_H

#include <stdbool.h>
#include <stddef.h>

// A wg-quick configuration parser and validator.
//
// The user's tunnel lives in <card>/WireGuard/wg0.conf in the standard
// wg-quick INI shape:
//
//   [Interface]
//   PrivateKey = ...
//   Address    = 10.0.0.2/32
//   DNS        = 1.1.1.1
//
//   [Peer]
//   PublicKey  = ...
//   PresharedKey = ...            (optional)
//   Endpoint   = host:51820
//   AllowedIPs = 0.0.0.0/0, ::/0  (optional)
//   PersistentKeepalive = 25      (optional)
//
// The helper (wireproxy) reads the same file directly through its WGConfig
// key, so this parser never rewrites or copies the keys: it checks that the
// file is present and complete before a process is started, and gives a short
// reason to show on the page when it is not. Values of keys are never put into
// the error string or the log.

#define WGCONF_PATH_MAX 512
#define WGCONF_KEY_MAX 128
#define WGCONF_FIELD_MAX 512

typedef struct {
	char private_key[WGCONF_KEY_MAX];
	char address[WGCONF_FIELD_MAX];
	char dns[WGCONF_FIELD_MAX];
	int mtu; // 0 when not set

	char public_key[WGCONF_KEY_MAX];
	char preshared_key[WGCONF_KEY_MAX];
	char endpoint[WGCONF_FIELD_MAX];
	char allowed_ips[WGCONF_FIELD_MAX];
	int keepalive;

	int peer_count;
} wg_conf_t;

// Reads and validates `path`. On failure returns false and writes a short,
// secret-free reason to `err` (when err_size > 0).
bool wgconf_parse_file(const char *path, wg_conf_t *out, char *err, size_t err_size);

// The same for a buffer in memory. `text` need not be NUL-terminated; `len`
// is its length.
bool wgconf_parse_text(const char *text, size_t len, wg_conf_t *out, char *err, size_t err_size);

#endif /* WIREGUARD_WGCONF_H */
