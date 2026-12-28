// The WireGuard page and the tunnel's state machine.
//
// Lifecycle (must match addon.json, which has no "unload": "leave"):
//   * the page is built once in init() and stays registered for the life of
//     the library;
//   * SCREEN_UNLOADED does nothing -- no stop, no proxy clear, no timer; the
//     tunnel keeps serving the player and the other addons while the page is
//     hidden;
//   * the Off toggle and stop() clear the player's proxy FIRST, then the
//     worker terminates the helper (SIGTERM, bounded wait, SIGKILL), reaps it,
//     removes the temporary wrapper config and is joined.
//
// The worker is the only thread that talks to the helper process and reads the
// card; it reports state to the UI thread through gui_post(). No lv_* call is
// made outside the UI thread, and no lv_timer is created.
#include "wireguard/wireguard.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "wireguard/wgconf.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/gui.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/utils.h"
#include "src/system/net/http.h"

#include "lvgl/lvgl.h"

#define WG_PROXY_PORT 1080
#define WG_PROXY_URL "socks5://127.0.0.1:1080"
#define WG_PROXY_ADDR "127.0.0.1:1080"

#define WG_CONFIG_REL "WireGuard/wg0.conf"

#define WG_START_TIMEOUT_MS 20000 // helper startup (old MIPS CPU, Go runtime)
#define WG_STOP_GRACE_MS 2000	 // SIGTERM -> SIGKILL grace
#define WG_START_POLL_MS 100
#define WG_MONITOR_POLL_MS 150

// An unexpected helper exit is usually the kernel's OOM killer (the helper
// asks for oom_score_adj 1000 on purpose) or a crash. Bring it back with a
// growing pause, a few tries at most, and only when there is memory to hold
// it; after that leave the switch off with the reason on the page.
#define WG_RESTART_MAX 3
#define WG_RESTART_STABLE_MS 30000	// alive this long resets the attempt count
#define WG_RESTART_MEM_KB (8u * 1024u) // MemFree + Cached needed before a spawn

static const int wg_restart_delay_ms[WG_RESTART_MAX] = {2000, 5000, 10000};

// The helper is a Go program; on this 1-core / ~56 MB device a full tunnel
// needs to stay small. 24MiB/GOGC=50 grew to ~13.8 MB RSS and caused an
// OOM during a YouTube download; 6MiB/GOGC=5 held ~5.6 MB idle but still
// reached ~14 MB with a live stream (kernel OOM in tcp_sendmsg). Go below
// that, and return freed pages to the OS at once (madvdontneed).
#define WG_HELPER_ENV_GOGC "GOGC=1"
#define WG_HELPER_ENV_MEMLIMIT "GOMEMLIMIT=2MiB"
#define WG_HELPER_ENV_MAXPROCS "GOMAXPROCS=1"
#define WG_HELPER_ENV_GODEBUG "GODEBUG=madvdontneed=1"

typedef enum {
	WG_STOPPED = 0,
	WG_STARTING,
	WG_RUNNING,
	WG_RESTARTING,
	WG_STOPPING,
	WG_ERROR,
} wg_state_t;

// UI thread only.
static gui_config_t *wg_cfg;
static lv_obj_t *wg_screen;
static lv_obj_t *wg_switch;
static lv_obj_t *wg_status_label;
static lv_obj_t *wg_path_label;

// Shared with the worker.
static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static wg_state_t state = WG_STOPPED;
static char state_error[192];
static bool stop_requested;
static pid_t helper_pid;
static char temp_config_path[256];

// UI thread only: the one joinable worker and its lifetime.
static pthread_t worker_tid;
static bool worker_live;

// UI thread only: paths and self identity, copied from host in init().
static char addon_dir[512];
static char config_path[WGCONF_PATH_MAX];
static char helper_path[512];

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static long long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void sleep_ms(int ms) {
	struct timespec ts;
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (long)(ms % 1000) * 1000000L;
	while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
	}
}

static bool stop_wanted(void) {
	pthread_mutex_lock(&state_lock);
	bool wanted = stop_requested;
	pthread_mutex_unlock(&state_lock);
	return wanted;
}

