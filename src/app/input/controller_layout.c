#include "controller_layout.h"

#include <SDL_version.h>

#include "app_settings.h"

controller_family_t controller_family_from_type(SDL_GameControllerType type) {
    switch (type) {
        case SDL_CONTROLLER_TYPE_PS3:
        case SDL_CONTROLLER_TYPE_PS4:
        case SDL_CONTROLLER_TYPE_PS5:
            return CONTROLLER_FAMILY_PLAYSTATION;
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
            return CONTROLLER_FAMILY_NINTENDO;
        default:
            return CONTROLLER_FAMILY_XBOX;
    }
}

controller_family_t controller_family_resolve(int setting, controller_family_t active) {
    switch (setting) {
        case CONTROLLER_LAYOUT_XBOX:
            return CONTROLLER_FAMILY_XBOX;
        case CONTROLLER_LAYOUT_PLAYSTATION:
            return CONTROLLER_FAMILY_PLAYSTATION;
        case CONTROLLER_LAYOUT_NINTENDO:
            return CONTROLLER_FAMILY_NINTENDO;
        default:
            return active;
    }
}

bool controller_labels_crossed(controller_family_t shown, bool connected, controller_family_t active) {
    return shown == CONTROLLER_FAMILY_NINTENDO && connected && active != CONTROLLER_FAMILY_NINTENDO;
}

controller_remap_t controller_remap(int gamepad_type, controller_family_t actual) {
    return (controller_remap_t) {
            .cross_faces = gamepad_type != GAMEPAD_TYPE_AUTO && actual == CONTROLLER_FAMILY_NINTENDO,
            .misc_is_touchpad = gamepad_type == GAMEPAD_TYPE_PLAYSTATION && actual != CONTROLLER_FAMILY_PLAYSTATION,
    };
}
