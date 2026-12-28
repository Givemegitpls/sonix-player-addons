// Host-side unit test for the wg.conf validator. Build and run with:
//   cc -Wall -Wextra -I. wireguard/tools/test_wgconf.c wireguard/wgconf.c -o /tmp/test_wgconf
//   /tmp/test_wgconf
// Keys below are fake (32 zero bytes in base64), not real credentials.
#include "wireguard/wgconf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FAKE_KEY "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="

static int failures;

#define CHECK(cond)                                                                                                    \
	do {                                                                                                           \
		if (!(cond)) {                                                                                             \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                        \
			failures++;                                                                                            \
		}                                                                                                          \
	} while (0)

static const char *SAMPLE =
	"\xEF\xBB\xBF[Interface]\n"
	"# fake config, no real keys\n"
	"PrivateKey = " FAKE_KEY "\n"
	"Address = 10.7.0.2/32, fd00::2/128\n"
	"DNS = 1.1.1.1, 2606:4700:4700::1111\n"
	"MTU = 1380\n"
	"Table = off\n"
	"\n"
	"[Peer]\n"
	"PublicKey = " FAKE_KEY "\n"
	"PresharedKey = " FAKE_KEY "\n"
	"Endpoint = vpn.example.test:51820\n"
	"AllowedIPs = 0.0.0.0/0, ::/0\n"
	"PersistentKeepalive = 25\n";

int main(void) {
	wg_conf_t c;
	char err[192];

	CHECK(strlen(FAKE_KEY) == 44);
	CHECK(wgconf_parse_text(SAMPLE, strlen(SAMPLE), &c, err, sizeof(err)));
	CHECK(strcmp(c.private_key, FAKE_KEY) == 0);
	CHECK(strcmp(c.address, "10.7.0.2/32, fd00::2/128") == 0);
	CHECK(strcmp(c.dns, "1.1.1.1, 2606:4700:4700::1111") == 0);
	CHECK(c.mtu == 1380);
	CHECK(strcmp(c.public_key, FAKE_KEY) == 0);
	CHECK(strcmp(c.preshared_key, FAKE_KEY) == 0);
	CHECK(strcmp(c.endpoint, "vpn.example.test:51820") == 0);
	CHECK(strcmp(c.allowed_ips, "0.0.0.0/0, ::/0") == 0);
	CHECK(c.keepalive == 25);
	CHECK(c.peer_count == 1);

	// IPv6 endpoint and missing optional fields are valid.
	const char *minimal = "[Interface]\nPrivateKey=" FAKE_KEY "\nAddress=10.0.0.2/32\n"
						  "[Peer]\nPublicKey=" FAKE_KEY "\nEndpoint=[2001:db8::1]:51820\n";
	CHECK(wgconf_parse_text(minimal, strlen(minimal), &c, err, sizeof(err)));
	CHECK(c.mtu == 0 && c.dns[0] == '\0' && c.keepalive == 0);

	// Missing file-like errors are specific and never echo a value.
	const char *missing_iface = "PrivateKey = " FAKE_KEY "\n";
	CHECK(!wgconf_parse_text(missing_iface, strlen(missing_iface), &c, err, sizeof(err)));
	CHECK(strstr(err, "Interface") != NULL);

	const char *no_key = "[Interface]\nAddress = 10.0.0.2/32\n[Peer]\nPublicKey = " FAKE_KEY "\nEndpoint=1.2.3.4:5\n";
	CHECK(!wgconf_parse_text(no_key, strlen(no_key), &c, err, sizeof(err)));
	CHECK(strstr(err, "PrivateKey") != NULL);

	// A malformed key must not appear in the error message.
	const char *bad_key = "[Interface]\nPrivateKey = SECRETSECRET\nAddress = 10.0.0.2/32\n";
	CHECK(!wgconf_parse_text(bad_key, strlen(bad_key), &c, err, sizeof(err)));
	CHECK(strstr(err, "SECRET") == NULL);

	const char *no_peer = "[Interface]\nPrivateKey = " FAKE_KEY "\nAddress = 10.0.0.2/32\n";
	CHECK(!wgconf_parse_text(no_peer, strlen(no_peer), &c, err, sizeof(err)));
	CHECK(strstr(err, "Peer") != NULL);

	const char *no_endpoint = "[Interface]\nPrivateKey = " FAKE_KEY "\nAddress = 10.0.0.2/32\n"
							  "[Peer]\nPublicKey = " FAKE_KEY "\n";
	CHECK(!wgconf_parse_text(no_endpoint, strlen(no_endpoint), &c, err, sizeof(err)));
	CHECK(strstr(err, "Endpoint") != NULL);

	const char *bad_endpoint = "[Interface]\nPrivateKey = " FAKE_KEY "\nAddress = 10.0.0.2/32\n"
							   "[Peer]\nPublicKey = " FAKE_KEY "\nEndpoint = host:99999\n";
	CHECK(!wgconf_parse_text(bad_endpoint, strlen(bad_endpoint), &c, err, sizeof(err)));
	CHECK(strstr(err, "Endpoint") != NULL);

	const char *no_address = "[Interface]\nPrivateKey = " FAKE_KEY "\n[Peer]\nPublicKey = " FAKE_KEY "\nEndpoint=1.2.3.4:5\n";
	CHECK(!wgconf_parse_text(no_address, strlen(no_address), &c, err, sizeof(err)));
	CHECK(strstr(err, "Address") != NULL);

	// File path: write the fake config to a temp file and parse it back.
	char tmpl[] = "/tmp/wgconf-test-XXXXXX";
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0);
	if (fd >= 0) {
		FILE *f = fdopen(fd, "w");
		CHECK(f != NULL);
		if (f) {
			fputs(SAMPLE, f);
			fclose(f);
			CHECK(wgconf_parse_file(tmpl, &c, err, sizeof(err)));
			CHECK(strcmp(c.endpoint, "vpn.example.test:51820") == 0);
			unlink(tmpl);
		} else {
			close(fd);
		}
	}
	CHECK(!wgconf_parse_file("/tmp/wgconf-test-does-not-exist", &c, err, sizeof(err)));
	CHECK(strstr(err, "not found") != NULL);

	if (failures) {
		fprintf(stderr, "test_wgconf: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_wgconf: all checks passed\n");
	return 0;
}
