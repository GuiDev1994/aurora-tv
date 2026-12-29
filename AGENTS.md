# AGENTS.md

Guidance for AI coding agents working in this repository.

## What this is

Aurora (`com.aurora.gamestream`) is a fork of mariotaku's moonlight-tv: a GameStream
client in C11 whose primary target is LG webOS TVs, with a desktop Linux build kept
for development. CMake build, SDL2 + LVGL v8 UI, gettext i18n. `TARGET_WEBOS` is
auto-detected from the toolchain triple (`arm-webos-linux-gnueabi`) and gates a lot
of behaviour in the root `CMakeLists.txt`.

Upstream's Raspberry Pi and Steam Link CI targets have been removed from this fork —
only webOS and desktop are built.

## Build

Submodules are required, and `nanors` is nested inside `moonlight-common-c`, so always
clone/update with `--recursive`.

Desktop Linux:

```bash
sudo apt-get install libsdl2-dev libsdl2-image-dev libopus-dev libcurl4-openssl-dev uuid-dev \
  libavcodec-dev libavutil-dev libexpat1-dev libmbedtls-dev libfontconfig1-dev gettext
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DTARGET_DESKTOP=ON
cmake --build build
```

webOS, from Windows via WSL (this is the path that is actually used here — it downloads
and caches the buildroot NDK on first run). The distro must be Ubuntu 24.04+; use
`-d Ubuntu-24.04` if your `Ubuntu` distro is older:

```bash
wsl -d Ubuntu -- python3 /mnt/c/.../scripts/webos/run_wsl_build.py RelWithDebInfo
```

Gotchas:

- The NDK (`2026.08-webos`, gcc 16) needs glibc ≥ 2.36 on the build host: Ubuntu 24.04+,
  not 22.04. Every NDK release ships the same archive and directory name, so local SDK
  caches are keyed by version — keep it that way when bumping the tag.
- `gettext` (msgfmt) is a hard configure-time `FATAL_ERROR` for non-webOS builds
  (`cmake/MoonlightI18n.cmake`). webOS builds skip gettext and convert `.po` →
  `cstrings.json` at package time via `scripts/webos/po2json.awk`.
- WSL `/tmp` is wiped between separate `wsl` invocations. CPack often cannot write to
  the `/mnt/c` dist directory and falls back to `/tmp/aurora-cpack-out`, so **build and
  deploy must happen inside a single `wsl` call** or the IPK disappears.
- Changes to streaming behaviour can only be validated on a real device against a real
  host. CI proves compilation, nothing more.
- Aurora needs webOS 5 or newer. webOS 4 and older ship curl only as `libcurl.so.5`; the
  `commons-curl-abi-fix` shim that bridged that made the C5 fail to start and was removed
  in v1.3.1. Don't bring it back. The CI compatibility check runs with `-r '>=5'`.

## Tests

`BUILD_TESTS` defaults to ON for desktop, OFF for webOS. Unity framework; tests link
against `moonlight-lib`.

```bash
cmake --build build && ctest --test-dir build
ctest --test-dir build -R test_settings
xvfb-run ctest -C Debug          # e2e tests create SDL windows
```

## Architecture

Three layers, dependency-ordered:

1. **Protocol / backend** — `core/moonlight-common-c` (Limelight `Li*` API, decode
   units, input) and `core/libgamestream` (GameStream pairing/launch). `src/app/backend/`
   adds `pcmanager` (discovery, pairing, WoL) and `apploader` (game list + covers).
2. **Session** — `src/app/stream/`. `session.c` owns lifecycle/config;
   `video/session_video.c` and `audio/session_audio.c` are the Limelight callbacks that
   feed **SS4S** (`third_party/ss4s`), which picks an output driver at runtime. On a C5/G5
   (webOS 25) the selected module is `ndl-webos5`.
3. **UI** — `src/app/ui/` on LVGL v8 (mariotaku fork, SDL renderer). Fragment-based:
   `launcher/`, `settings/panes/`, `streaming/`.

Cross-cutting mechanics worth knowing before touching anything:

- **Main loop** (`app.c`): `app_process_events` + `lv_task_handler` + `SDL_Delay(1)` at
  ~1 kHz. The 1 ms cadence and `LV_INDEV_DEF_READ_PERIOD 1` are deliberate — this is the
  input-latency floor. Don't "optimize" it upward.
- **Event bus** (`util/bus.h`): cross-thread work reaches the main thread as
  `SDL_USEREVENT`s. Dispatch runs inside `SDL_FilterEvents`, which holds SDL's event-queue
  mutex — long work in a bus callback stalls every thread that pushes events.
- **Timing units**: `DECODE_UNIT.receiveTimeUs`/`enqueueTimeUs`/`presentationTimeUs` are
  microseconds and share an epoch with `LiGetMicroseconds()` only because both resolve to
  `PltGetMicroseconds()`. Re-verify on every moonlight-common-c bump.
- **Direct submit**: video sets `CAPABILITY_DIRECT_SUBMIT`, so `submitDecodeUnit` runs on
  the RTP receive thread. Anything that blocks in the feed path stops the socket from
  being drained. Audio sets it too. v1.2.3–v1.3.3 had it off for every mode: Limelight then queues audio in a
  30-packet LBQ and flushes all 150 ms when it overflows, and #108 reports cuts from exactly v1.2.3.
- **Remote Settings / "..." buttons**: they are system key actions that launch an app over
  Aurora, so `SDL_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP=false` silences them everywhere
  (verified on a C5 in v1.3.5). `app_init` leaves it `true`; it goes `false` only during a stream
  with Input → "Block LG Gaming Portal while streaming" (webOS 26 View button). Don't set it
  `false` globally again. The stream also takes no `SDL_SetWindowKeyboardGrab` on webOS (it
  becomes a `zwp_keyboard_shortcuts_inhibitor`); Home/Back/Exit/super come through the
  access-policy hints in `app_init`.