static wg_state_t get_state(void) {
	pthread_mutex_lock(&state_lock);
	wg_state_t s = state;
	pthread_mutex_unlock(&state_lock);
	return s;
}

// ---------------------------------------------------------------------------
// UI (UI thread only)
// ---------------------------------------------------------------------------

static void update_ui(void) {
	if (!wg_screen || !gui_obj_alive(wg_screen)) {
		return;
	}

	wg_state_t s;
	char reason[sizeof(state_error)];
	pthread_mutex_lock(&state_lock);
	s = state;
	snprintf(reason, sizeof(reason), "%s", state_error);
	pthread_mutex_unlock(&state_lock);

	if (wg_switch) {
		// Starting and Running are "on"; Stopped, Stopping and Error are off.
		// The switch is not checkable itself (settingsrow_switch changes it on
		// tap and fires VALUE_CHANGED), so this only reflects the real state.
		if (s == WG_STARTING || s == WG_RUNNING || s == WG_RESTARTING) {
			lv_obj_add_state(wg_switch, LV_STATE_CHECKED);
		} else {
			lv_obj_remove_state(wg_switch, LV_STATE_CHECKED);
		}
	}

	if (wg_status_label) {
		char line[256];
		switch (s) {
		case WG_STOPPED:
			snprintf(line, sizeof(line), "Stopped");
			break;
		case WG_STARTING:
			snprintf(line, sizeof(line), "Starting...");
			break;
		case WG_RESTARTING:
			snprintf(line, sizeof(line), "Restarting...");
			break;
		case WG_STOPPING:
			snprintf(line, sizeof(line), "Stopping...");
			break;
		case WG_RUNNING:
			snprintf(line, sizeof(line), "Running %s", WG_PROXY_ADDR);
			break;
		case WG_ERROR:
		default:
			snprintf(line, sizeof(line), "Error: %s", reason[0] ? reason : "unknown");
			break;
		}
		lv_label_set_text(wg_status_label, line);
	}
}

static void posted_update_cb(void *user) {
	(void)user;
	update_ui();
}

static void post_update(void) {
	// If the queue is full the screen still refreshes on SCREEN_LOADED; the
	// worker never blocks on the interface.
	(void)gui_post(posted_update_cb, NULL);
}

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;
	// Reopening the page shows the live state of the tunnel, which may have
	// been switched on before the page was left.
	update_ui();
}

// ---------------------------------------------------------------------------
// Process handling (worker thread)
// ---------------------------------------------------------------------------

// Waitpid wrapper that keeps trying on EINTR.
static pid_t waitpid_retry(pid_t pid, int *status, int options) {
	for (;;) {
		pid_t w = waitpid(pid, status, options);
		if (w < 0 && errno == EINTR) {
			continue;
		}
		return w;
	}
}

// Terminates a child that has NOT been reaped yet: SIGTERM, bounded wait,
// SIGKILL, then waitpid() until it is reaped. No zombies survive this.
static void terminate_child(pid_t pid) {
	if (pid <= 0) {
		return;
	}
	kill(pid, SIGTERM);
	long long until = now_ms() + WG_STOP_GRACE_MS;
	int status = 0;
	for (;;) {
		pid_t w = waitpid_retry(pid, &status, WNOHANG);
		if (w == pid) {
			return;
		}
		if (w < 0) {
			// ECHILD: somebody else reaped it (should not happen); nothing to
			// wait for and the pid must not be signalled again.
			return;
		}
		if (now_ms() >= until) {
			break;
		}
		sleep_ms(50);
	}
	kill(pid, SIGKILL);
	for (;;) {
		pid_t w = waitpid_retry(pid, &status, 0);
		if (w == pid) {
			return;
		}
		if (w < 0) {
			return;
		}
	}
}

static bool port_open(int port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		return false;
	}
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)port);
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	int flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0) {
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	}
	int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
	bool ok = false;
	if (rc == 0) {
		ok = true;
	} else if (errno == EINPROGRESS) {
		struct pollfd pfd;
		pfd.fd = fd;
		pfd.events = POLLOUT;
		pfd.revents = 0;
		if (poll(&pfd, 1, 100) > 0) {
			int soerr = 0;
			socklen_t len = sizeof(soerr);
			if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len) == 0 && soerr == 0) {
				ok = true;
			}
		}
	}
	close(fd);
	return ok;
}

