/*
 * Full-size on-screen keyboard layouts: function row, main block, navigation cluster, arrows
 * and numeric keypad, in a US (ANSI) or a Brazilian ABNT2 layout.
 *
 * Tables from ProsperoLight's moonlight_stream_keyboard.hpp
 * (Copyright (C) 2026 BlackBearReloaded, GPL-3.0-or-later), converted to C.
 *
 * Keys are sent as the Windows virtual key of the same physical position on a US keyboard
 * (the host turns it into a scan code), so the PC's own layout decides the character, as with
 * a USB keyboard: pick the layout the PC uses. ABNT2's own keys (\| left of Z, /? left of the
 * right Shift and the keypad's extra separator) have no US position and are sent
 * non-normalized, so the PC maps them with its layout.
 */
#pragma once

#include <stdint.h>

typedef enum {
    KBD_ACT_KEY,    /* sent as is, with any latched modifiers */
    KBD_ACT_LETTER, /* as key; Caps Lock swaps its label like Shift does */
    KBD_ACT_SHIFT,  /* modifiers latch for the next key */
    KBD_ACT_CAPS,   /* Caps Lock: sent to the PC, also swaps letter labels */
    KBD_ACT_CTRL,
    KBD_ACT_ALT,
    KBD_ACT_ALTGR,
    KBD_ACT_WIN,
    KBD_ACT_CLOSE,
} soft_kbd_action_t;

#define SOFT_KBD_NON_NORMALIZED 0x01u

typedef struct {
    const char *normal;  /* UTF-8 cap label */
    const char *shifted; /* with Shift (letters: also with Caps Lock) */
    uint16_t virtual_key;
    uint8_t flags;
    uint8_t action;      /* soft_kbd_action_t */
    uint8_t row;
    uint8_t x;           /* left edge, in quarters of a key */
    uint8_t width;       /* in quarters of a key */
} soft_kbd_key_t;