- **Gamepad hotplug** (`input/input_gamepad.c`): Aurora's own DualSense code (hidraw fd, Bluetooth
  audio/haptic probe, lightbar, triggers) runs only with Gamepad settings → "DualSense features"
  (`dualsense_audio`) on; off, the pad is SDL's alone. A pad turned on while Aurora runs gets it
  `GAMEPAD_EXTRAS_DELAY_MS` (2 s) after SDL opens it (`app_input_gamepad_tick`), and is announced
  to the host only then, once. Pads present at start attach at once. A pad that arrives half-formed
  is retried 5 times, 700 ms apart. Suspects removed for pads that came back dead until Aurora quit
  (2026-12, confirmed fixed on the C5, not which one it was): an `SDL_Haptic` opened per connection and never closed,
  `bt_sniff.c` sending mode commands to a pad still connecting (now 5 s of settling), a trigger
  report written on disconnect, and `steam_ble.c` polling the Bluetooth service every 3 s (now only
  with a Valve input node present).
- **DualSense speaker over Bluetooth** (`platform/webos/dualsense_audio.c`, `writer_bt_main`): one
  0x36 report (512 host frames → one 480-sample Opus frame) every 10.67 ms, while Vibepollo sends
  240-frame blocks every 5 ms. The jitter buffer is the pad's own FIFO (the 10-report pre-fill);
  our ring sits near empty. When it holds less than one report the tick sends nothing and owes it
  (`spk_owed`, repaid as catch-up extras): zero-padding that report was the suspect for the small
  cuts (2026-12, not yet confirmed on the C5). "waited for host" in the counters line counts it.
- **Stream menu dock** (`streaming/streaming.view.c`): a panel on the right edge over the
  full-size video (the video no longer shrinks; `streaming_enter_overlay` is unused by it).
  Cards answer to quick buttons while it is open — Y keyboard, X mouse, LB shortcuts, RB pin
  stats — and the remote's colour keys still hit Quit / Mouse / Disconnect / Keyboard through
  `button_points`. Settings open from it as the same card the launcher uses
  (`settings_open_args_t.overlay`, `controller->embedded`), on `lv_layer_top()`; the dock keeps
  `overlay_showing` true meanwhile so the host gets no input. The "On-screen log" row under the
  cards toggles `util/log_overlay.c`; the log panel lives on `lv_layer_sys()`, leaves the dock's
  width free while the menu is open, and its close button is the row below Quit in `dock_navigate`.
  The main page nearly fills the 480 DPX of height: another row means shrinking something.
- **Stats overlay styles** (`streaming.view.c`, `stats_style` / `stats_position` in `[video]`):
  Detailed panel, Compact bar, or Micro pill (quality dot, FPS, decode time, temperature).
  Detailed ends with a frame pacing graph (`pacing_graph.c`): time between frames reaching the decoder, redrawn only with the
  other stats, once a second.
  `streaming_stats_fit` places all three: six spots (corners plus top/bottom centre; the bar
  only uses top/bottom), shifted off the dock while unpinned. The micro pill hides its two
  buttons while pinned, and `dock_navigate` skips them then. The old `show_stats_compact`
  key is read once as Compact.
- **Gamepad keys in the UI** (`lvgl/input/lv_drv_sdl_key.c`, `ui/common/button_hint.h`): A ENTER,
  B ESC, X `LV_KEY_DEL`, Y `LV_KEY_BACKSPACE`, LB `LV_KEY_HOME`, RB `LV_KEY_END` (`UI_KEY_*`).
  `button_hint_cap`/`button_hint_bar_*` draw the caps and follow "Swap ABXY". Y on a game
  opens its options menu. The caps draw themselves from the settings ("Controller layout",
  `controller_layout`: Auto, Xbox, PlayStation or Nintendo, from aurora-tv PR #122), so
  `button_hint_refresh_all()` is the whole update. The setting's only row is in Gamepad settings.
  Auto follows the pad used last (`app_input_track_gamepad_use`). It is only icons: the type sent
  to the host is `gamepad_type`. SDL names Nintendo buttons by label, not position
  (`input/controller_layout.h`). The PlayStation symbols use only filled rects and polygons: LVGL's SDL
  `lv_draw_line` crashed the app on the TV.
- **Gamepad settings** (`ui/common/gamepad_tester.c`, Settings → Input, first row): the live
  tester drawing beside a list (layout, `gamepad_type` "Controller type sent to the PC", ABXY,
  deadzone, battery, DualSense audio). Arrows/A/B drive the list; "Test all buttons" hands every
  button to the test until B is held 1 s or the remote's Back. `gamepad_type` overrides the
  `LI_CTYPE_*` in `stream_input_send_gamepad_arrive`; `[gamepad_types]` holds the ones picked for a
  single pad, by `config_id` (vendor, product and serial, or the GUID). Always change them through
  `app_input_set_gamepad_type`, which announces the pad again during a stream. A forced type also
  sets `controller_remap`: hosts take face buttons by position, SDL gives Nintendo ones by label.
- **Network watch** (`stream/net_watch.c`, run by the session worker once a second): follows the
  stream's interface through its sysfs counters. The log gets two "Net" lines a minute (rates, errors,
  driver, USB speed; app memory, threads, open files) and one at once when nothing arrives for 5 s, the
  link drops or the interface vanishes; a stream that then ends in an error names the adapter in its
  dialog. It was added for a C5 (no root) whose USB Ethernet dies after 30+ minutes of play until the
  TV is powered off (2026-12, cause not found yet). `stream_priority.c` does nothing without root, so
  its USB tuning is not involved there. mDNS discovery is off during a stream.
