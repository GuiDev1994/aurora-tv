#pragma once

#include <stdbool.h>

/**
 * webOS Game picture/sound + Instant Game Response (app path; not HDMI ALLM).
 * Only works on webosbrew-rooted TVs via Homebrew Channel exec + luna-send.
 * See docs/superpowers/specs/2026-08-16-webos-game-mode-design.md
 */

bool webos_game_mode_is_rooted(void);

typedef struct webos_game_mode_state webos_game_mode_state_t;

/** Apply Game picture/sound. NULL if nothing applied. Connecting UI is SDR — hdrGame is applied later via on_hdr. */
webos_game_mode_state_t *webos_game_mode_enter(bool hdr);

/** Switch to hdrGame once the host enables HDR. */
void webos_game_mode_on_hdr(webos_game_mode_state_t *state, bool hdr);

/** Restore settings changed by enter; frees state. Safe with NULL. */
void webos_game_mode_restore(webos_game_mode_state_t *state);

/** Rooted luna read of a settingsservice key ("config" reads configs). Caller frees; NULL on failure. */
char *webos_tv_setting_get(const char *category, const char *key);

/** Rooted luna write of a settingsservice key. */
bool webos_tv_setting_set(const char *category, const char *key, const char *value);
