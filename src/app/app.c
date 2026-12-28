#include <stdbool.h>
#include <SDL.h>
#include <assert.h>
#include "lvgl/lv_sdl_drv_input.h"
#include "lvgl/input/lv_drv_sdl_key.h"
#include "lvgl/lv_disp_drv_app.h"
#include "lvgl/util/lv_app_utils.h"

#include "app.h"
#include "config.h"

#include "logging.h"
#include "logging_ext_sdl.h"
#include "logging_ext_ss4s.h"
#include "backend/backend_root.h"
#include "stream/session.h"
#include "ui/root.h"
#include "util/bus.h"
#include "util/user_event.h"
#include "util/i18n.h"

#include "ss4s_modules.h"
#include "ss4s.h"
#include "stream/session_events.h"
#include "ui/fatal_error.h"
#include "ui/common/button_hint.h"
#include "app_error.h"
#include "app_session.h"
#include "stream/embed_wrapper.h"
#include "profile/profile_manager.h"
#include "profile/game_settings.h"
#include "util/log_overlay.h"
#include "input/input_gamepad.h"
#include "stream/input/keyboard_input.h"

#if TARGET_WEBOS
#include "platform/webos/steam_ble.h"
#include "stream/input/session_input.h"
#endif

PCONFIGURATION app_configuration = NULL;

static void quit_confirm_cb(lv_event_t *e);

static void sync_button_hints(app_t *app);

static void libs_init(app_t *app, int argc, char *argv[]);

app_t *global = NULL;

#if TARGET_WEBOS
static webos_steam_ble_state_t *steam_ble = NULL;
#endif