static const soft_kbd_key_t soft_kbd_us_keys[] = {
    {"Esc", "Esc", 0x1b, 0, KBD_ACT_KEY, 0, 0, 4},
    {"F1", "F1", 0x70, 0, KBD_ACT_KEY, 0, 8, 4},
    {"F2", "F2", 0x71, 0, KBD_ACT_KEY, 0, 12, 4},
    {"F3", "F3", 0x72, 0, KBD_ACT_KEY, 0, 16, 4},
    {"F4", "F4", 0x73, 0, KBD_ACT_KEY, 0, 20, 4},
    {"F5", "F5", 0x74, 0, KBD_ACT_KEY, 0, 26, 4},
    {"F6", "F6", 0x75, 0, KBD_ACT_KEY, 0, 30, 4},
    {"F7", "F7", 0x76, 0, KBD_ACT_KEY, 0, 34, 4},
    {"F8", "F8", 0x77, 0, KBD_ACT_KEY, 0, 38, 4},
    {"F9", "F9", 0x78, 0, KBD_ACT_KEY, 0, 44, 4},
    {"F10", "F10", 0x79, 0, KBD_ACT_KEY, 0, 48, 4},
    {"F11", "F11", 0x7a, 0, KBD_ACT_KEY, 0, 52, 4},
    {"F12", "F12", 0x7b, 0, KBD_ACT_KEY, 0, 56, 4},
    {"PrtSc", "PrtSc", 0x2c, 0, KBD_ACT_KEY, 0, 62, 4},
    {"ScrLk", "ScrLk", 0x91, 0, KBD_ACT_KEY, 0, 66, 4},
    {"Pause", "Pause", 0x13, 0, KBD_ACT_KEY, 0, 70, 4},
    {"Close", "Close", 0x00, 0, KBD_ACT_CLOSE, 0, 76, 16},
    {"`", "~", 0xc0, 0, KBD_ACT_KEY, 1, 0, 4},
    {"1", "!", 0x31, 0, KBD_ACT_KEY, 1, 4, 4},
    {"2", "@", 0x32, 0, KBD_ACT_KEY, 1, 8, 4},
    {"3", "#", 0x33, 0, KBD_ACT_KEY, 1, 12, 4},
    {"4", "$", 0x34, 0, KBD_ACT_KEY, 1, 16, 4},
    {"5", "%", 0x35, 0, KBD_ACT_KEY, 1, 20, 4},
    {"6", "^", 0x36, 0, KBD_ACT_KEY, 1, 24, 4},
    {"7", "&", 0x37, 0, KBD_ACT_KEY, 1, 28, 4},
    {"8", "*", 0x38, 0, KBD_ACT_KEY, 1, 32, 4},
    {"9", "(", 0x39, 0, KBD_ACT_KEY, 1, 36, 4},
    {"0", ")", 0x30, 0, KBD_ACT_KEY, 1, 40, 4},
    {"-", "_", 0xbd, 0, KBD_ACT_KEY, 1, 44, 4},
    {"=", "+", 0xbb, 0, KBD_ACT_KEY, 1, 48, 4},
    {"Bksp", "Bksp", 0x08, 0, KBD_ACT_KEY, 1, 52, 8},
    {"Ins", "Ins", 0x2d, 0, KBD_ACT_KEY, 1, 62, 4},
    {"Home", "Home", 0x24, 0, KBD_ACT_KEY, 1, 66, 4},
    {"PgUp", "PgUp", 0x21, 0, KBD_ACT_KEY, 1, 70, 4},
    {"NumLk", "NumLk", 0x90, 0, KBD_ACT_KEY, 1, 76, 4},
    {"/", "/", 0x6f, 0, KBD_ACT_KEY, 1, 80, 4},
    {"*", "*", 0x6a, 0, KBD_ACT_KEY, 1, 84, 4},
    {"-", "-", 0x6d, 0, KBD_ACT_KEY, 1, 88, 4},
    {"Tab", "Tab", 0x09, 0, KBD_ACT_KEY, 2, 0, 6},
    {"q", "Q", 0x51, 0, KBD_ACT_LETTER, 2, 6, 4},
    {"w", "W", 0x57, 0, KBD_ACT_LETTER, 2, 10, 4},
    {"e", "E", 0x45, 0, KBD_ACT_LETTER, 2, 14, 4},
    {"r", "R", 0x52, 0, KBD_ACT_LETTER, 2, 18, 4},
    {"t", "T", 0x54, 0, KBD_ACT_LETTER, 2, 22, 4},
    {"y", "Y", 0x59, 0, KBD_ACT_LETTER, 2, 26, 4},
    {"u", "U", 0x55, 0, KBD_ACT_LETTER, 2, 30, 4},
    {"i", "I", 0x49, 0, KBD_ACT_LETTER, 2, 34, 4},
    {"o", "O", 0x4f, 0, KBD_ACT_LETTER, 2, 38, 4},
    {"p", "P", 0x50, 0, KBD_ACT_LETTER, 2, 42, 4},
    {"[", "{", 0xdb, 0, KBD_ACT_KEY, 2, 46, 4},
    {"]", "}", 0xdd, 0, KBD_ACT_KEY, 2, 50, 4},
    {"\\", "|", 0xdc, 0, KBD_ACT_KEY, 2, 54, 6},
    {"Del", "Del", 0x2e, 0, KBD_ACT_KEY, 2, 62, 4},
    {"End", "End", 0x23, 0, KBD_ACT_KEY, 2, 66, 4},
    {"PgDn", "PgDn", 0x22, 0, KBD_ACT_KEY, 2, 70, 4},
    {"7", "7", 0x67, 0, KBD_ACT_KEY, 2, 76, 4},
    {"8", "8", 0x68, 0, KBD_ACT_KEY, 2, 80, 4},
    {"9", "9", 0x69, 0, KBD_ACT_KEY, 2, 84, 4},
    {"+", "+", 0x6b, 0, KBD_ACT_KEY, 2, 88, 4},
    {"Caps", "Caps", 0x14, 0, KBD_ACT_CAPS, 3, 0, 7},
    {"a", "A", 0x41, 0, KBD_ACT_LETTER, 3, 7, 4},
    {"s", "S", 0x53, 0, KBD_ACT_LETTER, 3, 11, 4},
    {"d", "D", 0x44, 0, KBD_ACT_LETTER, 3, 15, 4},
    {"f", "F", 0x46, 0, KBD_ACT_LETTER, 3, 19, 4},
    {"g", "G", 0x47, 0, KBD_ACT_LETTER, 3, 23, 4},
    {"h", "H", 0x48, 0, KBD_ACT_LETTER, 3, 27, 4},
    {"j", "J", 0x4a, 0, KBD_ACT_LETTER, 3, 31, 4},
    {"k", "K", 0x4b, 0, KBD_ACT_LETTER, 3, 35, 4},
    {"l", "L", 0x4c, 0, KBD_ACT_LETTER, 3, 39, 4},
    {";", ":", 0xba, 0, KBD_ACT_KEY, 3, 43, 4},
    {"'", "\"", 0xde, 0, KBD_ACT_KEY, 3, 47, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 3, 51, 9},
    {"4", "4", 0x64, 0, KBD_ACT_KEY, 3, 76, 4},
    {"5", "5", 0x65, 0, KBD_ACT_KEY, 3, 80, 4},
    {"6", "6", 0x66, 0, KBD_ACT_KEY, 3, 84, 4},
    {"Shift", "Shift", 0xa0, 0, KBD_ACT_SHIFT, 4, 0, 9},
    {"z", "Z", 0x5a, 0, KBD_ACT_LETTER, 4, 9, 4},
    {"x", "X", 0x58, 0, KBD_ACT_LETTER, 4, 13, 4},
    {"c", "C", 0x43, 0, KBD_ACT_LETTER, 4, 17, 4},
    {"v", "V", 0x56, 0, KBD_ACT_LETTER, 4, 21, 4},
    {"b", "B", 0x42, 0, KBD_ACT_LETTER, 4, 25, 4},
    {"n", "N", 0x4e, 0, KBD_ACT_LETTER, 4, 29, 4},
    {"m", "M", 0x4d, 0, KBD_ACT_LETTER, 4, 33, 4},
    {",", "<", 0xbc, 0, KBD_ACT_KEY, 4, 37, 4},
    {".", ">", 0xbe, 0, KBD_ACT_KEY, 4, 41, 4},
    {"/", "?", 0xbf, 0, KBD_ACT_KEY, 4, 45, 4},
    {"Shift", "Shift", 0xa0, 0, KBD_ACT_SHIFT, 4, 49, 11},
    {"\xe2\x86\x91", "\xe2\x86\x91", 0x26, 0, KBD_ACT_KEY, 4, 66, 4},
    {"1", "1", 0x61, 0, KBD_ACT_KEY, 4, 76, 4},
    {"2", "2", 0x62, 0, KBD_ACT_KEY, 4, 80, 4},
    {"3", "3", 0x63, 0, KBD_ACT_KEY, 4, 84, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 4, 88, 4},
    {"Ctrl", "Ctrl", 0xa2, 0, KBD_ACT_CTRL, 5, 0, 5},
    {"Win", "Win", 0x5b, 0, KBD_ACT_WIN, 5, 5, 5},
    {"Alt", "Alt", 0xa4, 0, KBD_ACT_ALT, 5, 10, 5},
    {"Space", "Space", 0x20, 0, KBD_ACT_KEY, 5, 15, 30},
    {"Alt", "Alt", 0xa4, 0, KBD_ACT_ALT, 5, 45, 5},
    {"Menu", "Menu", 0x5d, 0, KBD_ACT_KEY, 5, 50, 5},
    {"Ctrl", "Ctrl", 0xa2, 0, KBD_ACT_CTRL, 5, 55, 5},
    {"\xe2\x86\x90", "\xe2\x86\x90", 0x25, 0, KBD_ACT_KEY, 5, 62, 4},
    {"\xe2\x86\x93", "\xe2\x86\x93", 0x28, 0, KBD_ACT_KEY, 5, 66, 4},
    {"\xe2\x86\x92", "\xe2\x86\x92", 0x27, 0, KBD_ACT_KEY, 5, 70, 4},
    {"0", "0", 0x60, 0, KBD_ACT_KEY, 5, 76, 8},
    {".", ".", 0x6e, 0, KBD_ACT_KEY, 5, 84, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 5, 88, 4},
};
static const uint8_t soft_kbd_us_rows[] = {0, 17, 38, 59, 75, 92, 105};
static const soft_kbd_key_t soft_kbd_abnt2_keys[] = {
    {"Esc", "Esc", 0x1b, 0, KBD_ACT_KEY, 0, 0, 4},
    {"F1", "F1", 0x70, 0, KBD_ACT_KEY, 0, 8, 4},
    {"F2", "F2", 0x71, 0, KBD_ACT_KEY, 0, 12, 4},
    {"F3", "F3", 0x72, 0, KBD_ACT_KEY, 0, 16, 4},
    {"F4", "F4", 0x73, 0, KBD_ACT_KEY, 0, 20, 4},
    {"F5", "F5", 0x74, 0, KBD_ACT_KEY, 0, 26, 4},
    {"F6", "F6", 0x75, 0, KBD_ACT_KEY, 0, 30, 4},
    {"F7", "F7", 0x76, 0, KBD_ACT_KEY, 0, 34, 4},
    {"F8", "F8", 0x77, 0, KBD_ACT_KEY, 0, 38, 4},
    {"F9", "F9", 0x78, 0, KBD_ACT_KEY, 0, 44, 4},
    {"F10", "F10", 0x79, 0, KBD_ACT_KEY, 0, 48, 4},
    {"F11", "F11", 0x7a, 0, KBD_ACT_KEY, 0, 52, 4},
    {"F12", "F12", 0x7b, 0, KBD_ACT_KEY, 0, 56, 4},
    {"PrtSc", "PrtSc", 0x2c, 0, KBD_ACT_KEY, 0, 62, 4},
    {"ScrLk", "ScrLk", 0x91, 0, KBD_ACT_KEY, 0, 66, 4},
    {"Pause", "Pause", 0x13, 0, KBD_ACT_KEY, 0, 70, 4},
    {"Close", "Close", 0x00, 0, KBD_ACT_CLOSE, 0, 76, 16},
    {"'", "\"", 0xc0, 0, KBD_ACT_KEY, 1, 0, 4},
    {"1", "!", 0x31, 0, KBD_ACT_KEY, 1, 4, 4},
    {"2", "@", 0x32, 0, KBD_ACT_KEY, 1, 8, 4},
    {"3", "#", 0x33, 0, KBD_ACT_KEY, 1, 12, 4},
    {"4", "$", 0x34, 0, KBD_ACT_KEY, 1, 16, 4},
    {"5", "%", 0x35, 0, KBD_ACT_KEY, 1, 20, 4},
    {"6", "\xc2\xa8", 0x36, 0, KBD_ACT_KEY, 1, 24, 4},
    {"7", "&", 0x37, 0, KBD_ACT_KEY, 1, 28, 4},
    {"8", "*", 0x38, 0, KBD_ACT_KEY, 1, 32, 4},
    {"9", "(", 0x39, 0, KBD_ACT_KEY, 1, 36, 4},
    {"0", ")", 0x30, 0, KBD_ACT_KEY, 1, 40, 4},
    {"-", "_", 0xbd, 0, KBD_ACT_KEY, 1, 44, 4},
    {"=", "+", 0xbb, 0, KBD_ACT_KEY, 1, 48, 4},
    {"Bksp", "Bksp", 0x08, 0, KBD_ACT_KEY, 1, 52, 8},
    {"Ins", "Ins", 0x2d, 0, KBD_ACT_KEY, 1, 62, 4},
    {"Home", "Home", 0x24, 0, KBD_ACT_KEY, 1, 66, 4},
    {"PgUp", "PgUp", 0x21, 0, KBD_ACT_KEY, 1, 70, 4},
    {"NumLk", "NumLk", 0x90, 0, KBD_ACT_KEY, 1, 76, 4},
    {"/", "/", 0x6f, 0, KBD_ACT_KEY, 1, 80, 4},
    {"*", "*", 0x6a, 0, KBD_ACT_KEY, 1, 84, 4},
    {"-", "-", 0x6d, 0, KBD_ACT_KEY, 1, 88, 4},
    {"Tab", "Tab", 0x09, 0, KBD_ACT_KEY, 2, 0, 6},
    {"q", "Q", 0x51, 0, KBD_ACT_LETTER, 2, 6, 4},
    {"w", "W", 0x57, 0, KBD_ACT_LETTER, 2, 10, 4},
    {"e", "E", 0x45, 0, KBD_ACT_LETTER, 2, 14, 4},
    {"r", "R", 0x52, 0, KBD_ACT_LETTER, 2, 18, 4},
    {"t", "T", 0x54, 0, KBD_ACT_LETTER, 2, 22, 4},
    {"y", "Y", 0x59, 0, KBD_ACT_LETTER, 2, 26, 4},
    {"u", "U", 0x55, 0, KBD_ACT_LETTER, 2, 30, 4},
    {"i", "I", 0x49, 0, KBD_ACT_LETTER, 2, 34, 4},
    {"o", "O", 0x4f, 0, KBD_ACT_LETTER, 2, 38, 4},
    {"p", "P", 0x50, 0, KBD_ACT_LETTER, 2, 42, 4},
    {"\xc2\xb4", "`", 0xdb, 0, KBD_ACT_KEY, 2, 46, 4},
    {"[", "{", 0xdd, 0, KBD_ACT_KEY, 2, 50, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 2, 54, 6},
    {"Del", "Del", 0x2e, 0, KBD_ACT_KEY, 2, 62, 4},
    {"End", "End", 0x23, 0, KBD_ACT_KEY, 2, 66, 4},
    {"PgDn", "PgDn", 0x22, 0, KBD_ACT_KEY, 2, 70, 4},
    {"7", "7", 0x67, 0, KBD_ACT_KEY, 2, 76, 4},
    {"8", "8", 0x68, 0, KBD_ACT_KEY, 2, 80, 4},
    {"9", "9", 0x69, 0, KBD_ACT_KEY, 2, 84, 4},
    {"+", "+", 0x6b, 0, KBD_ACT_KEY, 2, 88, 4},
    {"Caps", "Caps", 0x14, 0, KBD_ACT_CAPS, 3, 0, 7},
    {"a", "A", 0x41, 0, KBD_ACT_LETTER, 3, 7, 4},
    {"s", "S", 0x53, 0, KBD_ACT_LETTER, 3, 11, 4},
    {"d", "D", 0x44, 0, KBD_ACT_LETTER, 3, 15, 4},
    {"f", "F", 0x46, 0, KBD_ACT_LETTER, 3, 19, 4},
    {"g", "G", 0x47, 0, KBD_ACT_LETTER, 3, 23, 4},
    {"h", "H", 0x48, 0, KBD_ACT_LETTER, 3, 27, 4},
    {"j", "J", 0x4a, 0, KBD_ACT_LETTER, 3, 31, 4},
    {"k", "K", 0x4b, 0, KBD_ACT_LETTER, 3, 35, 4},
    {"l", "L", 0x4c, 0, KBD_ACT_LETTER, 3, 39, 4},
    {"\xc3\xa7", "\xc3\x87", 0xba, 0, KBD_ACT_LETTER, 3, 43, 4},
    {"~", "^", 0xde, 0, KBD_ACT_KEY, 3, 47, 4},
    {"]", "}", 0xdc, 0, KBD_ACT_KEY, 3, 51, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 3, 55, 5},
    {"4", "4", 0x64, 0, KBD_ACT_KEY, 3, 76, 4},
    {"5", "5", 0x65, 0, KBD_ACT_KEY, 3, 80, 4},
    {"6", "6", 0x66, 0, KBD_ACT_KEY, 3, 84, 4},
    {".", ".", 0xc2, 1, KBD_ACT_KEY, 3, 88, 4},
    {"Shift", "Shift", 0xa0, 0, KBD_ACT_SHIFT, 4, 0, 5},
    {"\\", "|", 0xe2, 1, KBD_ACT_KEY, 4, 5, 4},
    {"z", "Z", 0x5a, 0, KBD_ACT_LETTER, 4, 9, 4},
    {"x", "X", 0x58, 0, KBD_ACT_LETTER, 4, 13, 4},
    {"c", "C", 0x43, 0, KBD_ACT_LETTER, 4, 17, 4},
    {"v", "V", 0x56, 0, KBD_ACT_LETTER, 4, 21, 4},
    {"b", "B", 0x42, 0, KBD_ACT_LETTER, 4, 25, 4},
    {"n", "N", 0x4e, 0, KBD_ACT_LETTER, 4, 29, 4},
    {"m", "M", 0x4d, 0, KBD_ACT_LETTER, 4, 33, 4},
    {",", "<", 0xbc, 0, KBD_ACT_KEY, 4, 37, 4},
    {".", ">", 0xbe, 0, KBD_ACT_KEY, 4, 41, 4},
    {";", ":", 0xbf, 0, KBD_ACT_KEY, 4, 45, 4},
    {"/", "?", 0xc1, 1, KBD_ACT_KEY, 4, 49, 4},
    {"Shift", "Shift", 0xa0, 0, KBD_ACT_SHIFT, 4, 53, 7},
    {"\xe2\x86\x91", "\xe2\x86\x91", 0x26, 0, KBD_ACT_KEY, 4, 66, 4},
    {"1", "1", 0x61, 0, KBD_ACT_KEY, 4, 76, 4},
    {"2", "2", 0x62, 0, KBD_ACT_KEY, 4, 80, 4},
    {"3", "3", 0x63, 0, KBD_ACT_KEY, 4, 84, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 4, 88, 4},
    {"Ctrl", "Ctrl", 0xa2, 0, KBD_ACT_CTRL, 5, 0, 5},
    {"Win", "Win", 0x5b, 0, KBD_ACT_WIN, 5, 5, 5},
    {"Alt", "Alt", 0xa4, 0, KBD_ACT_ALT, 5, 10, 5},
    {"Space", "Space", 0x20, 0, KBD_ACT_KEY, 5, 15, 30},
    {"AltGr", "AltGr", 0xa5, 0, KBD_ACT_ALTGR, 5, 45, 5},
    {"Menu", "Menu", 0x5d, 0, KBD_ACT_KEY, 5, 50, 5},
    {"Ctrl", "Ctrl", 0xa2, 0, KBD_ACT_CTRL, 5, 55, 5},
    {"\xe2\x86\x90", "\xe2\x86\x90", 0x25, 0, KBD_ACT_KEY, 5, 62, 4},
    {"\xe2\x86\x93", "\xe2\x86\x93", 0x28, 0, KBD_ACT_KEY, 5, 66, 4},
    {"\xe2\x86\x92", "\xe2\x86\x92", 0x27, 0, KBD_ACT_KEY, 5, 70, 4},
    {"0", "0", 0x60, 0, KBD_ACT_KEY, 5, 76, 8},
    {",", ",", 0x6e, 0, KBD_ACT_KEY, 5, 84, 4},
    {"Enter", "Enter", 0x0d, 0, KBD_ACT_KEY, 5, 88, 4},
};
static const uint8_t soft_kbd_abnt2_rows[] = {0, 17, 38, 59, 77, 96, 109};

#define SOFT_KBD_ROWS 6
#define SOFT_KBD_UNITS 92 /* quarters across every row */
#define SOFT_KBD_HOME_KEY 60 /* "a" in both layouts */

typedef struct {
    const char *name;
    const soft_kbd_key_t *keys;
    const uint8_t *row_offsets;
    uint32_t key_count;
} soft_kbd_layout_t;

static const soft_kbd_layout_t soft_kbd_layouts[] = {
    {"US", soft_kbd_us_keys, soft_kbd_us_rows, sizeof(soft_kbd_us_keys) / sizeof(soft_kbd_us_keys[0])},
    {"ABNT2", soft_kbd_abnt2_keys, soft_kbd_abnt2_rows, sizeof(soft_kbd_abnt2_keys) / sizeof(soft_kbd_abnt2_keys[0])},
};