- **Dolby Vision and Dolby Digital Plus: tried and removed** (2026-12, at the user's request). NDL signals neither,
  so both went through Starfish (`smp-webos`). Dolby Vision (HEVC HDR10 plus a fixed Profile 8.1 RPU, Kodi's
  `DolbyHdrInfo`) reached the TV as Dolby Vision, but the C5 usually kept the picture muted (frames displayed, no
  `mute-off win[0]` in the kernel log). No effect: `blankVideo` on and off, new decoder caps, and altering fps and
  height per frame. E-AC-3 from Vibepollo only added delay, and Starfish broke 5.1. Neither is worth retrying without
  an LG API for it. Keys `dolby_vision_test` and `dolby_audio` are ignored.
- **LG's player runs in our process**: NDL and Starfish build their GStreamer pipeline inside Aurora, so a hook on
  `GstBin::element-added` reaches the real sinks. NDL's video sink has app-type `DIRECTMEDIA`, `sync=0`, `low-delay=1`
  (free running, `lxvo_set_low_latency(2)`). Raising the audio sink's `nodelay-skip` to 160 ms for 5.1 was tried and
  removed with the rest. The kernel log (`vdisp`, `vdec` lines) is the best view of what is displayed on a rooted TV.
- **Decode time** (ss4s `modules/webos/common/aurora_decode_probe.c`): from the NDL feed call to the picture leaving
  LG's decoder, by a pad probe on its output, matched by timestamp. No probe means no number, never an estimate. The wait
  for the panel after that is not in it. The TV's temperature comes from `/proc/thermalinfo/soc_temperature`, which apps
  can read without root.
- **AUD after every HEVC frame** (`vdec_aud_after_frame`, NDL only): LG's decoder gave each picture back only 11.3 ms after
  the *next* frame went in, one frame late. An access unit delimiter appended to each frame ends that wait: 21.3-21.5 ms
  without it, 11.8-13.2 ms with it (C5, 3.6K 120, 2026-12, same connection, switching every 5 s). Filler data and trailing
  zeros did nothing. H.264 and AV1 not tried. What is left is LG's chip: 9 ms at 2K or in light 4K
  scenes (32 Mbps), up to 15 ms in heavy 4K 120. Aurora itself adds 0.15 ms between the last packet and the decoder.
- **Decoder backlog** (ss4s `aurora_decode_backlog.c`, NDL only): this is the old "4K delay that keeps growing". LG's player
  queues compressed frames without limit and no NDL call says so. Measured on the C5 (2026-12-28, HEVC 4K 120, 246 Mbps): 8-9 ms and
  no queue in light scenes, about 111 of 120 frames decoded in heavy ones, so 70 ms more every second. The decode probe sees it: when for 0.1 s at
  least 3 frames and 25 ms more than the stream's best stay inside, frames are withheld until the queue is nearly gone (`SS4S_VIDEO_FEED_HELD`,
  `DR_FRAME_HELD` in our moonlight-common-c), and with the last of them (`..._SKIPPED`) the host is asked once to go on from the last frame that
  went in, as after a network loss (reference frame invalidation, now on for AV1 too). Asking at the first withheld frame was tried on the C5
  and was worse: the answer came with the queue still there and was withheld too, Vibepollo fell back to an I-frame, and it looped 6 times a
  second at 87 fps. Before that, a keyframe every 5 s let the delay reach 0.5-1 s. The present
  version on the C5 (The Occultist, AV1 4K 120 at 150 Mbps): delay near 50 ms, but in the heavy scene 77-98 fps decoded and a gap of about 70 ms
  three times a second, always resumed by an I-frame, since 7-18 frames are withheld and that is past what the host can go back. It never blocks the feed: that is the RTP thread. Lowering the bitrate by itself
  through the host's `/bitrate` was tried and removed the same day at the user's request: it held 120 fps only from 246 down to 123 Mbps, and
  looked bad. 3584x2016 at 240 Mbps has no queue at all: the decoder's limit is about that many pixels per second.
- **Decoder that dies** (ss4s `aurora_decode_stall.c`, NDL only): on 2026-12-29 an AV1 4K 120 stream on the C5 kept its sound and lost
  the picture. The kernel log had `syntop_reset: reset vdec2 done` at that moment: LG's firmware reset the decoder core, no frame was shown
  after it, and NDL went on accepting frames without an error. 12 frames in and none out for 0.3 s now asks the host for an IDR, and 0.7 s more
  without a picture loads the player again inside the stream (HDR info sent again, first frame must be an IDR). The IDR was enough in the three
  hangs seen since (picture back within about 0.35 s); the reload has not been needed by a real hang yet. It seems to have worked once (2026-12-29), when a test stopped the display: the picture came back by itself with a new player. Two of them were recorded:
  1-2 frames inside until the moment it stopped, no queue cut in the 200 s before the first and none in that stream before the second, no lost
  frame. So the queue guard, reference frame invalidation and the network are not the trigger; the cause is still unknown.
- **AV1 colours that smear after minutes** (C5, 2026-12-29, Control 4K 120): chroma only, luma stays sharp, `error_blocks` 0, seen 180 s and
  22000 P-frames after the last IDR with nothing lost. An IDR clears it, hence "Periodic decoder refresh" (20-30 s). Encoder or decoder: not known.
- **What the AV1 stream looks like** (Vibepollo with NVENC, 2878 frame headers read from the TV's memory on 2026-12-29): every frame has two tiles, one above
  the other, 1024 and 1136 lines high, which fits NVENC split frame encoding (two encoders side by side). LG's decoder reports one core for it. Whether the
  tiles have to do with the hangs or the smeared colours is the next thing to test, by turning the split off on the PC.
- **LG's player setup** (ss4s `aurora_player_setup.c`, NDL only): the player gives its decoder and sink a `resource-info` structure whose
  `hfr` and `max-frame-rate` come from the TV's codec table (`/etc/umediaserver/device_codec_capability_config.json`: AV1 60, H.265 120).
  For AV1 above 60 fps they are changed on their way in, by wrapping the class's `set_property`. AV1 is confirmed on the C5 (2026-12-28,
  3840x2160 HDR, 150 Mbps): `init_codec` reads `av1,lowdelay,hfr ... fr 120/1`, 2404 frames shown in 20 s and 2 dropped in 5 minutes, no decoder
  queue. Count frames in `vdisp` (`f` between two lines): its `p60.00` label stays at 60 even then.
  That label, and the "4K 60" in the TV's own info, come from the rate written on each decoded frame, which is unknown (0/1) for AV1.
  `AuroraPlayerSetupFrame` writes the stream's rate there (offset 32 of the 188-byte frame info): since then the C5
  logs `p120.00` and `Vfreq: 1200`. LG's reported picture latency stayed at 17 ms. `vdisp` drops went from about 1.5 to 4.5 per 20 s, in
  different games, so not a like for like comparison.
  Tried and removed (2026-12-28): writing `timing_info` into the AV1 sequence header (alone it left the TV at 60 Hz) and asking for
  `vdec-monopolize` on 4K HEVC, never seen to help.