int app_init(app_t *app, app_settings_loader *settings_loader, int argc, char *argv[]) {
    assert(settings_loader != NULL);
    memset(app, 0, sizeof(*app));
    commons_logging_init("aurora");
    SDL_LogSetOutputFunction(commons_sdl_log, NULL);
    SDL_SetAssertionHandler(app_assertion_handler_abort, NULL);
    SDL_Init(0);
    commons_log_info("APP", "Start Aurora. Version %s", APP_VERSION);
    settings_loader(&app->settings);
    profile_manager_init(app->settings.conf_dir, &app->settings);
    game_settings_init(app->settings.conf_dir);
    app->main_thread_id = SDL_ThreadID();
    app->running = true;
    app->focused = false;
#if FEATURE_EMBEDDED_SHELL
    app->embed_version.major = -1;
#endif
    app_configuration = &app->settings;
    if (os_info_get(&app->os_info) == 0) {
        char *info_str = os_info_str(&app->os_info);
        commons_log_info("APP", "System: %s", info_str);
        free(info_str);
    }
    libs_init(app, argc, argv);

    app_init_locale();
    backend_init(&app->backend, app);

#if TARGET_WEBOS
    /* These hints live in the webOS SDL port. sdl2-compat's SDL2 headers do
     * not declare them; SDL3 on webOS still reads the same hint strings. */
#ifndef SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_BACK
#define SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_BACK "SDL_WEBOS_ACCESS_POLICY_KEYS_BACK"
#define SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_EXIT "SDL_WEBOS_ACCESS_POLICY_KEYS_EXIT"
#define SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_HOME "SDL_WEBOS_ACCESS_POLICY_KEYS_HOME"
#define SDL_HINT_WEBOS_ACCESS_POLICY_RIBBON "SDL_WEBOS_ACCESS_POLICY_RIBBON"
#define SDL_HINT_WEBOS_CURSOR_SLEEP_TIME "SDL_WEBOS_CURSOR_SLEEP_TIME"
#define SDL_HINT_WEBOS_CURSOR_FREQUENCY "SDL_WEBOS_CURSOR_FREQUENCY"
#define SDL_HINT_WEBOS_CURSOR_CALIBRATION_DISABLE "SDL_WEBOS_CURSOR_CALIBRATION_DISABLE"
#endif
#ifndef SDL_HINT_WEBOS_HIDAPI_IGNORE_BLUETOOTH_DEVICES
#define SDL_HINT_WEBOS_HIDAPI_IGNORE_BLUETOOTH_DEVICES "SDL_WEBOS_HIDAPI_IGNORE_BLUETOOTH_DEVICES"
#endif
#ifndef SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_META
#define SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_META "SDL_WEBOS_ACCESS_POLICY_KEYS_META"
#endif
#ifndef SDL_HINT_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP
#define SDL_HINT_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP "SDL_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP"
#endif
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_BACK, "true");
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_EXIT, "true");
    /* Always capture Home (and Win, same policy class) so the TV does not steal them
     * before SDL. Latched at window creation — restart app after changing related settings. */
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_HOME, "true");
    /* webOS 8 and later gate the keyboard super key behind its own policy; older
     * releases ignore the property (upstream cf96ecc7). */
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_META, "true");
    /* System key actions may launch apps over Aurora: the remote's Settings and "..." buttons
     * are such actions, and "false" made them do nothing anywhere in the app. On webOS 26 the
     * gamepad View button is one too (LG Gaming Portal), so Input -> "Block LG Gaming Portal
     * while streaming" turns this off for the stream only (streaming.controller.c); the
     * compositor re-reads the property from the live surface. */
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP, "true");
    /* webOS's network-input-service exposes the virtual Smart Remote (9998:9998) as a
     * game controller, which became an extra gamepad on the host. SDL-webOS ignores it
     * itself only from 2.30.12-webos.8; the SDL3 build Aurora ships does not (upstream 08cb7668). */
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "0x9998/0x9998");
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_RIBBON, "false");
    SDL_SetHint(SDL_HINT_WEBOS_CURSOR_SLEEP_TIME, "5000");
    SDL_SetHint(SDL_HINT_WEBOS_CURSOR_FREQUENCY, "60");
    SDL_SetHint(SDL_HINT_WEBOS_CURSOR_CALIBRATION_DISABLE, "true");
    /* Do not ignore Nintendo VID 0x057e over Bluetooth. That wildcard hid every
     * Switch-mode pad (including 8BitDo) from SDL HIDAPI and left rumble on
     * hid-nintendo, which never finishes on those clones (PR #78). */
    /* The Bluetooth LE Steam Controller (28de:1303): its feature report requests get no
     * answer on webOS, and SDL's Steam driver sat in HIDIOCGFEATURE on the main thread
     * for minutes, freezing the UI (issue #81). It is only a mouse and keyboard here
     * anyway; over USB or its Puck it is a different product id and keeps SDL's driver. */
    SDL_SetHint(SDL_HINT_WEBOS_HIDAPI_IGNORE_BLUETOOTH_DEVICES, "0x28de/0x1303");
    /* NDL has to be initialized before SDL takes the video plane. On webOS 6
     * (C1) DirectMediaInit fails once SDL video is up, and a second call from
     * the audio and video drivers segfaults inside libNDL. webOS 11 (C5)
     * tolerates the old order; doing NDL first keeps both on ndl-webos5. */
    SS4S_PostInit(argc, argv);
#else
    if (app->settings.syskey_capture) {
        SDL_SetHint(SDL_HINT_GRAB_KEYBOARD, "1");
    }
#endif
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) < 0) {
        commons_log_fatal("APP", "Failed to initialize SDL video subsystem: %s", SDL_GetError());
        return -1;
    }
    // This will occupy SDL_USEREVENT
    SDL_RegisterEvents(1);
    commons_log_info("APP", "UI locale: %s (%s)", i18n_locale(), locstr("[Localized Language]"));

    app_input_init(&app->input, app);
#if TARGET_WEBOS
    /* BLE Steam Controllers send no input until someone exchanges the MTU (issue #81). */
    steam_ble = webos_steam_ble_start();
#endif

    app_ui_init(&app->ui, app);
    log_overlay_init();

    global = app;

#if !TARGET_WEBOS
    SS4S_PostInit(argc, argv);
#endif
    return 0;
}

