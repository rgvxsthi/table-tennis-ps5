# HD textures and HD videos

Two extras for the versions with OpenGL (PlayStation 5 and Linux). Both are optional: the game is complete without them. You make them on your own computer out of your own copy of the game, and switch them on in the settings menu.

||HD textures|HD videos|
|-|-|-|
|**What gets better**|skin, clothes, floors, tables, boards and lettering in matches and menus|the main menu, the clips of the venues, the intro and the logos|
|**How much one sees**|clear in close-ups and at 1440p or 4K|little: cleaner edges and lettering|
|**Result**|1995 textures, 2 or 4 times larger|23 movies with 2560x1440 instead of 1280x720|
|**Space on the console**|2.7 GB|0.4 GB|
|**Time to make them**, Mac with M5|about 45 minutes|about 65 minutes|

> **Keep the result for yourself.** It is made of the pictures of the game, which belong to their owner. The tools may be shared, the finished files may not. So nobody can offer them here for download.

## What you need

- **Your copy of the disc**, an `.iso` file or a folder with its files
- **A computer with a fast graphics chip**, see [below](#graphics-chips). Only a Mac with an M5 and 24 GB of memory has made everything so far
- **Python 3.11 or later**
- **[FFmpeg](https://ffmpeg.org) 5.1 or later**, only for the videos: `brew install ffmpeg` on a Mac, `sudo apt install ffmpeg` on Ubuntu, `winget install ffmpeg` on Windows
- **Free space:** 1 GB for the Python packages, or several with a chip of NVIDIA, and 6 GB for the textures while they are made

The tools get their models, 30 MB and 2.5 MB, from the pages of the authors the first time and check them. Nothing of yours is sent anywhere.

## Make them with the setup script

In the folder of this project. COPY is your `.iso` file or folder, PLACE is where the folder `tabletennis` is or will be:

|Command|What it makes|
|-|-|
|`python3 setup_game.py prepare COPY PLACE --hd`|both|
|`python3 setup_game.py prepare COPY PLACE --hd-textures`|only the textures|
|`python3 setup_game.py prepare COPY PLACE --hd-videos`|only the videos|

- It prepares the game first if that has not been done. **A finished folder gets only what is missing.**
- Without a command, `python3 setup_game.py` asks whether you want HD.
- It gets the Python packages by itself, into the folder `.setup`. Delete that when you are done.
- **You can stop it with Ctrl+C.** The same command goes on from there.

Then copy the folder `tabletennis` to the console as [usual](PS5.md#with-a-computer), or only the files of [this table](#copy-them), and [switch HD on](#switch-them-on).

## Graphics chips

|Chip|State|
|-|-|
|Mac with Apple chip|works by itself; everything was made on an M5|
|NVIDIA on Linux|should work by itself; not tried|
|NVIDIA on Windows, AMD on Linux|needs another PyTorch, see below; not tried|
|Others, or none|the script refuses: the videos alone would take days|

If the script says that PyTorch finds no graphics chip:

1. Open [pytorch.org/get-started/locally](https://pytorch.org/get-started/locally/), choose your system, "Pip", and CUDA for NVIDIA or ROCm for AMD. Copy the address behind `--index-url`.
2. Put it into this command, in the folder of this project. On Windows it starts with `.setup\Scripts\python`:

```bash
.setup/bin/python -m pip install --force-reinstall torch --index-url ADDRESS
```

3. Start the script again.

## Make them step by step

The script does all of this by itself. The single tools are for tries with a part of the game. They read the files of your disc in `gamefiles/`, as for the [conversion of the game](DECOMPILATION.md#linux): `gamefiles/assets/assets.rpf` and `gamefiles/movies/`.

### Prepare Python, once

In the folder of this project:

```bash
python3 -m venv hd
hd/bin/pip install numpy torch spandrel
```

This makes a folder `hd` with everything that the tools need. Delete it when you are done.

### Make the textures

See what there is to do. This takes a few seconds and changes nothing:

```bash
hd/bin/python -m tools.assets.hd_textures --list
```

It should say `3447 textures, 1995 of them get larger`. Then make them:

```bash
hd/bin/python -m tools.assets.hd_textures
```

- It says how many are done and how many minutes are left, and ends with `done in ... minutes`.
- **You can stop it with Ctrl+C.** The same command goes on from there.
- For a quick try, name a part of the game: `hd/bin/python -m tools.assets.hd_textures flash` makes only the menus, in 3 minutes.

The result is in `converted/assets/hd/`: `index.bin` and `textures.bin`.

### Make the videos

```bash
hd/bin/python -m tools.assets.hd_movies --list
hd/bin/python -m tools.assets.hd_movies
```

- The main menu comes first. It can be stopped too; finished movies stay.
- For a quick try: `hd/bin/python -m tools.assets.hd_movies mainmenu` makes only the main menu, in 6 minutes.

The result is in `converted/assets/hd/movies/`, one file for each movie of the disc. There is no sound in them. The game takes it from the original movie, so leave that where it is.

## Copy them

|From the computer|To the PlayStation 5|
|-|-|
|`converted/assets/hd/textures.bin`|`/data/tabletennis/converted/assets/hd/textures.bin`|
|`converted/assets/hd/index.bin`|`/data/tabletennis/converted/assets/hd/index.bin`|
|`converted/assets/hd/movies/`|`/data/tabletennis/converted/assets/hd/movies/`|

- Close the game first, and copy `index.bin` last: the game takes it as the sign that the textures are there.
- If your game is on a USB drive, the folder is `tabletennis/converted/assets/hd/` on that drive.
- The other files in `converted/assets/hd/`, such as `done.json` and those with `.pth`, are only for the tools.
- **On Linux** there is nothing to copy if you start the game from the folder of the project.

## Switch them on

1. Start the game.
2. Hold **R3** and press **left** on the directional pad.
3. Set "HD textures" and "HD videos" to "On".

The game remembers it. **Each line is only in the menu if its files are there**, so a missing line means that the game does not find them. It looks each time you open the menu.

The textures come within a few seconds, the videos from the next one that starts. The textures take up to 1.5 GB of the console's memory.

## If something is wrong

|What you see|What to do|
|-|-|
|The line is not in the menu|Compare the path with the table in [Copy them](#copy-them), letter by letter. A folder is often there twice, such as `hd/hd/`|
|"HD textures" is on, but nothing changes|Look into the [log](PS5.md#where-the-files-go) for `[hd]`. `a pack with 1995 larger textures` is right. `cannot be read` means that a file is damaged or not complete: copy both again|
|A video looks as before|Look for `[movie]` in the log. It names the file and the reason. The game then plays the original|
|The tool does not find the game|Start it in the folder of the project, or name the folder: `--game /path/to/disc`|
|The script finds no graphics chip|See [Graphics chips](#graphics-chips)|
|The tool stops because of memory|Close other programs and start it again; it goes on|

To get rid of them, switch both off and delete the folder `hd` in `converted/assets/`.

## What the tools do

They enlarge pictures with small neural networks. Afterwards they set the colours back to those of the original, so that the game keeps its look. Letters and logos are only resampled, so that none gets another shape. Normal maps, masks and light maps stay as they are. The details and the licences of the models are in [tools/assets/README.md](../tools/assets/README.md).
