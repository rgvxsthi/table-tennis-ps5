# PlayStation 5

The game runs as a homebrew app on a PlayStation 5 that can start homebrew. It was played on a PS5 Slim with firmware 14.23; nothing else was tried. A retail console that is not jailbroken cannot start it.

Nothing of the game is in the app. You need your own copy of the Xbox 360 disc.

## State

|Works|Not finished|
|-|-|
|Menus, movies, music and sound, whole matches|Matches run at 33 to 44 pictures per second, not at 60|
|Saved games and settings|The picture is drawn at 1280x720 and made larger|
|DualSense with vibration, up to four controllers|Slight glitches on the hands during fast shots|
|The game in the internal storage or on a USB drive|Adaptive triggers, light bar, the controller's speaker|
||No installer: the files are converted on a computer|

The motion blur of the players is left out, because with fewer than 60 pictures per second it leaves long trails. The online service was not tried.

## Where the files go

The app looks for a folder `tabletennis` in `/data` first, then on a USB drive: `/mnt/usb0` to `/mnt/usb3`, `/mnt/ext0` and `/mnt/ext1`. It takes the first one that has `game/assets/assets.rpf`.

```
/data/tabletennis/                  or tabletennis/ in the top folder of a USB drive
    game/                           the files of the disc, unchanged (3.3 GB)
        default.xex                 only needed for the conversion
        assets/
            assets.rpf
            audio/
            resource/
        movies/
            attract_movie.bik       and the others
    converted/                      made on a computer, see below (2.6 GB)
        assets/
            store.bin
            store.log
            assets/
                assets.rpf.map
                resource/

/data/homebrew/PPSA99706/           the app
    eboot.bin
    sce_module/
    sce_sys/
```

The app writes these, always to the internal storage:

|Path|Content|
|-|-|
|`/data/tabletennis/saved/`|saved games and settings: keep it|
|`/data/tabletennis/cache/`|compiled shaders and the like; may be deleted, the next start is then slower|
|`/data/tabletennis/log.txt`|messages of the last start, also where it crashed; attach it to a report|

## Install

1. Convert the files of the disc on Linux, with the program `convert_archives` ([README](DECOMPILATION.md#linux)). The converted files for Linux are also those for the PlayStation 5.
2. Copy `game` and `converted` to the console as shown above, for instance with FTP, or to a USB drive.
3. Build the app, see below, and copy the folder `PPSA99706` to `/data/homebrew/`.
4. Register it with your homebrew loader or package tool, and start it from the home screen.

Before you replace the app, close the game: Options button, "Close Game". A start without the files shows a message and ends.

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

## Build

On Linux with Clang 18, LLD 18, CMake, Ninja and Python 3 with pyelftools. The tools for the console are not in this repository:

|Variable|Folder of|Tried with|
|-|-|-|
|`PS5_APP_TEMPLATE`|[ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate)||
|`PS5_PAYLOAD_SDK`|[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk); the template downloads it to `.deps/native/ps5-payload-sdk`|0.50|
|`PS5_OPENGL`|the SDK of ps5-opengl, unpacked|1.0.4|

```bash
export PS5_APP_TEMPLATE=~/ps5-native-app-boilerplate
export PS5_PAYLOAD_SDK=$PS5_APP_TEMPLATE/.deps/native/ps5-payload-sdk
export PS5_OPENGL=~/ps5-opengl-sdk-1.0.4
export TT_LLVM=/usr/lib/llvm-18

(cd "$PS5_APP_TEMPLATE" && make)         # its tools and its libc.prx, once
sh tools/assets/ffmpeg/build.sh ps5      # the decoders for sounds and movies, once
sh tools/ps5/build.sh                    # the app: build_ps5/PPSA99706
```

The app has the icon of the template. For another one, put your own `icon0.png` into `sce_sys`. Pictures and music from the game do not belong into this repository or into an app that you give away.

**License.** The code here is under the terms in the [README](DECOMPILATION.md#legal), but the three tools above are under the GPL version 3 and parts of them get into the app. Give a built app away only under the terms of the GPL, with its source.

## How it differs from the desktop

The renderer, the movies and the decoder for the sounds are those of the desktop. What the console needs of its own is in `src/platform/ps5`:

|File|Purpose|
|-|-|
|`host_window.cpp`|the picture, with EGL; the library for OpenGL works in a thread of its own|
|`host_audio.c`, `host_input.cpp`|sound and controllers|
|`host_files.c`, `app_files.cpp`|the folders above and the log|
|`host_access.c`, `host_folders.c`, `host_exit.c`|functions of C that the system does not let an app call|
|`host_crash.c`|writes to the log where the program has crashed|

- The game keeps pointers in 32 bits. The console loads an app below 4 GB, and the heap is direct memory there.
- The system stops an app that calls the kernel itself. `llvm-objdump -d build_ps5/linked.elf | grep -w syscall` must find nothing.
- Drawing calls with a storage buffer, or with strips and fans, are slow in the OpenGL library. So the renderer uses buffer textures and lists of triangles.
