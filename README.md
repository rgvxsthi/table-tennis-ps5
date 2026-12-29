# Table Tennis for PlayStation 5

**Rockstar Games Presents Table Tennis** (Xbox 360, 2006) as a native homebrew app for the PlayStation 5. Not an emulator: the game's code was rebuilt as C++ by the decompilation project [OZORDI/tt-decomp](https://github.com/OZORDI/tt-decomp), and this fork adds what the PS5 needs.

You need a console that can start homebrew and **your own copy of the Xbox 360 disc**. No file of the game is here, and none will be.

## State

Played on a PS5 Slim with firmware 14.23. Nothing else was tried.

|Works in this version|Not finished|
|-|-|
|Menus, movies, music and sound, whole matches|Matches run at 33 to 44 pictures per second|
|Saved games and settings|The picture is drawn at 1280x720 and made larger|
|DualSense with vibration, up to four controllers|Slight glitches on the hands during fast shots|
|The game in the internal storage or on a USB drive|The files are converted on a Linux computer|

**Next version, being tested on the console now, not here yet:**

- drawn at up to 4K, rallies at about 58 pictures per second, slower in slow-motion shots
- a settings menu over the game: resolution, edge smoothing, sharpness, FSR 1, larger textures
- DualSense: fine vibration by the strength of the hit, light bar in the colour of the shirt, sounds in its speaker
- an installer in the app, and online play; both were only tried on Linux so far

## Install

1. Convert the files of your disc on a Linux computer.
2. Copy them to `/data/tabletennis/` on the console, or to a USB drive.
3. Build the app and copy it to `/data/homebrew/`.
4. Register it with your homebrew loader and start it from the home screen.

[docs/PS5.md](docs/PS5.md) has every step, the folders, the controls and the tools for the build. There is no finished app to download.

## If something goes wrong

The app writes `/data/tabletennis/log.txt`, also when it crashes. Attach it to a report, with your model and firmware. Never attach files of the game.

## This fork and the original project

|Branch|Purpose|
|-|-|
|`ps5`|this page and the version for the PS5|
|`ps5-port`|the PS5 version as it is meant for the original project|
|`linux-opengl`|the renderer for OpenGL and the version for Linux, offered as [pull request 3](https://github.com/OZORDI/tt-decomp/pull/3)|
|`main`|the original project, unchanged|

What helps every system goes back to the original project as pull requests. The versions for macOS and Linux, the state of the decompilation and how it is done are described in [its README](docs/DECOMPILATION.md).

## Thanks

- [OZORDI/tt-decomp](https://github.com/OZORDI/tt-decomp) for the decompilation, without which there would be nothing to port
- [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), [ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate) and ps5-opengl for the tools that make the app possible

## Legal

For educational and preservation purposes. This is not a product of Rockstar Games, Take-Two or Sony, and none of them has approved it. All names belong to their owners. You must own a legal copy of the game.

The code is under CC0, with the exceptions named in [docs/DECOMPILATION.md](docs/DECOMPILATION.md#legal). A built app contains parts of tools under the GPL version 3 and can only be passed on under its terms, with its source ([docs/PS5.md](docs/PS5.md#build)).
