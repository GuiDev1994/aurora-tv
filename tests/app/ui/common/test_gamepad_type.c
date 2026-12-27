/* What the PC is told about each controller, and what it gets when a button is pressed. */
#include "e2e_base.h"

#include <Limelight.h>

#include "input/input_gamepad.h"
#include "stream/input/session_input.h"

void initSettings(app_settings_t *settings) {
    settings->fullscreen = false;
    settings->window_state = (window_state_t) {
            .w = 1280,
            .h = 720,
    };
}

#if SDL_VERSION_ATLEAST(2, 24, 0)

static uint8_t arrived_type[16];
static int sent_buttons[16];

/* Linked in place of moonlight-common-c's (see CMakeLists.txt). */
int __wrap_LiSendControllerArrivalEvent(uint8_t number, uint16_t mask, uint8_t type, uint32_t buttons, uint16_t caps) {
    (void) mask;
    (void) buttons;
    (void) caps;
    arrived_type[number] = type;
    return 0;
}

int __wrap_LiSendMultiControllerEvent(short number, short mask, int buttons, unsigned char lt, unsigned char rt,
                                      short lx, short ly, short rx, short ry) {
    (void) mask;
    (void) lt;
    (void) rt;
    (void) lx;
    (void) ly;
    (void) rx;
    (void) ry;
    sent_buttons[number] = buttons;
    return 0;
}

static app_gamepad_state_t *attachPad(Uint16 vendor, Uint16 product, const char *name) {
    SDL_VirtualJoystickDesc desc = {
            .version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION,
            .type = SDL_JOYSTICK_TYPE_GAMECONTROLLER,
            .naxes = SDL_CONTROLLER_AXIS_MAX,
            .nbuttons = SDL_CONTROLLER_BUTTON_MAX,
            .vendor_id = vendor,
            .product_id = product,
            .name = name,
    };
    int index = SDL_JoystickAttachVirtualEx(&desc);
    TEST_ASSERT_GREATER_OR_EQUAL_INT_MESSAGE(0, index, SDL_GetError());
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
    waitFor(50);
    app_gamepad_state_t *state = app_input_gamepad_state_by_instance_id(&app.input, id);
    TEST_ASSERT_NOT_NULL(state);
    return state;
}

static app_gamepad_state_t *attachSwitchPro(void) {
    return attachPad(0x057e, 0x2009, "Pro Controller");
}

static app_gamepad_state_t *attachDualSense(void) {
    return attachPad(0x054c, 0x0ce6, "DualSense Wireless Controller");
}

static app_gamepad_state_t *attachXbox(void) {
    return attachPad(0x045e, 0x0b13, "Xbox Wireless Controller");
}

static void detachAll(void) {
    for (int i = SDL_NumJoysticks() - 1; i >= 0; i--) {
        SDL_JoystickDetachVirtual(i);
    }
    waitFor(50);
}

static uint8_t announce(stream_input_t *input, app_gamepad_state_t *pad) {
    input->announcedGamepadMask = 0;
    arrived_type[pad->gs_id] = LI_CTYPE_UNKNOWN;
    stream_input_send_gamepad_arrive(input, pad);
    return arrived_type[pad->gs_id];
}

static int press(stream_input_t *input, app_gamepad_state_t *pad, SDL_GameControllerButton button) {
    SDL_ControllerButtonEvent event = {
            .type = SDL_CONTROLLERBUTTONDOWN,
            .which = pad->instance_id,
            .button = button,
            .state = SDL_PRESSED,
    };
    stream_input_handle_cbutton(input, &event);
    int sent = sent_buttons[pad->gs_id];
    event.type = SDL_CONTROLLERBUTTONUP;
    event.state = SDL_RELEASED;
    stream_input_handle_cbutton(input, &event);
    TEST_ASSERT_EQUAL_HEX32(0, sent_buttons[pad->gs_id]);
    return sent;
}

#define ASSERT_FACES(input, pad, a, b, x, y)                                         \
    do {                                                                             \
        TEST_ASSERT_EQUAL_HEX32(a, press(input, pad, SDL_CONTROLLER_BUTTON_A));      \
        TEST_ASSERT_EQUAL_HEX32(b, press(input, pad, SDL_CONTROLLER_BUTTON_B));      \
        TEST_ASSERT_EQUAL_HEX32(x, press(input, pad, SDL_CONTROLLER_BUTTON_X));      \
        TEST_ASSERT_EQUAL_HEX32(y, press(input, pad, SDL_CONTROLLER_BUTTON_Y));      \
    } while (0)

