// wg-quick configuration validation for the WireGuard addon.
// Written for this repository; no upstream source is copied here.
#include "wireguard/wgconf.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define WGCONF_FILE_MAX (256 * 1024)
#define WGCONF_LINE_MAX 1024

typedef enum {
	SEC_NONE = 0,
	SEC_INTERFACE,
	SEC_PEER,
	SEC_OTHER,
} section_t;

typedef struct {
	section_t section;
	bool seen_interface;
	bool seen_peer_section;
	int peer_count;
	int current_peer; // 1-based; only the first peer's fields are kept in wg_conf_t
	bool peer_has_public;
	bool peer_has_endpoint;
} parse_state_t;

static char *trim(char *s) {
	while (*s && isspace((unsigned char)*s)) {
		s++;
	}
	char *end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1])) {
		end--;
	}
	*end = '\0';
	return s;
}

static void set_err(char *err, size_t err_size, const char *msg) {
	if (err && err_size > 0) {
		snprintf(err, err_size, "%s", msg);
	}
}

static bool copy_value(char *dst, size_t dst_size, const char *value) {
	size_t len = strlen(value);
	if (len == 0 || len >= dst_size) {
		return false;
	}
	memcpy(dst, value, len + 1);
	return true;
}

// A WireGuard key is 32 bytes in standard base64: 44 characters, the last '='.
// The key itself is not echoed anywhere -- the caller only learns yes or no.
static bool key_valid(const char *value) {
	if (!value || strlen(value) != 44 || value[43] != '=') {
		return false;
	}
	for (int i = 0; i < 43; i++) {
		unsigned char c = (unsigned char)value[i];
		if (!(isalnum(c) || c == '+' || c == '/')) {
			return false;
		}
	}
	return true;
}

static bool ip_literal_chars(const char *s) {
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!(isxdigit(c) || c == '.' || c == ':')) {
			return false;
		}
	}
	return true;
}

// Each comma-separated token is an address in CIDR form ("10.0.0.2/32").
static bool address_list_valid(const char *value, bool require_prefix) {
	const char *p = value;
	bool any = false;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		char token[128];
		if (len == 0 || len >= sizeof(token)) {
			return false;
		}
		memcpy(token, p, len);
		token[len] = '\0';
		char *t = trim(token);
		if (!*t) {
			return false;
		}
		char *slash = strchr(t, '/');
		if (slash) {
			*slash = '\0';
			char *prefix = slash + 1;
			if (!*prefix) {
				return false;
			}
			for (char *q = prefix; *q; q++) {
				if (!isdigit((unsigned char)*q)) {
					return false;
				}
			}
		} else if (require_prefix) {
			return false;
		}
		if (!*t || !ip_literal_chars(t)) {
			return false;
		}
		any = true;
		if (!comma) {
			break;
		}
		p = comma + 1;
	}
	return any;
}

// host:port, or [ipv6]:port. The host may be a name; the port must be numeric.
static bool endpoint_valid(const char *value) {
	const char *colon;
	const char *host_start = value;
	const char *host_end;
	if (value[0] == '[') {
		const char *close = strchr(value, ']');
		if (!close || close[1] != ':') {
			return false;
		}
		colon = close + 1;
		host_start = value + 1;
		host_end = close;
		if (host_end == host_start) {
			return false;
		}
	} else {
		colon = strrchr(value, ':');
		if (!colon) {
			return false;
		}
		host_end = colon;
		if (host_end == value) {
			return false;
		}
		// No extra colons outside brackets: an IPv6 endpoint must be bracketed.
		if (memchr(value, ':', (size_t)(host_end - value))) {
			return false;
		}
	}
	for (const char *p = host_start; p < host_end; p++) {
		unsigned char c = (unsigned char)*p;
		if (!(isalnum(c) || c == '.' || c == '-' || c == '_' || c == ':')) {
			return false;
		}
	}
	const char *port = colon + 1;
	if (!*port) {
		return false;
	}
	long n = 0;
	for (const char *p = port; *p; p++) {
		if (!isdigit((unsigned char)*p)) {
			return false;
		}
		n = n * 10 + (*p - '0');
		if (n > 65535) {
			return false;
		}
	}
	return n > 0;
}

static bool parse_int_range(const char *value, int lo, int hi, int *out) {
	if (!*value) {
		return false;
	}
	char *end = NULL;
	errno = 0;
	long n = strtol(value, &end, 10);
	if (errno || !end || *end || n < lo || n > hi) {
		return false;
	}
	*out = (int)n;
	return true;
}

static section_t section_kind(const char *name) {
	if (strcasecmp(name, "Interface") == 0) {
		return SEC_INTERFACE;
	}
	if (strcasecmp(name, "Peer") == 0) {
		return SEC_PEER;
	}
	return SEC_OTHER;
}

