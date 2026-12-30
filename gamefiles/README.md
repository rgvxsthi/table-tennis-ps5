# Files of the game

This folder is empty in the repository. The program needs the files of your own copy of Rockstar Presents Table Tennis (Xbox 360), and they must never be committed; git ignores everything here except this page.

Copy or link from the extracted disc:

|From the disc|To|What it holds|
|-|-|-|
|`assets/`|`gamefiles/assets/`|the archives with models, levels, characters, effects and tables, and the sound banks|
|`movies/`|`gamefiles/movies/`|the movies|
|`default.xex`|`gamefiles/default.xex`|the program; only the installer and `setup_game.py` read it, to know the edition|

The Mac and iOS versions do not read these files directly. The scripts in `tools/assets` convert them once, before the game runs: see [tools/assets/README.md](../tools/assets/README.md), and [docs/apple/SHADERS.md](../docs/apple/SHADERS.md) for the shaders.
