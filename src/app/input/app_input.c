#include "app_input.h"
#include "logging.h"
#include "app.h"
#include "stream/session.h"
#include "input_gamepad_mapping.h"
#include "input_gamepad.h"

#include "lvgl/lv_sdl_drv_input.h"

void app_input_init(app_input_t *input, app_t *app) {
    input->app = app;
    if (app->settings.condb_path != NULL) {
        app_input_copy_initial_gamepad_mapping(&app->settings);
#if SDL_VERSION_ATLEAST(2, 0, 10)
        SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG_FILE, app->settings.condb_path);
#endif
    }
    SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);
    input->max_num_gamepads = 4;
    input->gamepads_count = 0;
    for (int i = 0; i < input->max_num_gamepads; i++) {
        input->gamepads[i].instance_id = -1;
        input->gamepads[i].gs_id = -1;
    }
    input->activeGamepadMask = 0;
    input->last_used_gamepad = -1;
    input->last_used_family = CONTROLLER_FAMILY_XBOX;
    input->scanning = false;
    for (int i = 0; i < APP_GAMEPAD_RETRY_SLOTS; i++) {
        input->retries[i].instance_id = -1;
    }
    input->mouse_grab = false;
    input->focused = true;
    input->blank_cursor_surface = SDL_CreateRGBSurface(0, 16, 16, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);
    input->blank_cursor_surface->userdata = SDL_CreateColorCursor(input->blank_cursor_surface, 0, 0);
    if (input->blank_cursor_surface->userdata == NULL) {
        commons_log_warn("Input", "Failed to create blank cursor: %s", SDL_GetError());
    }
#if !SDL_VERSION_ATLEAST(2, 0, 10)
    SDL_GameControllerAddMappingsFromFile(app->settings.condb_path);
#endif
    app_input_init_gamepad_mapping(input, app->backend.executor, &app->settings);
    /* Devices already connected at init may not deliver JOYDEVICEADDED until
     * later (or at all on webOS BT). Enumerate once up front. */
    app_input_scan_gamepads(input);
}

void app_input_deinit(app_input_t *input) {
    app_input_deinit_gamepad_mapping(input);
    if (input->blank_cursor_surface->userdata != NULL) {
        SDL_FreeCursor(input->blank_cursor_surface->userdata);
    }
    SDL_FreeSurface(input->blank_cursor_surface);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);
}

static void apply_mouse_grab(app_input_t *input, bool grab) {
#if TARGET_WEBOS
    /* Keep absolute SDL input on webOS 6 while hiding the local stream cursor. */
    if (input->app->os_info.version.major == 6) {
        SDL_ShowCursor(grab ? SDL_FALSE : SDL_TRUE);
        return;
    }
#endif
    if (!app_configuration->hardware_mouse) {
        SDL_SetRelativeMouseMode(grab && !app_configuration->absmouse ? SDL_TRUE : SDL_FALSE);
    }
#ifdef TARGET_WEBOS
    // Temporary workaround for webOS 9: https://github.com/mariotaku/moonlight-tv/issues/466
    if (input->app->os_info.version.major >= 9) {
        return;
    }
#endif
    SDL_ShowCursor(grab ? SDL_FALSE : SDL_TRUE);
}

void app_set_mouse_grab(app_input_t *input, bool grab) {
    input->mouse_grab = grab;
    if (input->focused) {
        apply_mouse_grab(input, grab);
    }
}

void app_input_set_focused(app_input_t *input, bool focused) {
    if (input->focused == focused) {
        return;
    }
    input->focused = focused;
    if (!input->mouse_grab) {
        return;
    }
    /* Home mid-stream leaves the stream running in the background. A hidden cursor and
     * relative mode would follow the user into the TV's launcher (no pointer, a warp per
     * remote move), so hand them back while unfocused and take them again on return. */
    apply_mouse_grab(input, focused);
    /* "Use mouse hardware" mice are grabbed through evdev: hand them back to the TV too. */
    if (input->app->session != NULL) {
        session_set_mouse_grab(input->app->session, focused);
    }
}

bool app_get_mouse_relative() {
    return SDL_GetRelativeMouseMode() == SDL_TRUE;
}
