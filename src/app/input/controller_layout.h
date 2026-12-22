#pragma once

#include <stdbool.h>

#include <SDL_gamecontroller.h>

/** Which maker's button icons a controller wears. */
typedef enum controller_family_t {
    CONTROLLER_FAMILY_XBOX,
    CONTROLLER_FAMILY_PLAYSTATION,
    CONTROLLER_FAMILY_NINTENDO,
} controller_family_t;

/** Anything that is not a PlayStation or Nintendo pad gets the Xbox icons. */
controller_family_t controller_family_from_type(SDL_GameControllerType type);

/**
 * The icons to draw for a "Controller layout" setting (CONTROLLER_LAYOUT_*).
 * Automatic follows the family of the controller in use.
 */
controller_family_t controller_family_resolve(int setting, controller_family_t active);

/**
 * Whether the letter printed on a button differs from SDL's name for it.
 *
 * SDL reports Nintendo pads by label (SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, on by default), so
 * its A is the button that says A. A pad SDL does not know as Nintendo, such as an 8BitDo in D-input
 * mode, is reported by position, and with Nintendo icons picked by hand its bottom button says B.
 */
bool controller_labels_crossed(controller_family_t shown, bool connected, controller_family_t active);
