#pragma once

#include <stdbool.h>
#include <stddef.h>

/**
 * Keyboard shortcuts sent to the PC from the stream menu: a fixed list of Windows shortcuts
 * plus the user's own, stored in aurora.ini as `[shortcuts] shortcutN = Name|CTRL+SHIFT+ESC`.
 * Keys are Windows virtual-key codes, the same ones the stream sends for a keyboard.
 */

#define SHORTCUT_MAX_KEYS 4
#define SHORTCUT_NAME_MAX 48
#define SHORTCUTS_CUSTOM_MAX 16

typedef struct shortcut_t {
    /** English msgid for a built-in (show it through locstr), the user's own text otherwise. */
    char name[SHORTCUT_NAME_MAX];
    short keys[SHORTCUT_MAX_KEYS];
    int key_count;
} shortcut_t;

typedef struct shortcut_key_t {
    short vk;
    /** Name in aurora.ini and on the key cap. */
    const char *name;
    bool modifier;
} shortcut_key_t;

/** Keys the shortcut editor offers, modifiers first. */
const shortcut_key_t *shortcut_keys(size_t *count);

const shortcut_key_t *shortcut_key_by_vk(short vk);

bool shortcut_key_is_modifier(short vk);

/** Built-in Windows shortcuts (Task Manager, Switch window, ...). */
const shortcut_t *shortcut_builtins(size_t *count);

/** Modifiers first (Ctrl, Shift, Alt, Win), then the rest in the order they were picked. */
void shortcut_sort_keys(shortcut_t *shortcut);

/** "Ctrl + Shift + Esc". */
void shortcut_chord_text(const shortcut_t *shortcut, char *buf, size_t size);

/** Parses "Name|CTRL+SHIFT+ESC". An empty name takes the chord text. */
bool shortcut_parse(shortcut_t *out, const char *value);

/** The aurora.ini form of a shortcut; '|' and ';' are dropped from the name. */
void shortcut_format(const shortcut_t *shortcut, char *buf, size_t size);