- **pbnjson**: `jdomparser_get_result()` returns its own reference: `j_release()` it as well as
  releasing the parser. Aurora leaked the Bluetooth device list every few seconds without it.
- **Upstream PRs already covered** (2026-12): moonlight-tv #652 (hide the TV pointer) and #649
  (Bluetooth mouse and keyboard on webOS 6) are in. #657's Apollo Extended controller request sets
  capability bits 0xEC00, which include `LI_CCAP_HAPTICS_PCM` and `LI_CCAP_PS_SPEAKER_PCM`: don't
  port it, it would break DualSense haptics and speaker.
- **On-screen keyboard** (`streaming/soft_keyboard.c`, `soft_keyboard_layouts.h`): ProsperoLight's
  full-size US / ABNT2 keyboard as one self-drawn widget, keys sent as Windows VKs by position
  (ABNT2's own keys non-normalized). Keys can span rows (`height`: keypad Enter and +, ABNT2 Enter); navigation and
  hit tests go by position, so `row_offsets` only orders the table. A key that goes down is drawn
  pushed in, in blue, with a bubble of its label, and fades out after (`kbd_feedback_*`); the
  remote's pointer picks the selected key as it moves (`kbd_timer_cb`). Closing always goes through `kbd_close` /
  `soft_keyboard_request_close()`: never `lv_async_call_cancel` an async call from inside itself
  (LVGL frees its info twice), and don't delete the keyboard from a bus callback.
- **Picture calibration** (`platform/webos/picture_calibration.c`, stream menu → Settings):
  ProsperoLight's offsets cannot go into a shader on the NDL plane, so they go one of two ways
  (Settings "Picture calibration method": Automatic / TV / Film). TV: added to the TV's own picture
  settings for the stream and restored before Game mode is, through Homebrew Channel root exec or,
  without root, the TV's control API on localhost (`lg_ssap.c`: SSAP over wss 3001 / ws 3000, LG
  remote app's public manifest, client key in `lg_ssap_key` in the config dir; picture keys are
  written through an alert whose onclose runs `setSystemSettings`, as bscpylgtv does). The TV asks
  the user once, and only when an offset first leaves zero. Film (`ui/streaming/picture_film.c`):
  translucent layers over the video, which can only darken, lift blacks, tint and lower
  contrast/saturation. Automatic uses the film until the TV path is active. Suspended and re-read
  around the HDR picture-mode switch. A row of it shows ProsperoLight's test pattern beside the menu.
- **Shortcuts** (`util/shortcuts.c`, `streaming/shortcut_editor.c`): built-in Windows shortcuts
  plus up to 16 custom ones, each its own key in an `[shortcuts]` section of `aurora.ini`
  (`shortcutN = Name|CTRL+SHIFT+ESC`; one key per shortcut because inih caps line length). They
  are managed only from the stream menu, so there is no settings pane for them.
  `keyboard_input_send_shortcut` presses in order; `keyboard_input_shortcut_tick` releases in reverse 50 ms later.
- **Wake-on-LAN** (`launcher/apps.controller.c`, `wake_retry_*`): "Wake" shows the "Waking computer"
  screen at once (spinner, elapsed time, Cancel) and polls the host, one request at a time, until
  it answers or two minutes pass. `worker_wol` only sends the packets and must not wait. With Host →
  "Reconnect automatically after Wake" (`wol_keep_retrying`, on by default) off, the screen still
  shows, with Retry and Cancel, and nothing polls.
- **Quitting and switching games**: `pcmanager_quit_host_app` (worker threads only) asks the host whether the app closed
  and cancels a second time if not; use it rather than `gs_quit_app`. Choosing another game while one runs asks first
  (`launcher_start_game`), then quits and starts the new one from `quitgame_cb`.
- **Settings of one game** (`profile/game_settings.c`, game options menu → "Stream settings"): resolution, frame rate, bitrate and codec,
  each either its own or "Default". They live in `games.ini`, one `[<host uuid>_<app id>]` section per game with only the keys it sets. `fps` takes decimals (`119.89`) and is used as it is, past the 120 fps limit of the general
  setting too (`exact_frame_rate`); the dialog's list has the general rate in it when that is not a preset, and "Custom FPS" types any from 10 to 240.
  `app_session_begin` applies them to a copy of the settings for that stream, so `app_configuration` keeps the general ones: stream code that
  needs the real codec, size or fps must read `session->config.stream`. The ID is the host's, and Sunshine-family hosts may change it when the
  app's name or cover changes; the game then follows the general settings again.
- **Game grid** (`launcher/apps.controller.c`): `lv_gridview` cannot change its column count
  in place (`clear_rows()` skips the last row and the focused item), and `appitem_view()`
  sizes tiles only once. So when the "Game grid" setting (`launcher_grid_rows`) changes,
  Settings sends `USER_LAUNCHER_GRID_CHANGED` on close and the apps fragment recreates
  its view.

## Settings — the part that will bite you

Adding a setting means touching five places: the `app_settings_t` field
(`app_settings.h`), the default in `settings_initialize`, `ini_write_*`, the
`INI_NAME_MATCH`/`INI_FULL_MATCH` parse branch, and a `pref_*` widget in a pane. The
global `app_configuration` aliases `&app->settings`.