static bool write_all(int fd, const char *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return false;
		}
		if (n == 0) {
			return false;
		}
		off += (size_t)n;
	}
	return true;
}

// Builds the tiny wireproxy wrapper config in a 0600 temp file. The keys stay
// in the user's wg0.conf, read by the helper through its WGConfig directive;
// the wrapper only names that file and the SOCKS5 listener.
static bool make_wrapper_config(char *path_out, size_t path_size, char *err, size_t err_size) {
	if (strchr(config_path, '\n') || strchr(config_path, '\r')) {
		snprintf(err, err_size, "bad config path");
		return false;
	}
	char tmp[] = "/tmp/wireguard-addon-XXXXXX";
	int fd = mkstemp(tmp);
	if (fd < 0) {
		snprintf(err, err_size, "cannot create proxy config");
		return false;
	}
	(void)fchmod(fd, 0600);
	char body[WGCONF_PATH_MAX + 96];
	int n = snprintf(body, sizeof(body), "WGConfig = %s\n[Socks5]\nBindAddress = %s\n", config_path, WG_PROXY_ADDR);
	bool ok = n > 0 && (size_t)n < sizeof(body);
	if (ok) {
		ok = write_all(fd, body, (size_t)n);
	}
	if (close(fd) != 0) {
		ok = false;
	}
	memset(body, 0, sizeof(body));
	if (!ok) {
		unlink(tmp);
		snprintf(err, err_size, "cannot write proxy config");
		return false;
	}
	if (strlen(tmp) >= path_size) {
		unlink(tmp);
		snprintf(err, err_size, "temp path too long");
		return false;
	}
	snprintf(path_out, path_size, "%s", tmp);
	return true;
}

// The board boots with lo down and no 127.0.0.1 address, so both the helper's
// SOCKS5 bind and the player's http_proxy connect to 127.0.0.1 would fail with
// "cannot assign requested address". Bring it up here (idempotent; a host with
// a working loopback is left alone without privileges).
static bool ensure_loopback(char *err, size_t err_size) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		snprintf(err, err_size, "loopback: %s", strerror(errno));
		return false;
	}
	bool ok = true;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, IFNAMSIZ, "lo");
	struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
	bool have = ioctl(fd, SIOCGIFADDR, &ifr) == 0 && sin->sin_family == AF_INET &&
				sin->sin_addr.s_addr == htonl(INADDR_LOOPBACK);
	if (!have) {
		memset(&ifr, 0, sizeof(ifr));
		snprintf(ifr.ifr_name, IFNAMSIZ, "lo");
		sin = (struct sockaddr_in *)&ifr.ifr_addr;
		sin->sin_family = AF_INET;
		sin->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (ioctl(fd, SIOCSIFADDR, &ifr) < 0) {
			ok = false;
		}
		memset(&ifr.ifr_netmask, 0, sizeof(ifr.ifr_netmask));
		struct sockaddr_in *mask = (struct sockaddr_in *)&ifr.ifr_netmask;
		mask->sin_family = AF_INET;
		mask->sin_addr.s_addr = htonl(0xff000000u);
		if (ok && ioctl(fd, SIOCSIFNETMASK, &ifr) < 0) {
			ok = false;
		}
	}
	if (ok) {
		memset(&ifr, 0, sizeof(ifr));
		snprintf(ifr.ifr_name, IFNAMSIZ, "lo");
		if (ioctl(fd, SIOCGIFFLAGS, &ifr) < 0) {
			ok = false;
		} else if (!(ifr.ifr_flags & IFF_UP)) {
			ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
			if (ioctl(fd, SIOCSIFFLAGS, &ifr) < 0) {
				ok = false;
			}
		}
	}
	if (!ok) {
		snprintf(err, err_size, "loopback: %s", strerror(errno));
	}
	close(fd);
	return ok;
}

