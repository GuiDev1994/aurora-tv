#include "shortcuts.h"

#include "i18n.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Windows virtual-key codes (stream/input/vk.h), kept literal so util does not depend on stream. */
#define SK_LSHIFT 0xA0
#define SK_LCONTROL 0xA2
#define SK_LMENU 0xA4
#define SK_LWIN 0x5B

#define KEY(vk, name) {vk, name, false}

static const shortcut_key_t keys[] = {
        {SK_LCONTROL, "Ctrl", true},
        {SK_LSHIFT, "Shift", true},
        {SK_LMENU, "Alt", true},
        {SK_LWIN, "Win", true},
        KEY(0x1B, "Esc"), KEY(0x09, "Tab"), KEY(0x0D, "Enter"), KEY(0x20, "Space"),
        KEY(0x08, "Backspace"), KEY(0x2E, "Delete"), KEY(0x2D, "Insert"), KEY(0x2C, "PrtSc"),
        KEY(0x24, "Home"), KEY(0x23, "End"), KEY(0x21, "PgUp"), KEY(0x22, "PgDn"),
        KEY(0x26, "Up"), KEY(0x28, "Down"), KEY(0x25, "Left"), KEY(0x27, "Right"),
        KEY('A', "A"), KEY('B', "B"), KEY('C', "C"), KEY('D', "D"), KEY('E', "E"), KEY('F', "F"),
        KEY('G', "G"), KEY('H', "H"), KEY('I', "I"), KEY('J', "J"), KEY('K', "K"), KEY('L', "L"),
        KEY('M', "M"), KEY('N', "N"), KEY('O', "O"), KEY('P', "P"), KEY('Q', "Q"), KEY('R', "R"),
        KEY('S', "S"), KEY('T', "T"), KEY('U', "U"), KEY('V', "V"), KEY('W', "W"), KEY('X', "X"),
        KEY('Y', "Y"), KEY('Z', "Z"),
        KEY('0', "0"), KEY('1', "1"), KEY('2', "2"), KEY('3', "3"), KEY('4', "4"),
        KEY('5', "5"), KEY('6', "6"), KEY('7', "7"), KEY('8', "8"), KEY('9', "9"),
        KEY(0x70, "F1"), KEY(0x71, "F2"), KEY(0x72, "F3"), KEY(0x73, "F4"),
        KEY(0x74, "F5"), KEY(0x75, "F6"), KEY(0x76, "F7"), KEY(0x77, "F8"),
        KEY(0x78, "F9"), KEY(0x79, "F10"), KEY(0x7A, "F11"), KEY(0x7B, "F12"),
};

static const shortcut_t builtins[] = {
        {translatable("Task Manager"), {SK_LCONTROL, SK_LSHIFT, 0x1B}, 3},
        {translatable("Switch window"), {SK_LMENU, 0x09}, 2},
        {translatable("Close window"), {SK_LMENU, 0x73}, 2},
        {translatable("Start menu"), {SK_LWIN}, 1},
        {translatable("Show desktop"), {SK_LWIN, 'D'}, 2},
        {translatable("Game Bar"), {SK_LWIN, 'G'}, 2},
        {translatable("Record that"), {SK_LWIN, SK_LMENU, 'G'}, 3},
        {translatable("Screenshot"), {SK_LWIN, SK_LMENU, 0x2C}, 3},
};

const shortcut_key_t *shortcut_keys(size_t *count) {
    *count = sizeof(keys) / sizeof(keys[0]);
    return keys;
}

const shortcut_key_t *shortcut_key_by_vk(short vk) {
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (keys[i].vk == vk) {
            return &keys[i];
        }
    }
    return NULL;
}

bool shortcut_key_is_modifier(short vk) {
    const shortcut_key_t *key = shortcut_key_by_vk(vk);
    return key != NULL && key->modifier;
}

const shortcut_t *shortcut_builtins(size_t *count) {
    *count = sizeof(builtins) / sizeof(builtins[0]);
    return builtins;
}