**The trap**: `src/app/ui/settings/panes/` does not decide what is visible. The
`entries[]` array in `settings.controller.c` does, and it registers only four panes —
Stream (`basic.pane.c`), Input, Host and Experimental. A pane that is compiled but not
in `entries[]` is dead UI; a setting placed there is invisible with no build error.
This fork already lost `video.pane.c` and `audio.pane.c` to exactly that (deleted).
Experimental settings belong in `experimental.pane.c`. Settings users should find right
away go in `basic.pane.c`: the launcher's settings overlay shows it inline as the main
list, and Input/Host/Experimental only as submenu rows below it.

Settings are stored in `aurora.ini` in the config dir (`CONF_NAME_SETTINGS`). Builds before
the rename used `moonlight.ini`; `settings_read()` moves it to `aurora.ini` once, if
`aurora.ini` does not exist yet.

Retired INI keys are collected in a shared "legacy keys ignored" branch in
`app_settings.c` so old config files don't warn — add to it rather than dropping the key.

## Translations (i18n)

Two backends behind `locstr()` (`util/i18n.h`): desktop uses gettext
(`platform/common/i18n_gettext.c`, `.mo` built by `msgfmt`); webOS uses libwebosi18n's
`ResBundle` (`platform/webos/i18n_webos.c`) on `cstrings.json` files that
`scripts/webos/po2json.awk` generates at package time. po2json skips empty `msgstr`, so an
untranslated string just falls back to English.

**A language only ships when three names agree**: the `src/i18n/<code>/` directory, its
entry in `I18N_LOCALES` (root `CMakeLists.txt`), and its `i18n_locales[]` code in
`i18n_common.c`. Upstream moonlight-tv never showed Spanish with "System Language" because
`es-ES` was missing from `I18N_LOCALES` and the entry was `es`. This fork fixed that in
v1.2.9 (`d9ae5edc`). `PackageWebOS.cmake` installs `es-ES` as `resources/es/ES/cstrings.json`.

Locale resolution on webOS (verified against webosose/libwebosi18n
`ResBundle::loadAllTranslations`):

- `resBundle_createWithRootPath(locale, "cstrings.json", root)` appends `/resources` itself
  and merges `<root>/resources/<lang>/` and `<root>/resources/<lang>/<region>/`.
- `app_init_locale` (`app_webos.c`) reads `localeInfo.locales.UI` from
  `com.webos.settingsservice/getSystemSettings`, then falls back to `SDL_GetPreferredLocales`
  and then `$LANG`. Every tag goes through `i18n_entry()`: an exact match wins, otherwise
  any `xx-YY` entry with the same language does, so `es-MX` loads `es-ES`.
- `bundle_is_translated()` rejects a catalog unless `[Localized Language]` or `Cancel` is
  translated. Keep both translated in every `.po`. `[Localized Language]` is the language's
  own name (`Español (España)`), not a literal translation of the words.

**Extraction traps** — xgettext only picks up `locstr("...")` and `translatable("...")` with
a literal argument:

- A literal that reaches `locstr(var)` through a variable (option tables, button arrays for
  `lv_msgbox_create_i18n`) must be wrapped in `translatable()` where it is defined.
  Otherwise it is never extracted and stays English with no build error.
- `streaming_error()` and `app_fatal_error()` translate their format and title internally.
  Pass `translatable("...")` at the call site. `streaming_error(s, code, "")` clears the
  message and must not reach `locstr` (`gettext("")` returns the `.po` header).
- Translated format strings must keep the same conversion specifiers in the same order.
- Debug-only text (log overlay, compact stats tokens like `RTT`/`FD`, soft-keyboard key caps)
  is intentionally left in English.

**Runtime costs**: on webOS `resBundle_getLocString` returns a fresh `strdup` that
`locstr()` never frees. Keep `locstr` out of per-frame paths, and translate once per
session, like `session_audio.c` does for the channel label. The detailed stats panel
already leaks a few bytes per ~1 Hz refresh (`locstr("total")`, `locstr("not available")`).
`locstr` is called from worker threads (connection callbacks, session worker). Both
backends do a read-only lookup there, so that is safe.

Updating catalogs:

```bash
cmake --build build --target i18n-update-pot   # xgettext over src/, needs gettext
msgmerge --update src/i18n/<lang>/messages.po src/i18n/messages.pot
```

The `i18n-merge-po` target only merges `ja`, so don't rely on it. Until 2026-10 the `.pot`
was stale and still carried strings from the deleted video/audio panes. Since then `es-ES`
is complete (209/209). The rest only partly cover the current `.pot` (pt-BR 105, fr 87,
zh-CN 80, others fewer; ko/uk/zh-TW 0) and are not merged against it yet.
Spanish (Spain) conventions: formal *usted*; "transmisión" for streaming; "mando" for
gamepad and "mando a distancia" for the remote; "ratón"; "ordenador"; `«»` quotes; "host"
left as is. Long Spanish labels can overflow TV rows, so check them on the device.

## 5.1 audio (C5 + eARC) — verified, do not invert

Three conventions exist: GFE native, Moonlight WAVE (`FL FR C LFE RL RR`), and
webOS NDL passthrough `{0,1,4,5,2,3}` (FL FR SL SR FC LFE packed as
`surroundParams=642014523`).