// Spawns the helper with stdin/stdout/stderr on /dev/null: wireproxy's own
// errors can quote a malformed key, and that must never reach the player's log
// or the screen. Everything the user needs to act on is validated before the
// spawn and reported without secrets.
static pid_t spawn_helper(const char *helper, const char *config_file) {
	extern char **environ;

	char *argv[5];
	argv[0] = (char *)"wireproxy";
	argv[1] = (char *)"--config";
	argv[2] = (char *)config_file;
	argv[3] = (char *)"--silent";
	argv[4] = NULL;

	size_t env_count = 0;
	if (environ) {
		while (environ[env_count]) {
			env_count++;
		}
	}
	char **envp = calloc(env_count + 5, sizeof(char *));
	if (!envp) {
		return -1;
	}
	size_t j = 0;
	for (size_t i = 0; i < env_count; i++) {
		const char *e = environ[i];
		if (strncmp(e, "GOMAXPROCS=", 11) == 0 || strncmp(e, "GOGC=", 5) == 0 || strncmp(e, "GOMEMLIMIT=", 11) == 0 ||
			strncmp(e, "GODEBUG=", 8) == 0) {
			continue;
		}
		envp[j++] = environ[i];
	}
	envp[j++] = (char *)WG_HELPER_ENV_MAXPROCS;
	envp[j++] = (char *)WG_HELPER_ENV_GOGC;
	envp[j++] = (char *)WG_HELPER_ENV_MEMLIMIT;
	envp[j++] = (char *)WG_HELPER_ENV_GODEBUG;
	envp[j] = NULL;

	pid_t pid = fork();
	if (pid == 0) {
		// Only async-signal-safe calls between fork() and execve().
		// Die with the worker/player if the parent disappears (SIGKILL or a
		// crash): no orphan tunnel keeps holding port 1080 after a crash.
		prctl(PR_SET_PDEATHSIG, SIGTERM, 0, 0, 0);
		if (getppid() == 1) {
			_exit(127);
		}
		// Do not inherit a blocked signal mask from the worker thread.
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		for (int fd = 3; fd < 1024; fd++) {
			close(fd);
		}
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO) {
				close(devnull);
			}
		}
		execve(helper, argv, envp);
		_exit(127);
	}
	free(envp);
	if (pid < 0) {
		return -1;
	}
	return pid;
}

// Make the helper the first OOM victim. The board has 57 MiB of RAM; if memory
// ever runs out anyway, losing the tunnel (the worker already clears the proxy
// when the helper exits) is far better than the kernel killing the player
// process and rebooting the board.
static void prefer_helper_as_oom_victim(pid_t pid) {
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/oom_score_adj", (int)pid);
	int fd = open(path, O_WRONLY);
	if (fd >= 0) {
		static const char adj[] = "1000\n";
		ssize_t unused = write(fd, adj, sizeof(adj) - 1);
		(void)unused;
		close(fd);
	}
}

// ---------------------------------------------------------------------------
// Worker
// ---------------------------------------------------------------------------

static void forget_temp_path(const char *tmp) {
	if (!tmp) {
		return;
	}
	pthread_mutex_lock(&state_lock);
	if (strcmp(temp_config_path, tmp) == 0) {
		temp_config_path[0] = '\0';
	}
	pthread_mutex_unlock(&state_lock);
}

static void worker_finish(wg_state_t final_state, const char *reason) {
	pthread_mutex_lock(&state_lock);
	// Fail closed: the proxy must never stay pointing at a helper that is not
	// there.
	http_proxy_clear();
	helper_pid = 0;
	state = final_state;
	if (final_state == WG_ERROR) {
		snprintf(state_error, sizeof(state_error), "%s", reason && reason[0] ? reason : "unknown");
	} else {
		state_error[0] = '\0';
	}
	pthread_mutex_unlock(&state_lock);
	post_update();
}