static bool finish_peer(parse_state_t *st, char *err, size_t err_size) {
	if (st->peer_count > 0 && st->current_peer == st->peer_count) {
		if (!st->peer_has_public) {
			set_err(err, err_size, "[Peer] has no PublicKey");
			return false;
		}
		if (!st->peer_has_endpoint) {
			set_err(err, err_size, "[Peer] has no Endpoint");
			return false;
		}
	}
	return true;
}

static bool parse_line(char *line, parse_state_t *st, wg_conf_t *out, char *err, size_t err_size) {
	// A UTF-8 BOM on the first line is harmless.
	if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) {
		line += 3;
	}

	char *start = line;
	while (*start && isspace((unsigned char)*start)) {
		start++;
	}
	if (!*start) {
		return true;
	}

	// Comments start with '#' or ';' at the beginning of a line or after
	// whitespace. Strip them before trimming.
	for (char *p = start; *p; p++) {
		if ((*p == '#' || *p == ';') && (p == start || isspace((unsigned char)p[-1]))) {
			*p = '\0';
			break;
		}
	}

	char *s = trim(start);
	if (!*s) {
		return true;
	}

	if (*s == '[') {
		char *close = strchr(s, ']');
		if (!close) {
			set_err(err, err_size, "malformed section header");
			return false;
		}
		*close = '\0';
		char *name = trim(s + 1);
		section_t kind = section_kind(name);

		if (kind == SEC_INTERFACE) {
			if (st->seen_interface) {
				set_err(err, err_size, "more than one [Interface] section");
				return false;
			}
			if (st->seen_peer_section) {
				set_err(err, err_size, "[Interface] must come before [Peer]");
				return false;
			}
			st->seen_interface = true;
		} else if (kind == SEC_PEER) {
			if (!st->seen_interface) {
				set_err(err, err_size, "[Peer] before [Interface]");
				return false;
			}
			if (!finish_peer(st, err, err_size)) {
				return false;
			}
			st->seen_peer_section = true;
			st->peer_count++;
			st->current_peer = st->peer_count;
			st->peer_has_public = false;
			st->peer_has_endpoint = false;
		}
		st->section = kind;
		return true;
	}

	char *eq = strchr(s, '=');
	if (!eq) {
		set_err(err, err_size, "line without '='");
		return false;
	}
	*eq = '\0';
	char *key = trim(s);
	char *value = trim(eq + 1);

	if (!*key) {
		set_err(err, err_size, "empty key");
		return false;
	}

	if (st->section == SEC_NONE || st->section == SEC_OTHER) {
		// wg-quick's own keys (Table, PostUp, ...) live in sections or a form
		// the tunnel does not need; the helper ignores them as well.
		return true;
	}

	if (st->section == SEC_INTERFACE) {
		if (strcasecmp(key, "PrivateKey") == 0) {
			if (!key_valid(value)) {
				set_err(err, err_size, "PrivateKey is not a 32-byte base64 key");
				return false;
			}
			(void)copy_value(out->private_key, sizeof(out->private_key), value);
		} else if (strcasecmp(key, "Address") == 0) {
			if (!address_list_valid(value, true)) {
				set_err(err, err_size, "Address is not a CIDR address");
				return false;
			}
			if (!copy_value(out->address, sizeof(out->address), value)) {
				set_err(err, err_size, "Address is too long");
				return false;
			}
		} else if (strcasecmp(key, "DNS") == 0) {
			if (!address_list_valid(value, false)) {
				set_err(err, err_size, "DNS is not an address");
				return false;
			}
			if (!copy_value(out->dns, sizeof(out->dns), value)) {
				set_err(err, err_size, "DNS is too long");
				return false;
			}
		} else if (strcasecmp(key, "MTU") == 0) {
			int mtu = 0;
			if (!parse_int_range(value, 68, 65535, &mtu)) {
				set_err(err, err_size, "MTU is not a number");
				return false;
			}
			out->mtu = mtu;
		}
		return true;
	}

	// SEC_PEER
	if (strcasecmp(key, "PublicKey") == 0) {
		if (!key_valid(value)) {
			set_err(err, err_size, "PublicKey is not a 32-byte base64 key");
			return false;
		}
		if (st->current_peer == 1) {
			(void)copy_value(out->public_key, sizeof(out->public_key), value);
		}
		st->peer_has_public = true;
	} else if (strcasecmp(key, "PresharedKey") == 0 || strcasecmp(key, "PreSharedKey") == 0) {
		if (!key_valid(value)) {
			set_err(err, err_size, "PresharedKey is not a 32-byte base64 key");
			return false;
		}
		if (st->current_peer == 1) {
			(void)copy_value(out->preshared_key, sizeof(out->preshared_key), value);
		}
	} else if (strcasecmp(key, "Endpoint") == 0) {
		if (!endpoint_valid(value)) {
			set_err(err, err_size, "Endpoint is not host:port");
			return false;
		}
		if (st->current_peer == 1) {
			if (!copy_value(out->endpoint, sizeof(out->endpoint), value)) {
				set_err(err, err_size, "Endpoint is too long");
				return false;
			}
		}
		st->peer_has_endpoint = true;
	} else if (strcasecmp(key, "AllowedIPs") == 0) {
		if (!address_list_valid(value, true)) {
			set_err(err, err_size, "AllowedIPs is not a CIDR list");
			return false;
		}
		if (st->current_peer == 1) {
			if (!copy_value(out->allowed_ips, sizeof(out->allowed_ips), value)) {
				set_err(err, err_size, "AllowedIPs is too long");
				return false;
			}
		}
	} else if (strcasecmp(key, "PersistentKeepalive") == 0 || strcasecmp(key, "Keepalive") == 0) {
		int keepalive = 0;
		if (!parse_int_range(value, 0, 65535, &keepalive)) {
			set_err(err, err_size, "PersistentKeepalive is not a number");
			return false;
		}
		if (st->current_peer == 1) {
			out->keepalive = keepalive;
		}
	}
	return true;
}

