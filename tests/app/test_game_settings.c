#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"
#include "profile/game_settings.h"

#define HOST "3614FCF6-FF9D-7708-9913-CE84A8B2B504"

static char dir[] = "/tmp/aurora-games-XXXXXX";

void setUp() {
    strcpy(dir, "/tmp/aurora-games-XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    game_settings_init(dir);
}

void tearDown() {
    game_settings_deinit();
    char path[64];
    snprintf(path, sizeof(path), "%s/games.ini", dir);
    unlink(path);
    rmdir(dir);
}

void testSurvivesARestart() {
    const game_settings_t hevc = {3584, 2016, 11989, 240000, GAME_CODEC_HEVC};
    const game_settings_t av1 = {.codec = GAME_CODEC_AV1};
    TEST_ASSERT_TRUE(game_settings_set(HOST, -2147483647, &hevc));
    TEST_ASSERT_TRUE(game_settings_set(HOST, 2147483647, &av1));
    game_settings_init(dir);
    game_settings_t read = game_settings_get(HOST, -2147483647);
    TEST_ASSERT_EQUAL_MEMORY(&hevc, &read, sizeof(read));
    read = game_settings_get(HOST, 2147483647);
    TEST_ASSERT_EQUAL_MEMORY(&av1, &read, sizeof(read));
    read = game_settings_get(HOST, 1);
    TEST_ASSERT_TRUE(game_settings_is_default(&read));
}

void testDefaultsRemoveTheGame() {
    const game_settings_t set = {.bitrate = 180000}, none = {0};
    game_settings_set(HOST, 1, &set);
    game_settings_set(HOST, 2, &set);
    TEST_ASSERT_TRUE(game_settings_set(HOST, 1, &none));
    game_settings_init(dir);
    game_settings_t read = game_settings_get(HOST, 1);
    TEST_ASSERT_TRUE(game_settings_is_default(&read));
    TEST_ASSERT_EQUAL_INT(180000, game_settings_get(HOST, 2).bitrate);
}

void testOnlyWhatTheGameSetsIsChanged() {
    app_settings_t config = {.stream = {.width = 3840, .height = 2160, .fps = 120, .bitrate = 150000},
            .av1 = true, .client_refresh_rate_x100 = 11989};
    const game_settings_t bitrate = {.bitrate = 200000};
    game_settings_apply(&bitrate, &config);
    TEST_ASSERT_EQUAL_INT(200000, config.stream.bitrate);
    TEST_ASSERT_EQUAL_INT(3840, config.stream.width);
    TEST_ASSERT_EQUAL_INT(11989, config.client_refresh_rate_x100);
    TEST_ASSERT_TRUE(config.av1);

    const game_settings_t hevc = {3584, 2016, 6000, 0, GAME_CODEC_HEVC};
    game_settings_apply(&hevc, &config);
    TEST_ASSERT_EQUAL_INT(2016, config.stream.height);
    TEST_ASSERT_EQUAL_INT(60, config.stream.fps);
    TEST_ASSERT_EQUAL_INT(0, config.client_refresh_rate_x100);
    TEST_ASSERT_TRUE(config.hevc);
    TEST_ASSERT_FALSE(config.av1);
}

void testAnyFrameRate() {
    TEST_ASSERT_EQUAL_INT(11989, game_settings_parse_fps("119.89"));
    TEST_ASSERT_EQUAL_INT(12000, game_settings_parse_fps("120"));
    TEST_ASSERT_EQUAL_INT(GAME_FPS_MIN_X100, game_settings_parse_fps("1"));
    TEST_ASSERT_EQUAL_INT(GAME_FPS_MAX_X100, game_settings_parse_fps("999999"));
    TEST_ASSERT_EQUAL_INT(0, game_settings_parse_fps(""));
    TEST_ASSERT_EQUAL_INT(0, game_settings_parse_fps("."));
    char text[16];
    game_settings_format_fps(11905, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("119.05", text);

    /* What is chosen for a game passes the limits of the general frame rate untouched. */
    app_settings_t config = {.stream = {.fps = 120}, .client_refresh_rate_x100 = 11989};
    const game_settings_t fast = {.fps_x100 = 16500}, exact = {.fps_x100 = 11988};
    game_settings_apply(&fast, &config);
    settings_reconcile_refresh_rate(&config);
    TEST_ASSERT_EQUAL_INT(165, config.stream.fps);
    TEST_ASSERT_EQUAL_INT(0, config.client_refresh_rate_x100);
    game_settings_apply(&exact, &config);
    settings_reconcile_refresh_rate(&config);
    TEST_ASSERT_EQUAL_INT(120, config.stream.fps);
    TEST_ASSERT_EQUAL_INT(11988, config.client_refresh_rate_x100);
}

void testSummary() {
    char text[96];
    const game_settings_t all = {3584, 2016, 11989, 240000, GAME_CODEC_HEVC}, none = {0};
    game_settings_summary(&all, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("3584 x 2016 \xC2\xB7 119.89 FPS \xC2\xB7 240 Mbps \xC2\xB7 HEVC", text);
    game_settings_summary(&none, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("", text);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(testSurvivesARestart);
    RUN_TEST(testDefaultsRemoveTheGame);
    RUN_TEST(testOnlyWhatTheGameSetsIsChanged);
    RUN_TEST(testAnyFrameRate);
    RUN_TEST(testSummary);
    return UNITY_END();
}
