# PlayStation 5

The game runs as a homebrew app on a PlayStation 5 that can start homebrew. It was played on a PS5 Slim with firmware 14.23; nothing else was tried. A retail console that is not jailbroken cannot start it.

Nothing of the game is in the app. You need your own copy of the Xbox 360 disc.

## State

|Works|Not finished|
|-|-|
|Menus, movies, music and sound, whole matches|The picture falls below 60 per second in some slow-motion shots and replays|
|60 pictures per second in most of a match, at 3840x2160 with smooth edges and HD textures|Slight glitches on the hands during fast shots|
|60 pictures per second in the menus and movies, also with HD videos; saved games, settings and the menu for them|Two players on one console, and playing online: tried on Linux only|
|DualSense with vibration, light and up to four controllers; its speaker plays the player's own hits, the net, the focus meter, the umpire, the serve stance, and a heartbeat at match point|The installer with an `.iso` file: tried on Linux only. With a folder of the disc's files it works on the console|
|The game in the internal storage or on a USB drive||

The motion blur of the players is off at first. It can be switched on, but with fewer than 60 pictures per second it leaves long trails.

## Playing online

Not tried on the console yet. The code for it is the one that Linux uses, tested there; only the way to make a socket non-blocking is another.

1. Run `tools/tt-server` on a computer at home, see [its README](../tools/tt-server/README.md).
2. Write `sign_in.txt` as in [ONLINE.md](ONLINE.md#without-a-screen), and copy it to `/data/tabletennis/saved/`.
3. Start the game. It signs in by itself and takes the password out of the file. If something is wrong, a message stands in the corner of the screen, and in `log.txt`.

|What|On this console|
|-|-|
|Servers with `http://`|yes, for a server at home. The password and the keys can be read by others in the same network|
|Servers with `https://`|no: there is no TLS in the app. So a server on the internet can only be used without encryption, which is not advisable|
|Invitations|a message in the corner; accept it on the page of the server, on a phone for instance|
|Friends, muting, signing out|on the page of the server|
|Voice chat|the others can be heard, there is no microphone|
|System link|no, see [ONLINE.md](ONLINE.md); use a server at home|

## Install the app

1. Build the app, see below, and copy the folder `PPSA99706` to `/data/homebrew/`.
2. Register it with your homebrew loader or package tool. It is then on the home screen.

Before you replace the app, close the game: Options button, "Close Game".

### As a package

[ps5-pkgkit](https://github.com/BlackBearRevived/ps5-pkgkit) makes one file out of the folder `PPSA99706`, for loaders that install packages. Version 0.3.0 was used:

```bash
python3 ps5-pkgkit.pyz build PPSA99706 -o TableTennis.pkg
```

It was installed with PS Upload on firmware 14.23. If the app was registered as a folder before, remove that first; the saved games in `/data/tabletennis` stay.

### With your own icon and the music of the game

The released package has an icon that was drawn for this project, and no music on the home screen. The setup script makes a package for you alone, with the music that plays for Jesper in the character viewer. It takes the music from your own copy:

```bash
python3 setup_game.py package /path/to/your/copy TableTennis-PS5-v1.0.0.zip MyTableTennis.pkg --icon icon.png
```

- `TableTennis-PS5-v1.0.0.zip` is the app without a package, from the [latest release](https://github.com/rgvxsthi/table-tennis-ps5/releases/latest). A folder `PPSA99706` from your own build works too.
- `--icon` takes a picture that you have saved. Without it, the icon stays as it is. [This one by r_dsgnd](https://www.steamgriddb.com/icon/119196) at SteamGridDB fits: open the page and save the picture. The script does not fetch it, because the terms of that site do not allow programs to do that.
- It needs Python 3.11 or newer and FFmpeg, and gets [ps5-at9-converter](https://github.com/BlackBearRevived/ps5-at9-converter) and [ps5-pkgkit](https://github.com/BlackBearRevived/ps5-pkgkit) by itself into `.setup`.

Install the new package in place of the app. Do not give it away: the music belongs to the game.

### Access to the storage

An app sees `/data` and the USB drives only if something gives it access. ShadowMount+ does that when the app starts, so it has to run before. Without access the app says "The app cannot use the storage". Other ways were not tried.

## Bring your copy of the game

There are two ways. Both make the same folder `tabletennis`, which takes 4.2 GB.

### With a computer

`setup_game.py` in the top folder of this repository does it on Windows, macOS and Linux with Python 3.9 or newer. It was tried on macOS and Linux, not on Windows yet.

|Command|What it does|
|-|-|
|`python3 setup_game.py`|asks for your copy and for a place, then does the rest|
|`python3 setup_game.py check COPY`|says whether your copy is the right one and complete|
|`python3 setup_game.py prepare COPY PLACE`|makes the folder `tabletennis` in PLACE, and checks it|
|`python3 setup_game.py prepare COPY PLACE --hd`|the same, and makes [HD textures and HD videos](HD.md), also for a finished folder|
|`python3 setup_game.py doctor FOLDER`|names each file in a folder `tabletennis` that is missing or damaged|

COPY is an `.iso` file or a folder with the files of the disc. If the script is stopped, the same command goes on where it was. It gets NumPy by itself, once, into the folder `.setup`.

Then copy the folder to `/data/tabletennis` on the console, or keep it at the top of a USB drive that stays connected.

### With the app

The app can convert your copy at its first start, on the console. On a PS5 Slim it took about 35 minutes, from a folder on the internal storage: 15 to convert, and 20 to copy the sounds and movies. An `.iso` file was tried on Linux only.

1. You need one of these, of the edition for the USA and Europe:
   - an image of the Xbox 360 disc, a file that ends in `.iso`. Images with other data in front of the game's part work too.
   - a folder with the files of the disc: `default.xex`, `assets` and `movies`.
2. Put it on a USB drive, or copy it to `/data`, for instance with FTP. It can be in a folder, and that in another one, but not deeper. An image can be larger than 4 GB, which FAT32 cannot hold: format the drive as exFAT.
3. Start the app. It looks through `/data` and the USB drives. If it finds more than one copy, choose one.
4. Choose where the game is to be kept: on the console or on a USB drive. That takes 4.2 GB. A USB drive must then be connected whenever you play.
5. Wait until the progress reaches 100%. The game then starts by itself.

|Button|Meaning|
|-|-|
|Up, down|another line|
|Cross|choose|
|Circle|back; while it converts: stop|

Your copy is only read, never changed. Afterwards the game does not need it any more, and you can delete it. Keep it somewhere: a later version of the app can need the files converted again.

**If something goes wrong**

|What you see|What to do|
|-|-|
|The console is switched off, the app is closed or you stop it|Start the app again and choose "Go on". Finished files are kept|
|"Replace the converted files?"|The folder has converted files that the app cannot use, for instance of another version. "Keep them" changes nothing. "Replace them" deletes them and converts your copy again|
|"Your copy of the game was not found"|The page names the copies that it saw and why they cannot be used, and the file that is missing or damaged in an installation. Another edition or game does not work. Connect the drive and choose "Search again"|
|"There is not enough room", "The drive is full"|Delete something on that drive and choose "Try again"|
|"The installation has stopped"|Look whether the drive is still connected. If it stops at the same file each time, your copy is damaged|
|The game was on a USB drive that is not connected|Connect it and choose "Search again"|

To install again, delete `tabletennis/converted` and `tabletennis/game`. An installation that you have given up on another drive has to be deleted there by hand.

## Where the files go

The app looks for a folder `tabletennis` with a finished installation: first where the player has put it, then in `/data`, `/mnt/usb0` to `/mnt/usb7`, `/mnt/ext0` and `/mnt/ext1`.

```
/data/tabletennis/                  or tabletennis/ in the top folder of a USB drive
    installing.txt                  only there while the installation is not finished
    installed.json
    game/                           as on the disc (1.4 GB)
        assets/audio/
        movies/
    converted/                      (2.7 GB)
        assets/
            store.bin
            store.log
            assets/
                assets.rpf.map
                resource/
            hd/                     only for the setting "HD textures", see HD.md
                index.bin
                textures.bin
                movies/         only for the setting "HD videos", see the same file

/data/homebrew/PPSA99706/           the app
    eboot.bin
    sce_module/
    sce_sys/
```

The app writes these, always to the internal storage:

|Path|Content|
|-|-|
|`/data/tabletennis/saved/`|saved games, settings and the key of the online service in `live.txt`: keep it, and do not give it away|
|`/data/tabletennis/cache/`|compiled shaders and the like; may be deleted, the next start is then slower|
|`/data/tabletennis/place.txt`|where the game is and from which copy it was made; may be deleted|
|`/data/tabletennis/log.txt`|messages of the last start, also where it crashed; attach it to a report|

## Controls

|DualSense|Xbox 360|In a match|
|-|-|-|
|Cross, Circle, Square, Triangle|A, B, X, Y|topspin, sidespin right, sidespin left, backspin|
|L1|LB|soft shot, held together with a spin|
|R1|RB|focus shot, held together with a spin|
|L2, R2|LT, RT|full focus, when the meter is full|
|Left stick, right stick|the same|walk and aim, spin|
|Options|START|pause|
|Touch pad, pressed|BACK|change the camera|
|R3 held, directional pad to the left|the same|settings of this port, see below|

The settings are a small menu over the game, which goes on behind it. A line at the top says how to open it, from the title screen until ten seconds after the first button. Up and down choose a line, left and right change it at once, and Circle or the same two buttons close it. They are kept in `saved/port_settings.txt`.

## Build

On Linux with Clang 18, LLD 18, CMake, Ninja, Python 3 with pyelftools, `curl` and `shasum`. The tools for the console are not in this repository:

|Variable|Folder of|Tried with|
|-|-|-|
|`PS5_APP_TEMPLATE`|[ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate)||
|`PS5_PAYLOAD_SDK`|[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk); the template downloads it to `.deps/native/ps5-payload-sdk`|0.50|
|`PS5_OPENGL`|the SDK of ps5-opengl, [from its release](https://github.com/BlackBearRevived/ps5-opengl/releases/tag/v1.0.4), unpacked|1.0.4|

```bash
export PS5_APP_TEMPLATE=~/ps5-native-app-boilerplate
export PS5_PAYLOAD_SDK=$PS5_APP_TEMPLATE/.deps/native/ps5-payload-sdk
export PS5_OPENGL=~/ps5-opengl-sdk-1.0.4
export TT_LLVM=/usr/lib/llvm-18

(cd "$PS5_APP_TEMPLATE" && make)         # its tools and its libc.prx, once
sh tools/assets/ffmpeg/build.sh ps5      # the decoders for sounds and movies, once
sh tools/ps5/build.sh                    # the app: build_ps5/PPSA99706
```

If something is missing, `tools/ps5/build.sh` lists all of it and says how to get it.

The icon is `tools/ps5/icon0.png`, drawn for this project. For another one, put your own `icon0.png` into `sce_sys` of the app. Pictures and music from the game do not belong into this repository or into an app that you give away.

### A faster OpenGL library

The library of the release measures each drawing call, which costs time (about 0.6 ms for each picture, by calculation). The speeds above were measured with a library that was built from the same source without it. Its script `toolchain/install-ps5-opengl-gl46.sh` makes the SDK, with these variables:

```bash
export PS5_SCANOUT_HEIGHT=2160 PS5_SCANOUT_FPS=120 PS5_DYNAMIC_SCANOUT=1
export PS5_GPU_PRESENT_BATCH=1 PS5_MULTIDRAW_BATCH=1 PS5_DEFERRED_DRAW_BATCH=1
export PS5_ASYNC_NATIVE_PREP=0 PS5_NATIVE_PREP_WORKERS=2 PS5_DRAW_GPU_TIMESTAMPS=0
export PS5_DRAW_PROFILE=0                # the only difference from the release
bash toolchain/install-ps5-opengl-gl46.sh build/sdk/no-profile
```

[`tools/ps5/library.patch`](../tools/ps5/library.patch) makes the library wait less: a longer queue to the graphics chip and shorter sleeps. Apply it to the source of ps5-opengl 1.0.4 before the script runs: `patch -p1 < library.patch`. With it and this version of the renderer, about 5 of 100 pictures of a session of 24 minutes with a whole match, its slow motion and its replays were late, instead of 17 before. The patch is under the license of that library, GPL-3.0-or-later.

`PS5_OPENGL` is then a folder with two others in it: the result, named `sdk`, and `native-app` from the release. The game runs with the library of the release too.

**License.** The code here is under the terms in the [README](DECOMPILATION.md#legal), but the three tools above are under the GPL version 3 and parts of them get into the app. Give a built app away only under the terms of the GPL, with its source.

## How it differs from the desktop

The renderer, the movies and the decoder for the sounds are those of the desktop. What the console needs of its own is in `src/platform/ps5`:

|File|Purpose|
|-|-|
|`host_window.cpp`|the picture, with EGL; the library for OpenGL works in a thread of its own|
|`host_audio.c`, `host_input.cpp`|sound and controllers|
|`host_pad.cpp`, `pad_logic.hpp`, `pad_game.cpp`|light, fine vibration and speaker of the controller: the calls, what can be adjusted, and what the game says|
|`host_files.c`, `app_files.cpp`|the folders above and the log|
|`host_http.c`, `host_screens.c`|requests to the online service, and its messages|
|`host_installer.cpp`|the drives; the pages of the installer are in `src/platform/installer_pages.cpp`, their drawing in `src/platform/opengl/gl_installer_view.cpp`, the work in `src/installer`|
|`host_access.c`, `host_folders.c`, `host_exit.c`|functions of C that the system does not let an app call|
|`host_crash.c`|writes to the log where the program has crashed|

- The game keeps pointers in 32 bits. The console loads an app below 4 GB, and the heap is direct memory there.
- The system stops an app that calls the kernel itself. `llvm-objdump -d build_ps5/linked.elf | grep -w syscall` must find nothing.
- Drawing calls with a storage buffer, or with strips and fans, are slow in the OpenGL library. So the renderer uses buffer textures and lists of triangles.
- The library needs about 0.03 ms for each drawing call, however small it is. So calls that follow each other and need the same state become one. `merge_draws 0` in `port_settings.txt` leaves that out, `merge_draws 2` leaves it out in every other 600 pictures, to measure what it brings. The spectators, 200 to 400 calls where the stands are in the picture, become about 25 in a similar way: each model is drawn once with a list of seats. With motion blur only `merge_draws 3` does it, because it is not proven there that the picture stays the same.
- `fast_clears 1` lets a clear wait until its target is used, leaves it out if another one follows before that, and draws a triangle instead of `glClearBuffer`. `fast_clears 0` leaves that out, and `fast_clears 2` is for measuring.
- Before each drawing call the library goes through all bytes of the constants. So a shader gets only as many as it reads. `few_constants 0` gives it all 256 again, and `few_constants 2` is for measuring.
- Every 600 pictures the log says how long a picture took and how much of that was the game, its drawing calls and the wait for OpenGL. The line after it says how many pictures took longer than 17.5 and 25 ms, and how many calls OpenGL got on average and in the longest picture. Slow motion and replays have a line where they begin, and at their end the same count for themselves.
