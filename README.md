# Aurora

Unofficial fork of [Moonlight TV](https://github.com/mariotaku/moonlight-tv) for **LG webOS 5 and newer** (2020 sets onward, C1–C5 included), focused on high-quality streaming on OLED TVs with a remote- and gamepad-friendly UI.

> Rights to the original project belong to [mariotaku/moonlight-tv](https://github.com/mariotaku/moonlight-tv) and the Moonlight community. Provided without warranty.

## Highlights

- **4K 120 HDR in HEVC or AV1** on the LG C5 (other sets depend on their decoder). **3.6K (3584×2016)** is there for games too heavy for the TV's decoder at 4K.
- **Settings for each game** — its own resolution, frame rate, bitrate and codec; the rest follows the general settings.
- **Stream menu** on the right edge, over the full-size video: keyboard, mouse, shortcuts, statistics, picture and quick settings, all with a gamepad or the remote.
- **Performance stats** in three styles — Detailed with a frame pacing graph, Compact bar, or Micro pill — with LG's real decode time and the TV's temperature.
- **Full on-screen keyboard** (US and ABNT2) and **virtual mouse** during streaming.
- **Gamepad settings** — live button test, button icons (Xbox, PlayStation, Nintendo), controller type sent to the PC, deadzone and DualSense features.
- **Picture calibration** while streaming, with a test pattern, on rooted and non-rooted TVs.
- **Shortcuts** — common Windows shortcuts plus up to 16 of your own.
- **Wake-on-LAN** that waits for the PC and opens the game list when it answers.
- **Rooted game mode** (Experimental, rooted TVs) — TV picture and sound tuned for streaming; restored on exit.

## Screenshots

| Home | Settings for each game |
|:---:|:---:|
| ![Home screen](docs/images/home.jpg) | ![Settings for one game](docs/images/game-settings.jpg) |

| Stream menu | On-screen keyboard |
|:---:|:---:|
| ![Stream menu over a game](docs/images/stream-menu.jpg) | ![On-screen keyboard](docs/images/keyboard.jpg) |

| Gamepad settings | Settings |
|:---:|:---:|
| ![Gamepad settings and button test](docs/images/gamepad-settings.jpg) | ![Basic settings](docs/images/settings.jpg) |

### Performance stats

| Detailed | Compact | Micro |
|:---:|:---:|:---:|
| ![Detailed statistics](docs/images/stats-detailed.jpg) | ![Compact statistics](docs/images/stats-compact.jpg) | ![Micro statistics](docs/images/stats-micro.jpg) |

Pick the style and position in the stream menu → **Settings**, or in Settings → **Host**.

## Quick start

| Setting | Suggestion |
|---------|------------|
| Resolution | **4K** on LG C5; **3.6K** (3584×2016) if decode time climbs when the camera moves |
| FPS | 60 or 120 |
| Codec | **AV1** or **HEVC**. If a game is too heavy in AV1, give that game HEVC at 3.6K |
| Bitrate | Start at **120–180 Mbps**; stay at or below **250 Mbps** for a stable link. Higher values rarely help and can increase packet loss. |

**One game with its own settings:** press **Y** on the game (or hold OK) → **Stream settings**. Left and right change a value, **X** puts it back to Default.

## Streaming controls

**Open the stream menu:** Magic Remote **RED** / **EXIT**, or gamepad **LB + RB + Back + Start** (hold, then release).

| Gesture | Action |
|---------|--------|
| **Hold Select/Back 4s** | Toggle pinned performance stats |
| **Y / Triangle** (virtual mouse on) | Open on-screen keyboard |

Full keyboard: stream menu, Magic Remote **BLUE**, or gamepad **Y** while virtual mouse is active. With the keyboard open: **A** types, **X** deletes, **Y** = Shift, **LB** = Space, **RB** changes the layout (US / ABNT2), **Start** = Enter, **B** closes. Virtual mouse: stream menu (or enable in Settings → Input to start enabled); right stick = cursor, left stick = scroll, LT/RT = mouse buttons.

Details, hotkey layout, and stats field reference: [webOS build guide](docs/BUILD_WEBOS.md).

## Install

- [webOS Homebrew Channel](https://github.com/webosbrew/webos-homebrew-channel) — repo: `https://raw.githubusercontent.com/GuiDev1994/aurora-tv/main/repo.json`
- [Device Manager](https://github.com/webosbrew/dev-manager-desktop) — install the latest `.ipk` from [Releases](https://github.com/GuiDev1994/aurora-tv/releases)
- [webOS TV CLI](https://webostv.developer.lge.com/develop/tools/cli-installation) — `ares-install com.aurora.gamestream_*_arm.ipk` ([build guide](docs/BUILD_WEBOS.md))

## Build from source (developers)

Cross-compile Aurora for webOS using Docker. **Prerequisites:** Docker Desktop (Windows/macOS) or Docker Engine (Linux).

**Windows (PowerShell):**

```powershell
.\scripts\webos\build_with_docker.ps1
```

**Linux / macOS (Docker):**

```bash
docker run --rm \
  --dns 8.8.8.8 --dns 1.1.1.1 \
  -v "$(pwd):/build" \
  -v "$(pwd)/scripts/webos/docker_build_inner.sh:/docker_build.sh" \
  -w /build -e CI=1 -e DOCKER_SKIP_SUBMODULES=1 \
  ubuntu:24.04 \
  bash -c "sed 's/\r$//' /docker_build.sh | bash"
```

The `.ipk` is written to `dist/com.aurora.gamestream_<version>_arm.ipk`. To generate a Homebrew manifest locally (optional), install `webosbrew-gen-manifest` once; official [releases](https://github.com/GuiDev1994/aurora-tv/releases) build and publish the manifest via GitHub Actions.

Full build, install, and troubleshooting guide: [docs/BUILD_WEBOS.md](docs/BUILD_WEBOS.md).

## Credits

- Base: [mariotaku/moonlight-tv](https://github.com/mariotaku/moonlight-tv)
- Components: [moonlight-embedded](https://github.com/irtimmer/moonlight-embedded), [moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c)

## License

This project is licensed under the [GNU General Public License v3.0](LICENSE) (GPL-3.0-or-later).

Copyright and attribution details are in [COPYRIGHT](COPYRIGHT).

Aurora is a fork of [moonlight-tv](https://github.com/mariotaku/moonlight-tv), which is also licensed under GPL-3.0.
