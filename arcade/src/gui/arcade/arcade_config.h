// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// replaces the player's config_get/config_set/config_save calls with common/store
// in <card>/Addons/arcade/settings.ini.  Word's small counters are packed into
// one value so the whole addon fits common/store's STORE_KEYS (32) limit.
#ifndef ARCADE_CONFIG_H
#define ARCADE_CONFIG_H

#include <stdbool.h>

void arcade_config_init(const char *addon_dir);

const char *arcade_cfg_get(const char *section, const char *key, const char *fallback);
int arcade_cfg_get_int(const char *section, const char *key, int fallback);
bool arcade_cfg_get_bool(const char *section, const char *key, bool fallback);

void arcade_cfg_set(const char *section, const char *key, const char *value);
void arcade_cfg_set_int(const char *section, const char *key, long value);
void arcade_cfg_set_bool(const char *section, const char *key, bool value);
void arcade_cfg_save(void);

#endif // ARCADE_CONFIG_H
