// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// addon entry for the Ribbon Arcade hub and its six games.  The hub screen is
// created in init(); game screens are created lazily by arcade_shell_create and
// registered with sonix_addon_own_screen as they are born.
#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/arcade/arcade_compat.h"
#include "src/gui/arcade/arcade_config.h"
#include "src/gui/arcade/arcade_scene.h"
#include "src/gui/arcade/arcade_shell.h"
#include "src/gui/arcade/arcade_sfx.h"
#include "src/gui/arcade/game_prism.h"
#include "src/gui/arcade/game_ribbondrop.h"
#include "src/gui/arcade/game_word.h"
#include "src/gui/arcade/gameshub.h"

static lv_obj_t *hub_screen;

static lv_obj_t *arcade_addon_init(const sonix_addon_host_t *host) {
	if (!host || !host->id || !host->dir || !host->cfg) {
		return NULL;
	}
	arcade_compat_set_paths(host->id, host->dir);
	arcade_config_init(host->dir);

	hub_screen = lv_obj_create(NULL);
	if (!hub_screen) {
		return NULL;
	}
	games_screen = hub_screen;
	arcade_register_screen(hub_screen);
	gameshub_init(host->cfg);
	return hub_screen;
}

static bool arcade_addon_stop(void) {
	// The shell has already moved away from any game screen, so the games'
	// SCREEN_UNLOADED handlers stopped their timers and freed their caches.
	// Do the remaining teardown here: reset the game statics, join the SFX
	// mixer thread, delete the shell timers and free the shell/framebuffer
	// allocations.  The player deletes the LVGL screens after this returns.
	arcade_sfx_shutdown();
	game_blockmosaic_shutdown();
	game_breakwater_shutdown();
	game_towerblast_shutdown();
	game_prism_shutdown();
	game_ribbondrop_shutdown();
	game_word_shutdown();
	arcade_shell_shutdown();
	gameshub_shutdown();
	arcade_scene_release_all();
	hub_screen = NULL;
	games_screen = NULL;
	return true;
}

static const sonix_addon_t arcade = {
	.api = SONIX_ADDON_API,
	.title = "Arcade",
	.init = arcade_addon_init,
};

static const sonix_addon_stop_t arcade_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = arcade_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &arcade : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &arcade_lifecycle : NULL;
}
