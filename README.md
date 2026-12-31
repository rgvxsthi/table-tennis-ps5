# Table Tennis for PlayStation 5

**Play *Rockstar Games Presents Table Tennis* (Xbox 360, 2006) as a native app on a PS5 that can start homebrew.**

[![Latest version](https://img.shields.io/github/v/release/rgvxsthi/table-tennis-ps5?label=version)](https://github.com/rgvxsthi/table-tennis-ps5/releases/latest) [![Downloads](https://img.shields.io/github/downloads/rgvxsthi/table-tennis-ps5/total?label=downloads)](https://github.com/rgvxsthi/table-tennis-ps5/releases) [![Listed on Decomp Buddy](https://img.shields.io/badge/Decomp%20Buddy-listed-e0a53a)](https://decompbuddy.com/games/rockstar-games-presents-table-tennis-playstation)

![The main menu of the game](docs/images/main-menu.jpg)

- **Not an emulator.** The project [OZORDI/tt-decomp](https://github.com/OZORDI/tt-decomp) rebuilt the game's code as C++. This fork makes it a PS5 app, with its own renderer, sound and DualSense support.
- **Playable.** Matches run at 60 pictures per second most of the time, in 4K, on a PS5 Slim with firmware 14.23.
- **Bring your own disc.** The [app to download](https://github.com/rgvxsthi/table-tennis-ps5/releases/latest) has no file of the game in it.

[Pictures](#pictures) · [What works](#what-works) · [What you need](#what-you-need) · [Install](#install) · [Controls](#controls) · [Settings](#settings) · [Problems](#problems-and-questions) · [For developers](#for-developers) · [Legal](#legal)

## Pictures

|Title screen|Choose a player|
|-|-|
|![Title screen with the hint for the settings](docs/images/title.jpg)|![Two players side by side with their strengths](docs/images/characters.jpg)|
|**Choose a venue**|**Settings of this port, over the main menu**|
|![List of the venues](docs/images/venue.jpg)|![Settings menu with resolution, edge smoothing and more](docs/images/settings.jpg)|

All pictures on this page were taken with the Linux version, which has the same renderer. They are not captures from a PS5. The settings menu has three more lines there, for the DualSense.

## What works

||State|
|-|-|
|Menus, movies, music and sound|✅ works, menus at 60 pictures per second|
|Whole matches against the computer|✅ works|
|Speed|✅ 60 pictures per second in most of a match, at 4K|
|Picture|✅ 720p, 1080p, 1440p or 4K, with smooth edges and FSR 1|
|Saved games and settings|✅ works|
|DualSense|✅ up to four controllers, fine vibration, light bar, sounds in the controller|
|Files on the internal storage or a USB drive|✅ works|
|HD textures and HD videos|✅ work; you [make them yourself](docs/HD.md)|
|Slow motion and replays|🟡 some fall below 60 pictures per second|
|Hands of the players|🟡 slight glitches during fast shots|
|Installer in the app|✅ works with a folder of the disc's files; an `.iso` was only tried on Linux|
|Online play, two players on one console|🧪 work on Linux, not tried on a PS5|

Other PS5 models and firmwares may work, but nobody has tried them yet. [Tell us](https://github.com/rgvxsthi/table-tennis-ps5/issues) if you do.

## What you need

- **Console:** a PS5 that can start homebrew, and a homebrew loader that can register apps
- **Access to the storage:** [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) running before you start the app. It lets the app see `/data` and USB drives; other ways were not tried
- **Game:** your own Xbox 360 disc, of the edition for the USA and Europe, as an `.iso` file or a folder with its files
- **Space:** 4.2 GB on the console or on a USB drive
- **Computer:** not needed with the package. Any can prepare the files of the game; building the app takes Linux on x86-64

<!-- install: start -->
## Install

### With the package

1. [Download](https://github.com/rgvxsthi/table-tennis-ps5/releases/latest) `TableTennis-PS5-v1.0.0.pkg`, and install it with your package installer.
2. Put your `.iso` file or the folder with the files of your disc on a USB drive (exFAT for an `.iso`), or into `/data`.
3. Start ShadowMount+, then the app. It converts your copy once and then starts the game. More about that [below](#the-installer-in-the-app).

To save time on the console, prepare the files on a computer instead: step 1 of the next part.

Do you want another icon, and music on the home screen? [Make your own package](docs/PS5.md#with-your-own-icon-and-the-music-of-the-game).

### With your own build

**1. Prepare the game, on Windows, macOS or Linux.** Get the code: [download it](https://github.com/rgvxsthi/table-tennis-ps5/archive/refs/heads/ps5.zip) and unpack it, or use git. You need [Python](https://www.python.org/downloads/) 3.9 or newer. In a terminal, in the folder of the code:

```bash
python3 setup_game.py
```

On Windows it is `py setup_game.py`; nobody has tried it there yet. The script asks for your `.iso` file or the folder of your disc, and for a place to write to, such as a USB drive. It checks your disc, converts the files and makes a folder `tabletennis` of 4.2 GB. If you stop it, run it again: it goes on where it was.

It can also make [HD textures and HD videos](docs/HD.md), now or later. That is optional, needs a fast graphics chip, and took under two hours on a Mac with M5.

**2. Build the app, on Linux.** Ubuntu 24.04 was tried. Install the [packages](docs/DECOMPILATION.md#linux) and [three free tools for the console](docs/PS5.md#build). Then:

```bash
sh tools/assets/ffmpeg/build.sh ps5      # once
sh tools/ps5/build.sh
```

If something is missing, the second script says what, and how to get it.

**3. Copy both to the console.**

|Folder|To|
|-|-|
|`tabletennis`|the top of a USB drive that stays connected, or `/data/tabletennis/` with FTP|
|`build_ps5/PPSA99706`|`/data/homebrew/PPSA99706/`|

**4. Register the app** with your homebrew loader, and start it from the home screen.

**Is something wrong with the files?** This names each file that is missing or damaged:

```bash
python3 setup_game.py doctor /path/to/tabletennis
```

### The installer in the app

<img src="docs/images/installer.png" alt="Installer page: The game is being installed, 47%" width="480">

The app can also convert your copy itself. Then you need no computer for the files. On a PS5 Slim it took about 35 minutes, from a folder with the files of the disc on the internal storage. An `.iso` file works on Linux; nobody has tried it on a PS5 yet.

1. Put a disc image (`.iso`) or the folder with the files of your disc on a USB drive or into `/data`.
2. Start the app and follow the pages. It needs 4.2 GB.

[docs/PS5.md](docs/PS5.md#bring-your-copy-of-the-game) describes each page. If you try an `.iso`, please [tell us](https://github.com/rgvxsthi/table-tennis-ps5/issues) how it went.

### Update

1. Close the game: Options button, "Close Game".
2. Replace the folder `PPSA99706`, or install the new package.

Your saved games are in `/data/tabletennis/saved/` and stay.
<!-- install: end -->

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

The game's menus show the buttons of the Xbox 360. **A is Cross, B is Circle, X is Square, Y is Triangle, START is Options.**

## Settings

Hold **R3** and press **left** on the directional pad, at any time after the logos. Changes work at once and are kept. Circle closes the menu.

**A good start:** 4K, edge smoothing Fast, sharpness High, motion blur Off. The speeds above were measured with these and HD textures.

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

## Problems and questions

<details>
<summary><b>The app says "Your copy of the game was not found", or wants to install the game again</b></summary>

It has not found the prepared files, or something is wrong with them. The page names the file. On a computer, `python3 setup_game.py doctor FOLDER` checks all of them.

On a USB drive, the folder `tabletennis` has to be at the top.
</details>

<details>
<summary><b>The app says "The app cannot use the storage"</b></summary>

It cannot write to `/data`. Close the app, start ShadowMount+, and start the app again.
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

Switch on "Show FPS", and "Motion blur" off. The ready-made OpenGL library is slower than the one used here; [docs/PS5.md](docs/PS5.md#a-faster-opengl-library) says how to build that one.
</details>

<details>
<summary><b>Can I download the converted files?</b></summary>

No. They are the game itself, so everybody makes them from their own disc. Only the [app](https://github.com/rgvxsthi/table-tennis-ps5/releases/latest) can be downloaded; it has nothing of the disc in it.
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
- [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), [ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate) and [ps5-opengl](https://github.com/BlackBearRevived/ps5-opengl), for the tools that make a PS5 app possible

## Legal

This project is for educational and preservation purposes. It does not come from Rockstar Games, Take-Two or Sony, and none of them has approved it. All names belong to their owners, and so does what the pictures on this page show of the game. You must own a legal copy of the game.

The code is under CC0, except for the parts named in [docs/DECOMPILATION.md](docs/DECOMPILATION.md#legal). A built app contains parts of tools under the GPL version 3, so it can only be passed on under those terms, with its source ([details](docs/PS5.md#build)). The source of the package is next to it on the page of the release.