static int modifier_rank(short vk) {
    switch (vk) {
        case SK_LCONTROL:
            return 0;
        case SK_LSHIFT:
            return 1;
        case SK_LMENU:
            return 2;
        case SK_LWIN:
            return 3;
        default:
            return 4;
    }
}

void shortcut_sort_keys(shortcut_t *shortcut) {
    /* Stable insertion sort: at most four keys. */
    for (int i = 1; i < shortcut->key_count; i++) {
        short key = shortcut->keys[i];
        int j = i - 1;
        while (j >= 0 && modifier_rank(shortcut->keys[j]) > modifier_rank(key)) {
            shortcut->keys[j + 1] = shortcut->keys[j];
            j--;
        }
        shortcut->keys[j + 1] = key;
    }
}

void shortcut_chord_text(const shortcut_t *shortcut, char *buf, size_t size) {
    if (size == 0) {
        return;
    }
    buf[0] = '\0';
    size_t len = 0;
    for (int i = 0; i < shortcut->key_count && len < size; i++) {
        const shortcut_key_t *key = shortcut_key_by_vk(shortcut->keys[i]);
        int n = snprintf(buf + len, size - len, "%s%s", i > 0 ? " + " : "", key ? key->name : "?");
        if (n < 0) {
            break;
        }
        len += (size_t) n;
    }
}

static const shortcut_key_t *key_by_name(const char *name, size_t len) {
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (strlen(keys[i].name) == len && strncasecmp(keys[i].name, name, len) == 0) {
            return &keys[i];
        }
    }
    return NULL;
}

bool shortcut_parse(shortcut_t *out, const char *value) {
    memset(out, 0, sizeof(*out));
    if (value == NULL) {
        return false;
    }
    const char *sep = strchr(value, '|');
    const char *chord = value;
    if (sep != NULL) {
        size_t name_len = (size_t) (sep - value);
        if (name_len >= SHORTCUT_NAME_MAX) {
            name_len = SHORTCUT_NAME_MAX - 1;
        }
        memcpy(out->name, value, name_len);
        out->name[name_len] = '\0';
        chord = sep + 1;
    }
    const char *p = chord;
    while (*p != '\0') {
        while (*p == ' ' || *p == '+') {
            p++;
        }
        const char *start = p;
        while (*p != '\0' && *p != '+' && *p != ' ') {
            p++;
        }
        if (p == start) {
            continue;
        }
        const shortcut_key_t *key = key_by_name(start, (size_t) (p - start));
        if (key == NULL || out->key_count >= SHORTCUT_MAX_KEYS) {
            return false;
        }
        for (int i = 0; i < out->key_count; i++) {
            if (out->keys[i] == key->vk) {
                key = NULL;
                break;
            }
        }
        if (key != NULL) {
            out->keys[out->key_count++] = key->vk;
        }
    }
    if (out->key_count == 0) {
        return false;
    }
    shortcut_sort_keys(out);
    if (out->name[0] == '\0') {
        shortcut_chord_text(out, out->name, sizeof(out->name));
    }
    return true;
}

void shortcut_format(const shortcut_t *shortcut, char *buf, size_t size) {
    if (size == 0) {
        return;
    }
    size_t len = 0;
    for (const char *c = shortcut->name; *c != '\0' && len + 1 < size; c++) {
        if (*c != '|' && *c != ';' && *c != '\n' && *c != '\r') {
            buf[len++] = *c;
        }
    }
    buf[len] = '\0';
    for (int i = 0; i < shortcut->key_count && len < size; i++) {
        const shortcut_key_t *key = shortcut_key_by_vk(shortcut->keys[i]);
        if (key == NULL) {
            continue;
        }
        int n = snprintf(buf + len, size - len, "%s%s", i > 0 ? "+" : "|", key->name);
        if (n < 0) {
            break;
        }
        len += (size_t) n;
    }
}