What is live on HEAD (same as upstream moonlight-tv; user validated original
Moonlight on their eARC setup — Aurora's client PCM + RemapPcm51 path was wrong):

| Path | What it does | Result |
|------|----------------|--------|
| `surroundParams=642014523` in `session_worker.c` | Host advertises the mapping `IsOpusPassthroughSupported()` already expects | Required. Nulling it (v1.2.0–1.2.3) forced `opus_fix` re-encode and wrong speakers. |
| NDL Opus passthrough | Opus preferred when SS4S advertises it and host mapping matches | Correct 5.1 on user's setup. Do **not** force client PCM or RemapPcm51. |

"Re-encode 5.1 audio" (`surround_51_reencode`: ss4s `opus_fix` into NDL's own layout) was removed in 2026-12:
the cuts stayed. `opus_fix` remains only for a host whose 5.1 mapping NDL cannot take. Passthrough is the one 5.1 path.

Client PCM 5.1 ("5.1 audio mode" → PCM) was removed in 2026-12: it stopped the cuts but LG's
6-channel PCM path is not discrete on LG bars (FL RR FR RL C LFE left RL silent and RR in the
front; FL FR SL SR C LFE swapped fronts/rears; WAVE order silenced the Sub). `surround_51_mode`
and `surround_pcm` are ignored INI keys.

**Cuts (#80) — what did NOT fix them on the C5 (2026-12, all removed):** a fixed stamp lead
(`audio_lead_ms`, up to 60 ms), sequential per-frame stamps with shedding
(`audio_sequential_pts`), pts 0 on `NDL_DirectAudioPlay` (Nightjar), dropping
`continuousAudio=1` from the launch, and 10 ms Opus packets (`CAPABILITY_SLOW_OPUS_DECODER`).
Their INI keys sit in the legacy-ignored branch. The NDL plane is back to the plain rule: stamp
on the player clock, never below the last stamp (punktfunk, lead 0); "Audio feed 1s" still logs
packets, repeated stamps, max gap and PLC. Client PCM was the only thing that stopped the
cuts, with the wrong speakers. Don't retry any of the above.

**7.1 is not possible on webOS** (checked 2026-11 against punktfunk/client-webos, measured on a
G5 → Denon AVR): NDL's Opus plane decodes stereo or this one 5.1 layout only, NDL PCM 6ch plays
but the AVR reports 2.0, and SDL audio is folded to 2ch by webOS. `ndl-webos5` advertising
`maxChannels = 6` is correct; don't raise it. No other moonlight-tv/ss4s fork changes audio.

Do **not** send Sunshine `surround-params` a second time on top of `642014523`.
Do not "fix" 5.1 by deleting `surroundParams` again.

## webOS frame pacing — read before attempting

Pan microstutter on the C5 has resisted a long series of attempts. What is already
ruled out, so nobody repeats it:

| Attempt | Result |
|---------|--------|
| PTS grid snapping (`SS4S_SMOOTH_PACING`) | no change |
| Host PTS mapping (`SS4S_SMOOTH_PACING_HOST_ONLY`) | no change |
| Presentation offset (`SS4S_PRESENTATION_OFFSET_US`) | no change |
| Panel-phase clock (`SS4S_PANEL_PHASE_PACING`) | no change |
| Holding the Feed call on a frame grid ("V-Sync gate") | no change, removed |
| Future PTS / render-buffer V-Sync (`render_queue_frames`) | no change on C5 (buffer stays empty; PTS ignored); option removed — made PAN hitch worse |
| Clearing `CAPABILITY_DIRECT_SUBMIT` (decoder thread) | **worse**: decoded FPS 115–118 and real stutter; restore direct submit |
| 4K 120 @ 270 Mbps | **accumulating delay** (USB2 + decode queue). 80 Mbps 4K is stable; 120 Mbps slight drift |
| Bitrate 270 → below 100 Mbps (3.6K pan hitch) | no change |
| 120 Hz vs 119.94 Hz | no change |
| Host-clock cadence pacing (punktfunk-style: host PTS → NDL clock, p98 jitter cushion, +0–2 frames), with primed Opus audio plane | no change: PTS led arrival by up to 40 ms yet render queue stayed 0–2; C5 NDL HEVC presents on arrival. Removed |
| Frame drop threshold 2/3 armed before load (#101, `videoRenderQueueThreshold` reaches the esplayer payload) | **4K120 delay unchanged** (2026-10-26, Auto/2/3). Render queue stays 0–1, so the threshold never fires. Reverted in v1.3.3 (ss4s `623e1c1`) |

| "Free-run video" (pts 0 on `NDL_DirectVideoPlay`, Nightjar-style) | same pan microstutter (2026-12); option removed, `video_pts_zero` is an ignored key |
| NTSC refresh 119.88 (`use_ntsc_refresh`) | no change (2026-12); option removed, ignored key, presets send integer fps |

**Verdict (2026-12):** the remaining pan microstutter ("90% smooth", one frame off now and then,
at 60 and 120 fps, Wi-Fi and USB Ethernet alike, rx/decode a steady 120, RQ always 1) shows
the same in **Nightjar on the same C5**, while the same host (Vibepollo + RTSS) is perfectly
smooth on a PS5 (ProsperoLight, VRR) and on Android. It is the webOS app video path: frames
present on arrival with no panel vsync exposed, so the PC/panel clock phase drifts and a frame
lands on the wrong vsync. Not fixable in the client; don't reopen it without a new NDL/vsync
API. NTSC 119.88 on both ends changed nothing either.

**New measurement (2026-12-27), partly against the verdict above:** on the rooted C5 the panel runs at 119.89 Hz
(`DE2VSYNC` in `/proc/interrupts`) while a 120 fps stream arrives at about 120.08. The kernel log's `vdisp ... monitor`
line counts displayed (`o`) and dropped (`d`) frames: in every session with a full-rate host the TV dropped one frame
every 3.1 s and displayed 119.77. The rate mismatch alone explains one per 5 s; the rest is most likely arrival jitter
against a queue of 1-2 frames. "NTSC 119.88 changed nothing" was judged by eye, without this counter. Next test: Custom
FPS 119.89 (119.88 is cleared as a preset), which Vibepollo accepts (it only checks that it rounds to maxFPS) and hands
to RTSS as a fraction, reading `d` before and after.
 Done the same day: at 119.89 the TV dropped 0 frames in 85 s (at 120: about 31
per 100 s) and showed one new frame per refresh for the first 70 s, yet the user saw the same microstutter. So the
drops are real and fixable but are not what they notice. The panel is not running at 144 Hz: `DE2VSYNC` measures
119.89 idle, and the driver logs `Vfreq:1198` during the stream. A second 119.89 session (200 s) matched the rate too
(shown + dropped = panel refreshes) but dropped 4-5 frames and repeated as many every 20 s, with the queue at 1-2: the
likely reason is the phase between arrival and vsync, which a matched rate freezes at whatever the connection got.
The PC was even in that log ("host" odd 0-1 while panning), so it is not the first suspect. Not yet known: whether the
user feels the difference between a session with and without drops. Check that before writing a phase control.
**Panel sync, tried and removed (2026-12-29):** `DE2VSYNC` in `/proc/interrupts` is readable by the app's user inside its jail, so the panel's real
refreshes can be followed without root. Decoded frames were held on the decoder's output pad until just after a refresh, never two for one. Dropped frames
went from 13.5 a minute to 0-3, but the wait was 6-7.5 ms on average, decode time p95 went from 8 to 25-29 ms, and the user saw it as worse.
**Why frames are dropped or repeated at all:** LG's driver runs the panel up to 0.19% away from the stream's rate, one way or the other for a whole
connection. `/proc/lxvo/vdisp/vsync` shows `phase_shift` stuck at 430 or -430 (`intv` 225206) with a `next_phase_shift` that looks like garbage. With
119.89 asked, one connection had the panel at 119.66 (13.5 drops a minute, no repeats) and the next at 120.12 (no drops, 15 repeats). Asking the PC for 119.66 on a
119.89 panel does not fix it for good: the panel takes its rate from the stream, so the pull follows. That run had 1.5 drops a minute, and the user still saw the
same pan microstutter. So drops and repeats are not what they notice. The stream had no repeated pictures either (24000 frames, none much smaller or
less compressed than its neighbours).
**Panel locked to the stream, tried and removed (2026-12-29):** the pull above has a known cause. LG's driver lines the panel up with
(picture's time stamp - TV clock) * 300, 32 bits, 0.19% at a time; the player marks every picture as having no stamp, so the stamp counts from 0
and the target is hours away, in a direction that depends on the moment the video starts (checked against several starts). Cure, without root: export
`lxvo_write_picture` from the executable (the sink finds it before liblxv's), and for every picture clear bit 0 at offset 172 of the handle and pass the TV
clock (ioctl 0x80087601, 90 kHz) as the stamp in ns, with `lxvo_set_basetime2(vo, now, now)` at the first one. Then ioctl 0x761b with 0 (the driver matches by
stamp; the pull ends within about 4 s) and, after that, 0x761b with 1 (one picture per refresh, queued, none dropped). Without stamps, 0 stops the picture.
Over 50 s of panning (Control, AV1 4K 119.89): panel 119.915, 0 drops, about 6 repeats a minute, queue about 1, decode time unchanged. **The user saw the
same pan microstutter.** The 0 and 1 steps were sent by hand from a root script, never from the app. So matching panel and stream rates is not the cure: don't rebuild this for the microstutter.
`RQ=-1` in the "live" log line only means `ndl-webos5` does not implement `GetVideoRenderQueueLength`. Up to v1.7.0
"D" there (and "Decoder latency") was queue length times frame interval, not decode time.

The 4K120 delay is the picture only: audio and input stay real time, and a phone decoding the
same host at 4K120 HDR 290 Mbps is fine. Frame diag shows arrival vs host PTS constant and feed
at 120 fps. Delay grows with pixels × bitrate (3712×2088 slower than 4K, 80 Mbps stable, 150+
grows), which points at the C5 HEVC decoder falling behind with input piling up before it. The
esplayer `Dropped Frames: x of N` count follows input, not decoder output, so it reads 120 fps
even then. ss4s `ndl-webos5` advertises `maxBitrate` 95 Mbps on high-end SoCs, and
`session_config_init` deliberately skips that cap on webOS.

3692×2076 ("3.7K") was in the resolution list for a while in 2026-12 and was removed: longer use on
the C5 at 120 fps showed the high delay too. 3584×2016 ("3.6K") is the limit there.

"Periodic decoder refresh" (`idr_refresh_interval_ms`, off by default, any codec since 2026-12-29: a user needs it in AV1, where Crash
Nitro Fueled ends up corrupted after a while, cause not found; it already did in HEVC or before 1.8.0, so AV1 reference frame invalidation did not start it) hitches by itself: on
the C5 at 10 s the "Pacing" line after the IDR showed host gaps up to 16.7–21.9 ms and 117–118 fps
in two of three cases. Check it is off before reading a pacing log.

Experimental → "Frame timing log" (`frame_diag`, `stream/video/session_pacing_diag.c`) is the
measurement to start from: one line a second with the spacing of the host's frame timestamps,
of arrival, of the Feed calls and the decoder latency range, plus "bunch" (an early frame next
to a late one, which shows as a repeat and a skip with no FPS change) and a verdict naming the
first stage that is uneven. The old flag file / `AURORA_FRAME_DIAG` still also log each late feed.

Facts that matter and are easy to get wrong:

- `lowDelayMode` is set in `smp_player.c` only. The **NDL module never sets it**, so any
  reasoning that starts "Starfish runs in lowDelayMode" does not apply to the C5 path.
- `session_worker.c` forces `SS4S_SMOOTH_PACING=0` and `SS4S_PANEL_PHASE_PACING=0`, which
  makes `SS4S_NDL_webOS5_NextVideoPts` return plain wall clock and leaves the entire
  smooth-pacing/offset machinery below it unreachable. Check the env before concluding a
  code path was tested.
- The NDL v2 video API is only `Play(buf, size, pts)`, `GetRenderBufferLength`,
  `FlushRenderBuffer` and `SetFrameDropThreshold`. PTS is milliseconds, which cannot
  represent an 8.333 ms period at 120 fps exactly.
- `NDL_DirectVideoGetRenderBufferLength` is the one real observable: if the renderer holds
  no frames it cannot align anything to vsync, and presentation phase just follows arrival.

## AV1 120 Hz (C5 NDL): works since 2026-12-28

For months AV1 was shown at 60 Hz whatever was fed (PTS-now, unique-ms, an 8 ms future grid, no frame-drop threshold and a feed thread
changed nothing). The cause was LG's codec table, not the decoder: see "LG's player setup" above. Keep the frame-drop threshold off for AV1.
At 4K 120 AV1 has kept up where HEVC falls behind (150 Mbps against 246, so not yet a like for like comparison).
Its limit is not pixels: The Occultist queued at 3840x2160, 3584x2016 and 2560x1440 alike (2026-12-28). Turning the camera at 4K, frames of
about 80 KB (120 Mbps set) decoded at 92-117 fps and 125 KB ones (150 Mbps) at 77-98, while 76-100 KB frames of calmer pictures ran at a steady 120.
Within that game movement and bitrate both count, but the picture counts most: Control at 4K with 180 Mbps set sends 135 KB frames and they
decode at a steady 120 fps with no queue and no cuts. Why an 80 KB frame of one game costs more than a 135 KB one of another is not known.
HEVC took far more: 111 fps at 4K with 246 Mbps, and no
queue at 3584x2016 with 240. For heavy games HEVC at 3584x2016 is the better choice; another game ran AV1 4K at 183 Mbps for 20 minutes with no queue.
Sweep on the C5 (2026-12-29, Control turning the camera non-stop, 119.89 Hz HDR, 40 s each, set bitrates, game checked full screen):
AV1 4K holds 220 Mbps (9.0 ms) and queues at 240; AV1 3584x2016 holds 220 and queues at 260; AV1 2560x1440 holds 260 and queues at 320. HEVC 4K
holds 180 (13.0 ms) and queues at 260; HEVC 3584x2016 holds 260 (13.7 ms); HEVC 2560x1440 held 400. HEVC uses about 70-80% of the set bitrate here, AV1 about
94%. Near 300 Mbps on the wire packets are lost, whatever the codec. 4 minutes each: AV1 4K 180 clean (7.7 ms); AV1 4K 200 had one decoder hang,
recovered in 0.32 s by the IDR. Two tiles or one made no difference to AV1's decode time at 2560x1440. A game that shrank for a lower resolution stays small
when the stream goes back to 4K, with black around it, which makes every number too good: look at a screenshot of each run.
To measure: `/proc/lxvdec/last_created/status` (root) has `frame_decoded`, `cpb_write`, `cpb_read` and `cpb_data`.

## Submodule / dependency notes

- `third_party/lvgl` is mariotaku's fork on an LVGL-v8 branch, intentionally divergent
  from upstream v9 — don't try to "update" it.
- `third_party/ss4s` and `third_party/commons` are the actively-maintained deps; `commons`
  provides `sps_parser` (H.264/HEVC only, so AV1 streams report no dimensions in stats).
- webOS video capability caps in ss4s are measured device limits, not guesses (streams
  above the cap crash some TVs) — don't raise them without hardware testing.
- `core/moonlight-common-c` is the GuiDev1994 fork and carries Aurora-only changes, among
  them the Rubylight link hints: `STREAM_CONFIGURATION.clientWireless`/`clientLinkMbps`
  become `x-rl-video[0].clientWireless` and `x-ss-video[0].pyrowaveLinkMbps` in the SDP
  (Sunshine-family hosts only). `stream/link_hint.c` fills them from sysfs. Rebasing the
  fork onto upstream must keep them. PyroWave itself is unusable on webOS (no Vulkan);
  the link hint applies to H.264/HEVC/AV1 pacing too and does not request it.
- Rubylight's bandwidth test lives in libgamestream: serverinfo's `BandwidthProbeVersion`
  gates `gs_probe_bandwidth` (`GET /bandwidth-probe`, 4 MiB, the host stops at 3 s, 409
  while a stream runs, 429 with `Retry-After`). The host menu's "Test connection speed"
  only offers to lower the bitrate to 80% of the link, never to raise it: Rubylight found
  Nightjar's automatic start-bitrate test worse on a shaped link. `app_gs_client_new` sets
  `User-Agent: Aurora/<version> (<platform>)`, which Rubylight lists per device; a request
  without one clears it there, so new `GS_CLIENT`s must keep going through that function.
- Rubylight's native API (`/api/native/v1` on the HTTPS port, paired certificate) is gated
  by serverinfo's `NativeApiVersion`, which is 1 only over paired HTTPS. Its errors are JSON
  bodies (`error.code`, `error.message` in plain English to show as is), and the shared curl
  handle sets `CURLOPT_FAILONERROR`, which drops them: go through `http_request_keep_body`. The
  host menu's "Restart PC" / "Shut down PC" read `GET /power` for a 30 s token and POST it
  (Rubylight 3.6+; 3.0–3.5 answer 404). The device needs Rubylight's per-device "Restart and
  shut down PC" grant, off by default; without it `/power` says so in `reason`. Use 6.1.0 or
  newer: before it, a client that closed the connection right after reading the 202 (as
  libgamestream does, `CURLOPT_FORBID_REUSE`) could leave the PC awake now and then.
- Aurora is not a Rubylight-only client. Anything Rubylight-specific is gated on something
  only Rubylight sends (serverinfo's `RustHostVersion` as `SERVER_DATA.isRubylight`,
  `BandwidthProbeVersion`, an offer in DESCRIBE), and with Sunshine, Apollo, Vibepollo or GFE
  Aurora behaves as before. Experimental "Adaptive bitrate" stays off with Rubylight: its
  `/bitrate` request makes the host hand its own bitrate adaptation and packet pacing to the
  client for the rest of the session, and Rubylight's controller is the better one.
- Rubylight says why a device's latest stream failed in serverinfo's `RustHostLastFailure`
  (English, cleared at the device's next launch). Aurora adds it to the error dialog after a
  stream the host itself ended (termination -102 to -104 or a raw HRESULT, read from the
  serverinfo refresh that follows every stream) and after a start refused in the RTSP
  handshake by Rubylight 3.0+ (`bandwidthProbeVersion`, one extra serverinfo request). Other
  hosts send no such field, so their errors read as before, and a stream ended without a
  reason still shows no dialog.