void test_forced_nintendo_pad_is_sent_by_position(void) {
    stream_input_t input = {.input = &app.input, .started = true};
    app_gamepad_state_t *pad = attachSwitchPro();

    TEST_ASSERT_EQUAL_INT(LI_CTYPE_NINTENDO, announce(&input, pad));
    ASSERT_FACES(&input, pad, A_FLAG, B_FLAG, X_FLAG, Y_FLAG);
    TEST_ASSERT_EQUAL_HEX32(MISC_FLAG, press(&input, pad, SDL_CONTROLLER_BUTTON_MISC1));

    /* SDL's A is the button that says A, on the right: B's place on the others. */
    app_input_set_gamepad_type(&app.input, NULL, GAMEPAD_TYPE_XBOX);
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_XBOX, announce(&input, pad));
    ASSERT_FACES(&input, pad, B_FLAG, A_FLAG, Y_FLAG, X_FLAG);
    TEST_ASSERT_EQUAL_HEX32(MISC_FLAG, press(&input, pad, SDL_CONTROLLER_BUTTON_MISC1));

    app_input_set_gamepad_type(&app.input, NULL, GAMEPAD_TYPE_PLAYSTATION);
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_PS, announce(&input, pad));
    ASSERT_FACES(&input, pad, B_FLAG, A_FLAG, Y_FLAG, X_FLAG);
    TEST_ASSERT_EQUAL_HEX32(TOUCHPAD_FLAG, press(&input, pad, SDL_CONTROLLER_BUTTON_MISC1));

    /* "Swap ABXY" on top undoes it. */
    app_configuration->swap_abxy = true;
    ASSERT_FACES(&input, pad, A_FLAG, B_FLAG, X_FLAG, Y_FLAG);
    detachAll();
}

void test_forced_positional_pads_keep_their_faces(void) {
    stream_input_t input = {.input = &app.input, .started = true};
    app_input_set_gamepad_type(&app.input, NULL, GAMEPAD_TYPE_NINTENDO);

    app_gamepad_state_t *xbox = attachXbox();
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_NINTENDO, announce(&input, xbox));
    ASSERT_FACES(&input, xbox, A_FLAG, B_FLAG, X_FLAG, Y_FLAG);

    app_input_set_gamepad_type(&app.input, NULL, GAMEPAD_TYPE_PLAYSTATION);
    app_gamepad_state_t *sony = attachDualSense();
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_PS, announce(&input, sony));
    ASSERT_FACES(&input, sony, A_FLAG, B_FLAG, X_FLAG, Y_FLAG);
    /* It has a touchpad of its own, so its microphone button stays one. */
    TEST_ASSERT_EQUAL_HEX32(MISC_FLAG, press(&input, sony, SDL_CONTROLLER_BUTTON_MISC1));
    detachAll();
}

void test_each_controller_has_its_own_type(void) {
    stream_input_t input = {.input = &app.input, .started = true};
    app_gamepad_state_t *nintendo = attachSwitchPro();
    app_gamepad_state_t *twin = attachSwitchPro();
    app_gamepad_state_t *sony = attachDualSense();
    TEST_ASSERT_NOT_EQUAL(0, strcmp(nintendo->config_id, twin->config_id));

    app_input_set_gamepad_type(&app.input, nintendo->config_id, GAMEPAD_TYPE_XBOX);
    app_input_set_gamepad_type(&app.input, twin->config_id, GAMEPAD_TYPE_PLAYSTATION);
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_XBOX, announce(&input, nintendo));
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_PS, announce(&input, twin));
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_PS, announce(&input, sony));

    /* One for all: the individual ones are forgotten. */
    app_input_set_gamepad_type(&app.input, NULL, GAMEPAD_TYPE_NINTENDO);
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_NINTENDO, announce(&input, nintendo));
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_NINTENDO, announce(&input, twin));
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_NINTENDO, announce(&input, sony));
    detachAll();
}

void test_type_survives_reconnection(void) {
    stream_input_t input = {.input = &app.input, .started = true};
    app_gamepad_state_t *pad = attachSwitchPro();
    app_input_set_gamepad_type(&app.input, pad->config_id, GAMEPAD_TYPE_XBOX);
    detachAll();
    app_gamepad_state_t *other = attachDualSense();
    pad = attachSwitchPro();
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_PS, announce(&input, other));
    TEST_ASSERT_EQUAL_INT(LI_CTYPE_XBOX, announce(&input, pad));
    detachAll();
}

#else

void test_needs_virtual_joysticks(void) {
    TEST_IGNORE_MESSAGE("SDL_JoystickAttachVirtualEx needs SDL 2.24");
}

#endif

int main(void) {
    UNITY_BEGIN();
#if SDL_VERSION_ATLEAST(2, 24, 0)
    RUN_TEST(test_forced_nintendo_pad_is_sent_by_position);
    RUN_TEST(test_forced_positional_pads_keep_their_faces);
    RUN_TEST(test_each_controller_has_its_own_type);
    RUN_TEST(test_type_survives_reconnection);
#else
    RUN_TEST(test_needs_virtual_joysticks);
#endif
    return UNITY_END();
}