bool wgconf_parse_text(const char *text, size_t len, wg_conf_t *out, char *err, size_t err_size) {
	if (err && err_size > 0) {
		err[0] = '\0';
	}
	if (!text || !out) {
		set_err(err, err_size, "no configuration");
		return false;
	}
	memset(out, 0, sizeof(*out));
	parse_state_t st;
	memset(&st, 0, sizeof(st));

	size_t pos = 0;
	while (pos < len) {
		size_t start = pos;
		while (pos < len && text[pos] != '\n') {
			pos++;
		}
		size_t line_len = pos - start;
		if (pos < len && text[pos] == '\n') {
			pos++;
		}
		if (line_len > 0 && text[start + line_len - 1] == '\r') {
			line_len--;
		}
		if (line_len >= WGCONF_LINE_MAX) {
			set_err(err, err_size, "line too long");
			return false;
		}
		char line[WGCONF_LINE_MAX];
		memcpy(line, text + start, line_len);
		line[line_len] = '\0';
		if (!parse_line(line, &st, out, err, err_size)) {
			return false;
		}
	}

	if (!st.seen_interface) {
		set_err(err, err_size, "missing [Interface] section");
		return false;
	}
	if (!finish_peer(&st, err, err_size)) {
		return false;
	}
	if (!out->private_key[0]) {
		set_err(err, err_size, "[Interface] has no PrivateKey");
		return false;
	}
	if (!out->address[0]) {
		set_err(err, err_size, "[Interface] has no Address");
		return false;
	}
	if (st.peer_count < 1) {
		set_err(err, err_size, "missing [Peer] section");
		return false;
	}
	out->peer_count = st.peer_count;
	return true;
}

bool wgconf_parse_file(const char *path, wg_conf_t *out, char *err, size_t err_size) {
	if (err && err_size > 0) {
		err[0] = '\0';
	}
	if (!path || !*path) {
		set_err(err, err_size, "no configuration path");
		return false;
	}
	FILE *f = fopen(path, "r");
	if (!f) {
		if (errno == ENOENT) {
			set_err(err, err_size, "config file not found");
		} else if (errno == EACCES) {
			set_err(err, err_size, "config file cannot be read");
		} else {
			set_err(err, err_size, "config file open failed");
		}
		return false;
	}
	char *buf = malloc(WGCONF_FILE_MAX + 1);
	if (!buf) {
		fclose(f);
		set_err(err, err_size, "out of memory");
		return false;
	}
	size_t len = 0;
	while (len < WGCONF_FILE_MAX) {
		size_t n = fread(buf + len, 1, WGCONF_FILE_MAX - len, f);
		len += n;
		if (n == 0) {
			break;
		}
	}
	bool read_error = ferror(f) != 0;
	bool too_large = !read_error && len == WGCONF_FILE_MAX && fgetc(f) != EOF;
	fclose(f);
	if (read_error) {
		free(buf);
		set_err(err, err_size, "config file cannot be read");
		return false;
	}
	if (too_large) {
		free(buf);
		set_err(err, err_size, "config file is too large");
		return false;
	}
	buf[len] = '\0';
	bool ok = wgconf_parse_text(buf, len, out, err, err_size);
	// The buffer held the user's keys; wipe it before freeing.
	memset(buf, 0, len);
	free(buf);
	return ok;
}