// Enough memory for the helper and the rest of the board, judged from the
// kernel's own numbers (the 3.10 kernel has no MemAvailable). Cached pages are
// reclaimable by the kernel when the helper starts, so they count; when the
// kernel already squeezed the page cache (an OOM right before), they do not.
static bool memory_available_for_helper(void) {
	FILE *f = fopen("/proc/meminfo", "r");
	if (!f) {
		return true;
	}
	long free_kb = -1;
	long cached_kb = 0;
	char line[160];
	while (fgets(line, sizeof(line), f)) {
		long value = 0;
		if (sscanf(line, "MemFree: %ld kB", &value) == 1) {
			free_kb = value;
		} else if (sscanf(line, "Cached: %ld kB", &value) == 1) {
			cached_kb = value;
		}
	}
	fclose(f);
	if (free_kb < 0) {
		return true;
	}
	return (unsigned long)free_kb + (unsigned long)(cached_kb > 0 ? cached_kb : 0) >= WG_RESTART_MEM_KB;
}

// Waits in short pieces so a stop from the UI is seen promptly. Returns false
// when stop was requested during the wait.
static bool wait_cancelable(int ms) {
	long long until = now_ms() + ms;
	for (;;) {
		if (stop_wanted()) {
			return false;
		}
		long long left = until - now_ms();
		if (left <= 0) {
			return true;
		}
		sleep_ms(left > 100 ? 100 : (int)left);
	}
}

// Creates the wrapper config, spawns the helper and waits for its SOCKS5
// listener. On failure the child is terminated and reaped and the temp file
// removed. On success returns the pid and leaves it in helper_pid.
static pid_t start_helper(char *err, size_t err_size) {
	if (port_open(WG_PROXY_PORT)) {
		snprintf(err, err_size, "port 1080 is busy");
		return 0;
	}

	char tmp[sizeof(temp_config_path)];
	if (!make_wrapper_config(tmp, sizeof(tmp), err, err_size)) {
		return 0;
	}
	pthread_mutex_lock(&state_lock);
	snprintf(temp_config_path, sizeof(temp_config_path), "%s", tmp);
	pthread_mutex_unlock(&state_lock);

	if (stop_wanted()) {
		unlink(tmp);
		forget_temp_path(tmp);
		snprintf(err, err_size, "stopped");
		return 0;
	}

	pid_t pid = spawn_helper(helper_path, tmp);
	if (pid <= 0) {
		unlink(tmp);
		forget_temp_path(tmp);
		snprintf(err, err_size, "helper failed to start");
		return 0;
	}
	prefer_helper_as_oom_victim(pid);
	pthread_mutex_lock(&state_lock);
	helper_pid = pid;
	pthread_mutex_unlock(&state_lock);

	long long deadline = now_ms() + WG_START_TIMEOUT_MS;
	bool ready = false;
	for (;;) {
		if (stop_wanted()) {
			break;
		}
		int status = 0;
		pid_t w = waitpid_retry(pid, &status, WNOHANG);
		if (w == pid) {
			pthread_mutex_lock(&state_lock);
			if (helper_pid == pid) {
				helper_pid = 0;
			}
			pthread_mutex_unlock(&state_lock);
			unlink(tmp);
			forget_temp_path(tmp);
			snprintf(err, err_size, "helper exited");
			return 0;
		}
		if (port_open(WG_PROXY_PORT)) {
			ready = true;
			break;
		}
		if (now_ms() >= deadline) {
			break;
		}
		sleep_ms(WG_START_POLL_MS);
	}

	if (!ready) {
		bool cancelled = stop_wanted();
		terminate_child(pid);
		pthread_mutex_lock(&state_lock);
		if (helper_pid == pid) {
			helper_pid = 0;
		}
		pthread_mutex_unlock(&state_lock);
		unlink(tmp);
		forget_temp_path(tmp);
		snprintf(err, err_size, "%s", cancelled ? "stopped" : "helper timed out");
		return 0;
	}

	// The helper has parsed its config before binding the SOCKS5 listener, so
	// the wrapper file can go now. Keep the original wg0.conf untouched.
	unlink(tmp);
	forget_temp_path(tmp);
	return pid;
}