void app_deinit(app_t *app) {
    app_bus_drain();
    app_session_destroy(app);
    app_ui_close(&app->ui);
    app_ui_deinit(&app->ui);
    app_set_keep_awake(app, false);
    app_input_deinit(&app->input);
#if TARGET_WEBOS
    webos_steam_ble_stop(steam_ble);
    steam_ble = NULL;
#endif

    SDL_QuitSubSystem(SDL_INIT_VIDEO);

    backend_destroy(&app->backend);

    settings_save(&app->settings);
    settings_clear(&app->settings);
    free(app->settings.conf_dir);

#if FEATURE_INPUT_LIBCEC
    cec_sdl_deinit(&app->cec);
#endif
    SS4S_Quit();

    SS4S_ModulesListClear(&app->ss4s.modules);
    os_info_clear(&app->os_info);

    _lv_draw_mask_cleanup();

    SDL_Quit();

    log_overlay_deinit();
    commons_logging_deinit();
}

void app_run_loop(app_t *app) {
    app_process_events(app);
    lv_task_handler();
#if TARGET_WEBOS
    if (app->session != NULL && session_has_input(app->session)) {
        stream_input_update_webos_gui(session_get_input(app->session));
    }
#endif
    SDL_Delay(1);
}

static int app_event_filter(void *userdata, SDL_Event *event) {
    app_t *app = userdata;
#if TARGET_WEBOS
    if (app->os_info.version.major == 6 && app->settings.show_logs && app->settings.syskey_capture &&
        app->session != NULL && session_has_input(app->session) &&
        (event->type == SDL_KEYDOWN || event->type == SDL_KEYUP) &&
        (event->key.keysym.scancode == SDL_SCANCODE_LGUI || event->key.keysym.scancode == SDL_SCANCODE_RGUI)) {
        commons_log_info("Input", "Win SDL %s %s mods=0x%x repeat=%u",
                         event->key.keysym.scancode == SDL_SCANCODE_LGUI ? "left" : "right",
                         event->type == SDL_KEYDOWN ? "DOWN" : "UP",
                         (unsigned) event->key.keysym.mod, (unsigned) event->key.repeat);
    }
#endif
    switch (event->type) {
        case SDL_APP_WILLENTERBACKGROUND: {
            // Interrupt streaming because app will go to background
            if (app_ui_is_opened(&app->ui) && app->session != NULL) {
                session_interrupt(app->session, false, STREAMING_INTERRUPT_BACKGROUND);
            }
            break;
        }
        case SDL_APP_DIDENTERFOREGROUND: {
            lv_obj_invalidate(lv_scr_act());
            /* Re-arm auto-resume on a genuine background->foreground transition. The
             * cold-start auto-resume is one-shot; switching away and back to Aurora on
             * the TV (while it stays alive in the background) must give the launcher
             * another chance to resume a still-running host app. An in-app stream quit
             * does NOT emit this event, so the "don't instantly re-resume after quit"
             * guard stays intact. The launcher does all gating (see launcher.controller). */
            bus_pushevent(USER_APP_FOREGROUND, NULL, NULL);
            break;
        }
        case SDL_WINDOWEVENT: {
            switch (event->window.event) {
                case SDL_WINDOWEVENT_FOCUS_GAINED:
                    app->focused = true;
                    app_input_set_focused(&app->input, true);
                    break;
                case SDL_WINDOWEVENT_FOCUS_LOST:
                    commons_log_debug("SDL", "Window event SDL_WINDOWEVENT_FOCUS_LOST");
#if !FEATURE_FORCE_FULLSCREEN
                    if (app_configuration->fullscreen && app_ui_is_opened(&app->ui) && app->session != NULL) {
                        // Interrupt streaming because app will go to background
                        session_interrupt(app->session, false, STREAMING_INTERRUPT_BACKGROUND);
                    }
#endif
                    app->focused = false;
                    app_input_set_focused(&app->input, false);
                    break;
                case SDL_WINDOWEVENT_SIZE_CHANGED:
                    lv_app_display_resize(lv_disp_get_default(), event->window.data1, event->window.data2);
                    ui_display_size(&app->ui, (int) event->window.data1, (int) event->window.data2);
                    bus_pushevent(USER_SIZE_CHANGED, NULL, NULL);
                    break;
                case SDL_WINDOWEVENT_HIDDEN:
                    commons_log_debug("SDL", "Window event SDL_WINDOWEVENT_HIDDEN");
                    if (app_configuration->fullscreen && app_ui_is_opened(&app->ui) && app->session != NULL) {
                        // Interrupt streaming because app will go to background
                        session_interrupt(app->session, false, STREAMING_INTERRUPT_BACKGROUND);
                    }
                    break;
                case SDL_WINDOWEVENT_EXPOSED: {
                    lv_obj_invalidate(lv_scr_act());
                    break;
                }
                case SDL_WINDOWEVENT_CLOSE: {
                    if (app_ui_is_opened(&app->ui)) {
                        app_request_exit();
                    }
                    break;
                }
                default:
                    break;
            }
            break;
        }
        case SDL_USEREVENT: {
            if (event->user.code == BUS_INT_EVENT_ACTION) {
                bus_actionfunc actionfn = event->user.data1;
                actionfn(event->user.data2);
            } else if (event->user.code == USER_INPUT_CONTROLLERDB_UPDATED) {
                app_input_handle_event(&app->input, event);
            } else {
                bool handled = backend_dispatch_userevent(&app->backend, event->user.code, event->user.data1,
                                                          event->user.data2);
                handled = handled || ui_dispatch_userevent(app, event->user.code, event->user.data1, event->user.data2);
                if (!handled) {
                    if (event->user.code & USER_EVENT_FLAG_FREE_DATA1 && event->user.data1 != NULL) {
                        free(event->user.data1);
                    }
                    if (event->user.code & USER_EVENT_FLAG_FREE_DATA2 && event->user.data2 != NULL) {
                        free(event->user.data2);
                    }
                }
            }
            break;
        }
        case SDL_QUIT: {
            app_request_exit();
            break;
        }
        case SDL_JOYDEVICEREMOVED:
        case SDL_CONTROLLERDEVICEREMOVED: {
            if (app->session != NULL) {
                session_handle_input_event(app->session, event);
            }
            app_input_handle_event(&app->input, event);
            if (app->ui.input.key.indev != NULL) {
                lv_sdl_key_input_release_gamepad(app->ui.input.key.indev);
            }
            sync_button_hints(app);
            return 0;
        }
        case SDL_JOYDEVICEADDED:
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMAPPED: {
            app_input_handle_event(&app->input, event);
            sync_button_hints(app);
            if (app->session != NULL) {
                session_handle_input_event(app->session, event);
                return 0;
            }
            break;
        }
        case SDL_KEYDOWN:
        case SDL_KEYUP:
        case SDL_MOUSEMOTION:
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        case SDL_MOUSEWHEEL:
        case SDL_CONTROLLERAXISMOTION:
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
        case SDL_CONTROLLERTOUCHPADDOWN:
        case SDL_CONTROLLERTOUCHPADMOTION:
        case SDL_CONTROLLERTOUCHPADUP:
        case SDL_CONTROLLERSENSORUPDATE:
        case SDL_TEXTINPUT: {
            if (event->type == SDL_MOUSEMOTION) {
                bool updated = app_text_input_state_update(&app->ui.input);
                if (updated && !app->ui.input.text_input_active && app->session != NULL) {
                    session_screen_keyboard_closed(app->session);
                }
            }
            if (event->type == SDL_CONTROLLERBUTTONDOWN || event->type == SDL_CONTROLLERAXISMOTION) {
                app_input_track_gamepad_use(&app->input, event);
                sync_button_hints(app);
            }
            if (!app_ui_is_opened(&app->ui) && app->session != NULL) {
                session_handle_input_event(app->session, event);
                return 0;
            }
            return 1;
        }
        case SDL_FINGERDOWN:
        case SDL_FINGERUP:
        case SDL_FINGERMOTION: {
            if (app->session != NULL) {
                session_handle_input_event(app->session, event);
                return 0;
            }
            return 1;
        }
        default:
            if (event->type == USER_REMOTEBUTTONEVENT) {
                return 1;
            }
            return 0;
    }
    return 0;
}

