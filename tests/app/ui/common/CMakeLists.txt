add_unit_test(test_button_hint test_button_hint.c)
target_link_libraries(test_button_hint PRIVATE moonlight-test-e2e)


add_unit_test(test_gamepad_type test_gamepad_type.c)
target_link_libraries(test_gamepad_type PRIVATE moonlight-test-e2e)
target_link_options(test_gamepad_type PRIVATE
        -Wl,--wrap=LiSendControllerArrivalEvent -Wl,--wrap=LiSendMultiControllerEvent)