static void *worker_main(void *arg) {
	(void)arg;
	thread_signal_stack();

	char err[192];
	err[0] = '\0';

	// 1. Configuration (on the card, so on this thread).
	wg_conf_t conf;
	if (!wgconf_parse_file(config_path, &conf, err, sizeof(err))) {
		worker_finish(WG_ERROR, err[0] ? err : "invalid config");
		return NULL;
	}
	// Wipe the key material the validator read; the helper reads the file
	// itself.
	memset(&conf, 0, sizeof(conf));

	if (stop_wanted()) {
		worker_finish(WG_STOPPED, NULL);
		return NULL;
	}

	// 2. The helper has to be there and an executable file.
	if (access(helper_path, X_OK) != 0) {
		worker_finish(WG_ERROR, "helper not built (assets/bin/wireproxy)");
		return NULL;
	}

	// 2b. The helper binds 127.0.0.1:1080 and the player connects there; the
	// board's lo comes up without an address, so make it usable first.
	if (!ensure_loopback(err, sizeof(err))) {
		worker_finish(WG_ERROR, err[0] ? err : "loopback failed");
		return NULL;
	}

	int restarts = 0;
	for (;;) {
		if (stop_wanted()) {
			worker_finish(WG_STOPPED, NULL);
			return NULL;
		}
		if (!memory_available_for_helper()) {
			fprintf(stderr, "wireguard: not enough free memory for the helper\n");
			worker_finish(WG_ERROR, "not enough memory");
			return NULL;
		}

		// 4-6. Spawn the helper and wait for its SOCKS5 listener.
		err[0] = '\0';
		pid_t pid = start_helper(err, sizeof(err));
		if (pid <= 0) {
			if (stop_wanted()) {
				worker_finish(WG_STOPPED, NULL);
				return NULL;
			}
			fprintf(stderr, "wireguard: helper did not start: %s\n", err[0] ? err : "unknown");
			worker_finish(WG_ERROR, err[0] ? err : "helper failed to start");
			return NULL;
		}
		fprintf(stderr, "wireguard: helper started (pid %d)\n", (int)pid);

		// 7. Turn the player's proxy on, unless a stop raced us. The lock is
		// held across the check and http_proxy_set(), and stop takes the same
		// lock before clearing, so the two cannot invert.
		bool proxy_set = false;
		pthread_mutex_lock(&state_lock);
		if (!stop_requested) {
			if (http_proxy_set(WG_PROXY_URL) && http_proxy_active()) {
				state = WG_RUNNING;
				state_error[0] = '\0';
				proxy_set = true;
			} else {
				state = WG_ERROR;
				snprintf(state_error, sizeof(state_error), "proxy not accepted");
			}
		}
		pthread_mutex_unlock(&state_lock);
		if (!proxy_set) {
			bool cancelled = stop_wanted();
			terminate_child(pid);
			worker_finish(cancelled ? WG_STOPPED : WG_ERROR, cancelled ? NULL : "proxy not accepted");
			return NULL;
		}
		fprintf(stderr, "wireguard: proxy active via %s\n", WG_PROXY_ADDR);
		post_update();

		// 8. Monitor the helper until stop is asked for or it dies.
		long long started_ms = now_ms();
		char death[64] = "";
		for (;;) {
			if (stop_wanted()) {
				break;
			}
			int status = 0;
			pid_t w = waitpid_retry(pid, &status, WNOHANG);
			if (w == pid) {
				if (WIFSIGNALED(status)) {
					snprintf(death, sizeof(death), "helper killed by signal %d", WTERMSIG(status));
				} else if (WIFEXITED(status)) {
					snprintf(death, sizeof(death), "helper exited with status %d", WEXITSTATUS(status));
				} else {
					snprintf(death, sizeof(death), "helper exited");
				}
				break;
			}
			if (w < 0) {
				snprintf(death, sizeof(death), "helper lost");
				break;
			}
			sleep_ms(WG_MONITOR_POLL_MS);
		}

		if (!death[0]) {
			// 9. Stopped from the UI. http_proxy_clear() has already run there
			// while stop_requested was set, before this thread could reach
			// the SIGTERM; call it once more for the fail-closed guarantee and
			// then terminate and reap.
			pthread_mutex_lock(&state_lock);
			http_proxy_clear();
			pthread_mutex_unlock(&state_lock);
			terminate_child(pid);
			worker_finish(WG_STOPPED, NULL);
			return NULL;
		}

		// The helper died on its own (most often the OOM killer, which the
		// helper invites with oom_score_adj 1000). Fail closed first: the
		// proxy must never point at nothing.
		fprintf(stderr, "wireguard: %s\n", death);
		pthread_mutex_lock(&state_lock);
		http_proxy_clear();
		helper_pid = 0;
		if (!stop_requested) {
			state = WG_RESTARTING;
			state_error[0] = '\0';
		}
		pthread_mutex_unlock(&state_lock);
		post_update();

		if (stop_wanted()) {
			worker_finish(WG_STOPPED, NULL);
			return NULL;
		}
		if (now_ms() - started_ms >= WG_RESTART_STABLE_MS) {
			restarts = 0;
		}
		if (restarts >= WG_RESTART_MAX) {
			worker_finish(WG_ERROR, death);
			return NULL;
		}
		int delay = wg_restart_delay_ms[restarts++];
		fprintf(stderr, "wireguard: restarting helper in %d ms (attempt %d/%d)\n", delay, restarts, WG_RESTART_MAX);
		if (!wait_cancelable(delay)) {
			worker_finish(WG_STOPPED, NULL);
			return NULL;
		}
	}
}

