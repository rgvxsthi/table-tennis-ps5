# Table Tennis for PlayStation 5

**Play *Rockstar Games Presents Table Tennis* (Xbox 360, 2006) natively on a PS5 that can start homebrew.**

This is not an emulator. The project [OZORDI/tt-decomp](https://github.com/OZORDI/tt-decomp) rebuilt the game's code as C++, and this fork makes it a real PS5 app, with its own renderer, sound and DualSense support.

> **You need your own copy of the Xbox 360 disc.** There is no file of the game here, and no finished app to download.

[What works](#what-works) · [What you need](#what-you-need) · [Install](#install) · [Controls](#controls) · [Settings](#settings) · [Problems](#problems-and-questions) · [For developers](#for-developers) · [Legal](#legal)

## What works

||State|
|-|-|
|Menus, movies, music and sound|✅ works|
|Whole matches against the computer|✅ works|
|Saved games and settings|✅ works|
|DualSense with vibration|✅ works, up to four controllers|
|Files on the internal storage or a USB drive|✅ works|
|Speed|✅ mostly 57 to 60 pictures per second in matches, at 4K|
|Picture|✅ 720p, 1080p, 1440p or 4K, with smooth edges and FSR 1|
|Settings menu over the game|✅ works, see [below](#settings)|
|DualSense extras|✅ fine vibration, light bar, sounds in the controller|
|HD textures|✅ work; you [make them yourself](docs/HD.md)|
|Menus with videos|🟡 slower than 60, and very slow with HD videos; a fix is in, but not tried on the console yet|
|Hands of the players|🟡 slight glitches during fast shots|
|Installer in the app, online play, two players on one console|🧪 work on Linux, not tried on a PS5|

Played on a **PS5 Slim with firmware 14.23**. Other models and firmwares may work, but nobody has tried them yet.

## What you need

- **Console:** a PS5 that can start homebrew, and a homebrew loader that can register apps
- **Game:** your own Xbox 360 disc, as a folder with its files
- **Space:** about 6 GB on the console or on a USB drive
- **Computer:** Linux on x86-64, to convert the files and to build the app

## Install

**1. Get the code and build the converter** on the Linux computer. The [packages it needs](docs/DECOMPILATION.md#linux) are listed for Ubuntu 24.04.

```bash
git clone https://github.com/rgvxsthi/table-tennis-ps5.git
cd table-tennis-ps5
export TT_LLVM=/usr/lib/llvm-18
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18
ninja -C build convert_archives
```

**2. Convert the game.** Copy the files of your disc into `gamefiles/`, so that `gamefiles/assets/assets.rpf` is there. Then, once:

```bash
build/convert_archives gamefiles converted/assets
```

**3. Copy both folders to the console,** for instance with FTP. On a USB drive the folder `tabletennis` goes to the top.

|From the computer|To the console|Size|
|-|-|-|
|`gamefiles/`|`/data/tabletennis/game/`|3.3 GB|
|`converted/`|`/data/tabletennis/converted/`|2.6 GB|

**4. Build the app.** It needs three free tools for the console; [docs/PS5.md](docs/PS5.md#build) says which ones and where to put them.

```bash
sh tools/assets/ffmpeg/build.sh ps5      # once
sh tools/ps5/build.sh
```

**5. Install it.** Copy the folder `build_ps5/PPSA99706` to `/data/homebrew/` on the console, register it with your homebrew loader, and start it from the home screen.

**To update,** close the game first (Options button, "Close Game"), then replace the folder `PPSA99706`. Your saved games are in `/data/tabletennis/saved/` and stay.

## Controls

|DualSense|In a match|
|-|-|
|**Cross**|topspin|
|**Triangle**|backspin|
|**Square** / **Circle**|sidespin left / right|
|**Left stick**|walk, and aim the shot|
|**Right stick**|spin in that direction, instead of the four buttons|
|**L1**, held with a spin|soft shot|
|**R1**, held with a spin|focus shot|
|**L2** or **R2**|full focus, when the meter is full|
|**Touch pad**, pressed|change the camera|
|**Options**|pause|

In the menus, Cross accepts and Circle goes back.

## Settings

Hold **R3** and press **left** on the directional pad, at any time after the logos. Changes work at once and are kept.

|Setting|Choices|At first|
|-|-|-|
|**Resolution**|720p, 1080p, 1440p, 4K|720p|
|**Edge smoothing**|Off, Fast, Fine|Off|
|**Sharpness**|Off, Low, High|Off|
|**Upscaling**|Smooth, Sharp (FSR)|Smooth|
|**HD textures**, **HD videos**|Off, On|Off; only there if you have [made the files](docs/HD.md)|
|**Motion blur**|Off, On|Off|
|**Vibration**|Off, Original, Fine|Fine|
|**Light bar**|Off, On|On|
|**Controller speaker**|Off, Low, Medium, High, Max|Medium|
|**Show FPS**|Off, On|Off|

**A good start:** 4K, edge smoothing Fast, sharpness High, motion blur Off. The speeds above were measured with these and HD textures.

## Problems and questions

<details>
<summary><b>A message says that the game's files are missing</b></summary>

The app looks for `game/assets/assets.rpf` in `/data/tabletennis/`, then in the folder `tabletennis` of each USB drive. Check that this path is exactly right, and that no folder is nested twice.
</details>

<details>
<summary><b>The game crashes or shows a black screen</b></summary>

The app writes `/data/tabletennis/log.txt` at each start, also when it crashes. Copy it before you start the game again, and attach it to a [report](https://github.com/rgvxsthi/table-tennis-ps5/issues): console model, firmware, and what you did last. Never send files of the game.
</details>

<details>
<summary><b>The first match stutters</b></summary>

At the first start the console prepares the shaders and keeps them in `/data/tabletennis/cache/`. Later matches are smoother.
</details>

<details>
<summary><b>The game is slower than here</b></summary>

Switch on "Show FPS", and "Motion blur" off. The ready-made OpenGL library costs a little speed; [docs/PS5.md](docs/PS5.md#a-faster-opengl-library) says how to build it without that.
</details>

<details>
<summary><b>Can I download the app or the converted files?</b></summary>

No. The converted files are the game itself, so everybody makes them from their own disc. A finished app is not offered either.
</details>

<details>
<summary><b>Does it work on a PS5 that is not jailbroken, or on a PS4?</b></summary>

Not on a console that cannot start homebrew. It was not made for the PS4.
</details>

<details>
<summary><b>I want to play on a Mac or on Linux</b></summary>

Both are possible, without a console: see [the page of the original project](docs/DECOMPILATION.md#build-and-play).
</details>

## For developers

|Page|About|
|-|-|
|[docs/PS5.md](docs/PS5.md)|folders, build, and how the app differs from the version for computers|
|[docs/HD.md](docs/HD.md)|how to make the HD textures and HD videos from your own disc|
|[docs/PLATFORMS.md](docs/PLATFORMS.md)|how the platforms are kept apart|
|[docs/DECOMPILATION.md](docs/DECOMPILATION.md)|the original project: state of the decompilation, macOS, Linux|
|[CODING_STYLE.md](CODING_STYLE.md)|the rules for code|

The code for the console is in `src/platform/ps5`, the renderer in `src/platform/opengl`, and the build in `tools/ps5`.

**Branches:** `ps5` is this version. `linux-opengl` and `ps5-port` are what goes back to the original project, the first one as [pull request 3](https://github.com/OZORDI/tt-decomp/pull/3). `main` is the original project, unchanged.

What helps every system belongs into the [original project](https://github.com/OZORDI/tt-decomp), and what only concerns the PS5 belongs here. Reports from other models and firmwares help a lot.

## Thanks

- [OZORDI/tt-decomp](https://github.com/OZORDI/tt-decomp), for the decompilation that all of this stands on
- [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), [ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate) and ps5-opengl, for the tools that make a PS5 app possible

## Legal

This project is for educational and preservation purposes. It does not come from Rockstar Games, Take-Two or Sony, and none of them has approved it. All names belong to their owners. You must own a legal copy of the game.

The code is under CC0, except for the parts named in [docs/DECOMPILATION.md](docs/DECOMPILATION.md#legal). A built app contains parts of tools under the GPL version 3, so it can only be passed on under those terms, with its source ([details](docs/PS5.md#build)).
