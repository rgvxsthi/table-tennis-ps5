# HD textures and HD videos

Two extras for the versions with OpenGL (PlayStation 5 and Linux). Both are optional: the game is complete without them. You make them on your own computer out of your own copy of the game, copy them beside the game, and switch them on in the settings menu.

||HD textures|HD videos|
|-|-|-|
|**What gets better**|skin, clothes, floors, tables, boards and lettering in matches and menus|the main menu, the clips of the venues, the intro and the logos|
|**How much one sees**|clear in close-ups and at 1440p or 4K|little: cleaner edges and lettering|
|**Result**|1995 textures, 2 or 4 times larger|23 movies with 2560x1440 instead of 1280x720|
|**Space on the console**|2.7 GB|0.4 GB|
|**Time to make them**, Mac with M5|about 45 minutes|about 65 minutes|

> **Keep the result for yourself.** It is made of the pictures of the game, which belong to their owner. The tools may be shared, the finished files may not. So nobody can offer them here for download.

## What you need

- **The files of your disc** in `gamefiles/`, as for the [conversion of the game](DECOMPILATION.md#linux): `gamefiles/assets/assets.rpf` and `gamefiles/movies/`
- **A computer with a fast graphics chip.** Tried on a Mac with an M5 and 24 GB of memory. The tools can also use a chip of NVIDIA (`cuda`), or only the processor, but then the videos take days: about 45 seconds for each of their 8,000 pictures. Neither has been tried for everything.
- **Python 3.11 or later**, on macOS or Linux. The tool for the textures does not run on Windows
- **[FFmpeg](https://ffmpeg.org) 5.1 or later**, only for the videos: `brew install ffmpeg` on a Mac, `sudo apt install ffmpeg` on Ubuntu
- **Free space:** about 1 GB for the Python packages, and 6 GB for the textures while they are made

The tools get their models, 30 MB and 2.5 MB, from the pages of the authors the first time and check them. Nothing of yours is sent anywhere.

## 1. Prepare Python, once

In the folder of this project:

```bash
python3 -m venv hd
hd/bin/pip install numpy torch spandrel
```

This makes a folder `hd` with everything that the tools need. Delete it when you are done.

## 2. Make the textures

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

## 3. Make the videos

```bash
hd/bin/python -m tools.assets.hd_movies --list
hd/bin/python -m tools.assets.hd_movies
```

- The main menu comes first. It can be stopped too; finished movies stay.
- For a quick try: `hd/bin/python -m tools.assets.hd_movies mainmenu` makes only the main menu, in 6 minutes.

The result is in `converted/assets/hd/movies/`, one file for each movie of the disc. There is no sound in them. The game takes it from the original movie, so leave that where it is.

## 4. Copy them

|From the computer|To the PlayStation 5|
|-|-|
|`converted/assets/hd/textures.bin`|`/data/tabletennis/converted/assets/hd/textures.bin`|
|`converted/assets/hd/index.bin`|`/data/tabletennis/converted/assets/hd/index.bin`|
|`converted/assets/hd/movies/`|`/data/tabletennis/converted/assets/hd/movies/`|

- Close the game first, and copy `index.bin` last: the game takes it as the sign that the textures are there.
- If your game is on a USB drive, the folder is `tabletennis/converted/assets/hd/` on that drive.
- The other files in `converted/assets/hd/`, such as `done.json` and those with `.pth`, are only for the tools.
- **On Linux** there is nothing to copy if you start the game from the folder of the project.

## 5. Switch them on

1. Start the game.
2. Hold **R3** and press **left** on the directional pad.
3. Set "HD textures" and "HD videos" to "On".

The game remembers it. **Each line is only in the menu if its files are there**, so a missing line means that the game does not find them. It looks each time you open the menu.

The textures come within a few seconds, the videos from the next one that starts. The textures take up to 1.5 GB of the console's memory.

## If something is wrong

|What you see|What to do|
|-|-|
|The line is not in the menu|Compare the path with the table in step 4, letter by letter. A folder is often there twice, such as `hd/hd/`|
|"HD textures" is on, but nothing changes|Look into the [log](PS5.md#where-the-files-go) for `[hd]`. `a pack with 1995 larger textures` is right. `cannot be read` means that a file is damaged or not complete: copy both again|
|A video looks as before|Look for `[movie]` in the log. It names the file and the reason. The game then plays the original|
|The tool does not find the game|Start it in the folder of the project, or name the folder: `--game /path/to/disc`|
|The tool stops because of memory|Close other programs and start it again; it goes on|

To get rid of them, switch both off and delete the folder `hd` in `converted/assets/`.

## What the tools do

They enlarge pictures with small neural networks. Afterwards they set the colours back to those of the original, so that the game keeps its look. Letters and logos are only resampled, so that none gets another shape. Normal maps, masks and light maps stay as they are. The details and the licences of the models are in [tools/assets/README.md](../tools/assets/README.md).