// ---------------------------------------------------------------------------
// UI actions
// ---------------------------------------------------------------------------

static void join_worker_if_live(void) {
	if (!worker_live) {
		return;
	}
	pthread_t t = worker_tid;
	worker_live = false;
	pthread_join(t, NULL);
}

static void start_tunnel(void) {
	// A worker from a previous error may already have returned; join it before
	// reusing worker_tid.
	join_worker_if_live();

	if (!config_path[0] || !helper_path[0]) {
		pthread_mutex_lock(&state_lock);
		state = WG_ERROR;
		snprintf(state_error, sizeof(state_error), "not initialised");
		pthread_mutex_unlock(&state_lock);
		update_ui();
		return;
	}

	pthread_mutex_lock(&state_lock);
	stop_requested = false;
	state_error[0] = '\0';
	state = WG_STARTING;
	pthread_mutex_unlock(&state_lock);
	update_ui();

	worker_live = true;
	if (pthread_create(&worker_tid, NULL, worker_main, NULL) != 0) {
		worker_live = false;
		pthread_mutex_lock(&state_lock);
		state = WG_ERROR;
		snprintf(state_error, sizeof(state_error), "cannot start worker");
		pthread_mutex_unlock(&state_lock);
	}
	update_ui();
}

// Requests a stop on the UI thread: clear the proxy FIRST while holding the
// state lock (so the worker cannot set it again), then join the worker, which
// sends SIGTERM, waits, sends SIGKILL if needed and reaps the helper. Safe in
// every state; leaves no child or temp file behind.
static void stop_tunnel_ui(void) {
	pthread_mutex_lock(&state_lock);
	stop_requested = true;
	http_proxy_clear(); // FIRST, before any signal can go to the helper
	if (state == WG_STARTING || state == WG_RUNNING || state == WG_RESTARTING || state == WG_STOPPING) {
		state = WG_STOPPING;
	}
	pid_t leftover_pid = 0;
	pthread_mutex_unlock(&state_lock);
	update_ui();
	join_worker_if_live();

	char leftover_tmp[sizeof(temp_config_path)];
	pthread_mutex_lock(&state_lock);
	leftover_pid = helper_pid;
	helper_pid = 0;
	snprintf(leftover_tmp, sizeof(leftover_tmp), "%s", temp_config_path);
	temp_config_path[0] = '\0';
	if (state == WG_STOPPING || state == WG_STARTING || state == WG_RESTARTING) {
		state = WG_STOPPED;
		state_error[0] = '\0';
	}
	stop_requested = false;
	pthread_mutex_unlock(&state_lock);

	// Defensive: the worker always does both before exiting, but a stop() must
	// never leave a helper or a temp file behind even if something went wrong.
	if (leftover_pid > 0) {
		terminate_child(leftover_pid);
	}
	if (leftover_tmp[0]) {
		unlink(leftover_tmp);
	}
	update_ui();
}

