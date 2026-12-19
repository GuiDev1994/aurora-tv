#include "e2e_base.h"
#include "ui/common/button_hint.h"

void initSettings(app_settings_t *settings) {
    settings->fullscreen = false;
    settings->window_state = (window_state_t) {
            .w = 1280,
            .h = 720,
    };
}

#if SDL_VERSION_ATLEAST(2, 24, 0)

typedef struct {
    int index;
    SDL_Joystick *joystick;
} fake_pad_t;

static fake_pad_t attachPad(Uint16 vendor, Uint16 product, const char *name) {
    SDL_VirtualJoystickDesc desc = {
            .version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION,
            .type = SDL_JOYSTICK_TYPE_GAMECONTROLLER,
            .naxes = SDL_CONTROLLER_AXIS_MAX,
            .nbuttons = SDL_CONTROLLER_BUTTON_MAX,
            .vendor_id = vendor,
            .product_id = product,
            .name = name,
    };
    fake_pad_t pad = {.index = SDL_JoystickAttachVirtualEx(&desc)};
    TEST_ASSERT_GREATER_OR_EQUAL_INT_MESSAGE(0, pad.index, SDL_GetError());
    pad.joystick = SDL_JoystickOpen(pad.index);
    TEST_ASSERT_NOT_NULL(pad.joystick);
    waitFor(50);
    return pad;
}

static fake_pad_t attachSwitchPro(void) {
    return attachPad(0x057e, 0x2009, "Pro Controller");
}

static fake_pad_t attachDualSense(void) {
    return attachPad(0x054c, 0x0ce6, "DualSense Wireless Controller");
}

static fake_pad_t attachXbox(void) {
    return attachPad(0x045e, 0x0b13, "Xbox Wireless Controller");
}

static void detachPad(fake_pad_t *pad) {
    SDL_JoystickID id = SDL_JoystickInstanceID(pad->joystick);
    SDL_JoystickClose(pad->joystick);
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_JoystickGetDeviceInstanceID(i) == id) {
            SDL_JoystickDetachVirtual(i);
            break;
        }
    }
    waitFor(50);
}

static void pressButton(const fake_pad_t *pad) {
    /* The right stick button does nothing in the UI. */
    SDL_JoystickSetVirtualButton(pad->joystick, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_PRESSED);
    waitFor(30);
    SDL_JoystickSetVirtualButton(pad->joystick, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_RELEASED);
    waitFor(30);
}

static void pushRightStick(const fake_pad_t *pad, Sint16 value) {
    SDL_JoystickSetVirtualAxis(pad->joystick, SDL_CONTROLLER_AXIS_RIGHTX, value);
    waitFor(30);
    SDL_JoystickSetVirtualAxis(pad->joystick, SDL_CONTROLLER_AXIS_RIGHTX, 0);
    waitFor(30);
}

void test_auto_follows_connected_controller(void) {
    TEST_ASSERT_EQUAL_INT(CONTROLLER_LAYOUT_AUTO, app_configuration->controller_layout);
    TEST_ASSERT_EQUAL_STRING("LB", button_hint_name(UI_BUTTON_LB));

    fake_pad_t pad = attachSwitchPro();
    TEST_ASSERT_EQUAL_STRING("L", button_hint_name(UI_BUTTON_LB));
    TEST_ASSERT_EQUAL_STRING("R", button_hint_name(UI_BUTTON_RB));
    TEST_ASSERT_EQUAL_STRING("+", button_hint_name(UI_BUTTON_START));
    /* SDL reports it by label, so A is the button that says A. */
    TEST_ASSERT_EQUAL_STRING("A", button_hint_name(UI_BUTTON_A));

    /* A controller going to sleep does not change the icons. */
    detachPad(&pad);
    TEST_ASSERT_EQUAL_STRING("L", button_hint_name(UI_BUTTON_LB));

    pad = attachDualSense();
    TEST_ASSERT_EQUAL_STRING("L1", button_hint_name(UI_BUTTON_LB));
    TEST_ASSERT_EQUAL_STRING("Cross", button_hint_name(UI_BUTTON_A));
    detachPad(&pad);

    pad = attachXbox();
    TEST_ASSERT_EQUAL_STRING("LB", button_hint_name(UI_BUTTON_LB));
    detachPad(&pad);
}

void test_auto_follows_controller_in_use(void) {
    fake_pad_t nintendo = attachSwitchPro();
    fake_pad_t sony = attachDualSense();
    TEST_ASSERT_EQUAL_STRING("L1", button_hint_name(UI_BUTTON_LB));

    pressButton(&nintendo);
    TEST_ASSERT_EQUAL_STRING("L", button_hint_name(UI_BUTTON_LB));

    /* A drifting stick is not use; a real push is. */
    pushRightStick(&sony, 6000);
    TEST_ASSERT_EQUAL_STRING("L", button_hint_name(UI_BUTTON_LB));
    pushRightStick(&sony, -30000);
    TEST_ASSERT_EQUAL_STRING("L1", button_hint_name(UI_BUTTON_LB));

    /* Back to the one that is still connected. */
    detachPad(&sony);
    TEST_ASSERT_EQUAL_STRING("L", button_hint_name(UI_BUTTON_LB));
    detachPad(&nintendo);
}

void test_manual_layout_ignores_controller(void) {
    fake_pad_t pad = attachDualSense();
    app_configuration->controller_layout = CONTROLLER_LAYOUT_XBOX;
    TEST_ASSERT_EQUAL_STRING("LB", button_hint_name(UI_BUTTON_LB));
    app_configuration->controller_layout = CONTROLLER_LAYOUT_NINTENDO;
    TEST_ASSERT_EQUAL_STRING("L", button_hint_name(UI_BUTTON_LB));
    detachPad(&pad);
}

/* An 8BitDo in D-input mode is not a Nintendo pad to SDL, which then reports it by position. */
void test_nintendo_labels_on_positional_controller(void) {
    app_configuration->controller_layout = CONTROLLER_LAYOUT_NINTENDO;
    fake_pad_t pad = attachPad(0x2dc8, 0x6101, "8BitDo SN30 Pro");
    TEST_ASSERT_EQUAL_STRING("B", button_hint_name(UI_BUTTON_A));
    TEST_ASSERT_EQUAL_STRING("Y", button_hint_name(UI_BUTTON_X));
    app_configuration->swap_abxy = true;
    TEST_ASSERT_EQUAL_STRING("A", button_hint_name(UI_BUTTON_A));
    detachPad(&pad);
}

#else

void test_needs_virtual_joysticks(void) {
    TEST_IGNORE_MESSAGE("SDL_JoystickAttachVirtualEx needs SDL 2.24");
}

#endif

int main(void) {
    UNITY_BEGIN();
#if SDL_VERSION_ATLEAST(2, 24, 0)
    RUN_TEST(test_auto_follows_connected_controller);
    RUN_TEST(test_auto_follows_controller_in_use);
    RUN_TEST(test_manual_layout_ignores_controller);
    RUN_TEST(test_nintendo_labels_on_positional_controller);
#else
    RUN_TEST(test_needs_virtual_joysticks);
#endif
    return UNITY_END();
}