void app_process_events(app_t *app) {
    SDL_PumpEvents();
    SDL_FilterEvents(app_event_filter, app);
    app_input_gamepad_tick(&app->input);
    if (app->session != NULL) {
        session_update_touchpad_tap_hold(app->session);
        keyboard_input_shortcut_tick(session_get_input(app->session));
        app_input_gamepad_haptics_tick(&app->input);
    }
}

void app_quit_confirm() {
    static const char *btn_txts[] = {translatable("Cancel"), translatable("OK"), ""};
    lv_obj_t *mbox = lv_msgbox_create_i18n(NULL, NULL, locstr("Quit Aurora?"), btn_txts, false);
    lv_obj_add_event_cb(mbox, quit_confirm_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_center(mbox);
}

void app_request_exit() {
    global->running = false;
}

bool app_is_running() {
    return global->running;
}

bool app_is_decoder_valid(app_t *app) {
    return app->ss4s.selection.video_module != NULL && app->ss4s.selection.audio_module != NULL;
}

#if FEATURE_EMBEDDED_SHELL
bool app_has_embedded(app_t *app) {
    return version_info_valid(&app->embed_version);
}

bool app_decoder_or_embedded_present(app_t *app) {
    return app_is_decoder_valid(app) || app_has_embedded(app);
}
#endif

static void libs_init(app_t *app, int argc, char *argv[]) {
    SS4S_SetLoggingFunction(commons_ss4s_logf);
    int errno;
    if ((errno = SS4S_ModulesList(&app->ss4s.modules, &app->os_info)) != 0) {
        commons_log_error("SS4S", "Can't load modules list: %s", strerror(errno));
    }
    SS4S_ModulePreferences module_preferences = {
            .audio_module = app_configuration->audio_backend,
            .video_module = app_configuration->decoder,
    };
    SS4S_ModulesSelect(&app->ss4s.modules, &module_preferences, &app->ss4s.selection, true);
    commons_log_info("APP", "Video module: %s (requested %s)", SS4S_ModuleInfoGetName(app->ss4s.selection.video_module),
                     module_preferences.video_module);
    commons_log_info("APP", "Audio module: %s (requested %s)", SS4S_ModuleInfoGetName(app->ss4s.selection.audio_module),
                     module_preferences.audio_module);

#if FEATURE_EMBEDDED_SHELL
    if (!app_is_decoder_valid(app)) {
        // Check if moonlight-embedded is installed
        if (embed_check_version(&app->embed_version) == 0) {
            char *embed_version_str = version_info_str(&app->embed_version);
            commons_log_info("APP", "Moonlight Embedded version: %s", embed_version_str);
            free(embed_version_str);
        }
    }
#endif

    SS4S_Config ss4s_config = {
            .audioDriver = SS4S_ModuleInfoGetId(app->ss4s.selection.audio_module),
            .videoDriver = SS4S_ModuleInfoGetId(app->ss4s.selection.video_module),
    };
    SS4S_Init(argc, argv, &ss4s_config);

    SS4S_GetAudioCapabilitiesByCodecs(&app->ss4s.audio_cap, SS4S_AUDIO_PCM_S16LE | SS4S_AUDIO_OPUS);
    SS4S_GetVideoCapabilities(&app->ss4s.video_cap);


#if FEATURE_INPUT_LIBCEC
    cec_sdl_init(&app->cec, "Aurora");
#endif
}

static void quit_confirm_cb(lv_event_t *e) {
    lv_obj_t *mbox = lv_event_get_current_target(e);
    if (lv_msgbox_get_active_btn(mbox) == 1) {
        app_request_exit();
    } else {
        lv_msgbox_close_async(mbox);
    }
}

/** Redraws the button icons when the controller in use has others. Not over a running game: two
 *  players on different pads would redraw the UI on every press, and the menus draw themselves
 *  with the current icons when they open. */
static void sync_button_hints(app_t *app) {
    if (!app_ui_is_opened(&app->ui) || (app->session != NULL && !ui_should_block_input())) {
        return;
    }
    button_hint_sync();
}