static void toggle_cb(lv_event_t *e) {
	(void)e;
	if (!wg_switch) {
		return;
	}
	bool want_on = lv_obj_has_state(wg_switch, LV_STATE_CHECKED);
	wg_state_t s = get_state();

	if (want_on) {
		if (s == WG_STOPPED || s == WG_ERROR) {
			start_tunnel();
		} else {
			// Already starting/running: keep the switch showing that.
			update_ui();
		}
	} else {
		if (s == WG_STARTING || s == WG_RUNNING || s == WG_RESTARTING || s == WG_ERROR) {
			stop_tunnel_ui();
		} else {
			update_ui();
		}
	}
}

// ---------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------

lv_obj_t *wireguard_page_init(const sonix_addon_host_t *host) {
	if (!host || !host->dir || !host->sd_root || !host->cfg) {
		return NULL;
	}

	// Fresh state, even if a previous init()/stop() happened in this process.
	join_worker_if_live();
	pthread_mutex_lock(&state_lock);
	state = WG_STOPPED;
	state_error[0] = '\0';
	stop_requested = false;
	helper_pid = 0;
	temp_config_path[0] = '\0';
	pthread_mutex_unlock(&state_lock);

	wg_cfg = host->cfg;
	snprintf(addon_dir, sizeof(addon_dir), "%s", host->dir);
	snprintf(config_path, sizeof(config_path), "%s/%s", host->sd_root, WG_CONFIG_REL);
#ifdef HOST_BUILD
	// The simulator's card is the host filesystem and its helper is the host
	// build, not the MIPS binary that assets/bin carries for the device.
	snprintf(helper_path, sizeof(helper_path), "%s", WG_HELPER_HOST_PATH);
#else
	snprintf(helper_path, sizeof(helper_path), "%s/assets/bin/wireproxy", host->dir);
#endif

	wg_screen = lv_obj_create(NULL);
	lv_obj_t *page = settingsrow_page(wg_screen, wg_cfg, "WireGuard");

	settingsrow_toggle(page, "On / Off", &wg_switch, toggle_cb);

	settingsrow_heading(page, "Status");
	wg_status_label = lv_label_create(page);
	lv_label_set_long_mode(wg_status_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(wg_status_label, lv_pct(100));
	lv_obj_add_style(wg_status_label, &theme_style_text, 0);
	lv_obj_set_style_text_font(wg_status_label, &font_ui_22, 0);
	lv_label_set_text(wg_status_label, "Stopped");

	settingsrow_heading(page, "Config file");
	wg_path_label = lv_label_create(page);
	lv_label_set_long_mode(wg_path_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(wg_path_label, lv_pct(100));
	lv_obj_add_style(wg_path_label, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(wg_path_label, &font_ui_20, 0);
	lv_label_set_text(wg_path_label, config_path);

	lv_obj_t *note = lv_label_create(page);
	lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(note, lv_pct(100));
	lv_obj_add_style(note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(note, &font_ui_18, 0);
	lv_label_set_text(note, "Proxy socks5://127.0.0.1:1080. The tunnel stays on when you leave this page.");

	lv_obj_add_event_cb(wg_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);

	update_ui();
	return wg_screen;
}

bool wireguard_stop(void) {
	// stop() is the card-leaving / player-exit path: clear the proxy first and
	// bring the helper down. The page being hidden does NOT call this -- the
	// tunnel must survive leaving the page (no "unload": "leave").
	stop_tunnel_ui();

	pthread_mutex_lock(&state_lock);
	state = WG_STOPPED;
	state_error[0] = '\0';
	stop_requested = false;
	pthread_mutex_unlock(&state_lock);

	// Forget every widget pointer; the shell deletes the screen after stop().
	wg_screen = NULL;
	wg_switch = NULL;
	wg_status_label = NULL;
	wg_path_label = NULL;
	wg_cfg = NULL;
	addon_dir[0] = '\0';
	config_path[0] = '\0';
	helper_path[0] = '\0';
	return true;
}
