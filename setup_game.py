#!/usr/bin/env python3
"""setup_game.py: prepares the files of your own copy of the game for the PlayStation 5, on Windows, macOS or Linux.

    python3 setup_game.py                       asks what it needs
    python3 setup_game.py check COPY            is this the right disc, and is it complete?
    python3 setup_game.py prepare COPY PLACE    makes the folder PLACE/tabletennis; run it again if it was stopped
    python3 setup_game.py doctor FOLDER         checks a folder "tabletennis" and names what is wrong
    python3 setup_game.py package COPY APP NEW.pkg [--icon PICTURE]
                                                makes a package of the app with music from your copy, and with your icon.
                                                APP is the .zip file of the release or a folder PPSA99706. Needs FFmpeg

    prepare ... --hd-textures                   also makes larger textures: 2.7 GB more, 45 minutes on a Mac with M5
    prepare ... --hd-videos                     also makes larger videos: 0.4 GB more, 65 minutes; needs FFmpeg
    prepare ... --hd                            both. They can also be added later to a finished folder: see docs/HD.md

COPY is an image of the Xbox 360 disc (.iso) or a folder with its files. It is never changed. PLACE can be a USB drive.
Needs Python 3.9 or newer, and NumPy, which it gets by itself into a folder of its own (.setup). HD needs a fast graphics chip,
Python 3.11 or newer and about 1 GB more in that folder for PyTorch; Linux with NVIDIA needs several GB.
"""

import argparse
import hashlib
import json
import mmap
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TABLES = HERE / "tools/assets/layouts_ps5.json"
PRIVATE = HERE / ".setup"

# As in src/installer/game_source.cpp
PROGRAM_DIGEST = "04a98280c688ae4208ae20e2983dbe2aa094b943d935509035efe1931a7679b8"
TITLE = 0x545407DF
ARCHIVES = ["assets/assets.rpf", *(f"assets/resource/{name}/{name}.rpf" for name in (
    "ambients", "characters", "charlowres", "crowd", "flash", "level", "portraits", "props", "table"))]
SOUNDS = "assets/audio/X360Banks/X360Banks.rpf"
MOVIE_COUNT = 69
ARCHIVES_SIZE = 2_720_000_000       # converted
WORKER_MEMORY = 3 << 30
HD_TEXTURES_SIZE, HD_VIDEOS_SIZE = 5_600_000_000, 500_000_000      # while they are made; the textures are put in order at the end

# For "package". pip compares them with these checksums.
TOOLS = "https://github.com/BlackBearRevived/"
WHEELS = {
    "ps5at9": TOOLS + "ps5-at9-converter/releases/download/v0.1.1/ps5_at9_converter-0.1.1-py3-none-any.whl"
              "#sha256=33c5b3ba269c8ccc978cc869bb02cc4a0d8ab6def040f22669aabb94513966ef",
    "ps5_pkgkit": TOOLS + "ps5-pkgkit/releases/download/v0.3.0/ps5_pkgkit-0.3.0-py3-none-any.whl"
                  "#sha256=71e087cb516503c3c47d255d7be665dfa4f9c858c8f47d78ad41b41f08c49759",
}
GET_FFMPEG = "macOS: brew install ffmpeg. Ubuntu: sudo apt install ffmpeg. Windows: winget install ffmpeg, then open a new window."
MUSIC, SONG = "music.xwb", 10       # what plays in the character viewer for Jesper


class Problem(Exception):
    """Something that the user can do something about. The text says what."""


def size_text(size):
    return f"{size / 1e9:.1f} GB" if size >= 1e8 else f"{size / 1e6:.1f} MB"


def show(done, total, text):
    """A line that is written over by the next one; in a file only each tenth part gets a line."""
    part = done * 100 // max(total, 1)
    if sys.stdout.isatty():
        print(f"\r  {text}: {part}%   ", end="\n" if done >= total else "", flush=True)
    elif part // 10 != show.last:
        print(f"  {text}: {part}%", flush=True)
    show.last = part // 10 if done < total else -1


show.last = -1


# ── The disc ─────────────────────────────────────────────────────────────────────────────────────────────────────────────

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"
PARTITIONS = (0, 405798912, 265879552, 34078720)        # the game partition alone, and the three kinds of discs


def list_image(data):
    """{path: (offset, size)}. A port of src/installer/disc_image.cpp, which comes from xdvdfs-core (MIT, LICENSES/xdvdfs-MIT.txt)."""
    for start in PARTITIONS:
        head = bytes(data[start + 32 * SECTOR:start + 33 * SECTOR])
        if len(head) == SECTOR and head.startswith(MAGIC) and head.endswith(MAGIC):
            break
    else:
        raise Problem("This is not an image of an Xbox 360 disc.")
    files, folders = {}, set()

    def walk(sector, size, prefix, depth):
        if size == 0:
            return
        table = bytes(data[start + sector * SECTOR:start + sector * SECTOR + size])
        if depth > 32 or size > 1 << 20 or sector in folders or len(table) != size:
            raise Problem("The disc image is damaged or cut off. Copy it again.")
        folders.add(sector)
        waiting, seen = [0], set()
        while waiting:
            at = waiting.pop()
            if at + 14 > size or at in seen:
                raise Problem("The disc image is damaged or cut off. Copy it again.")
            seen.add(at)
            left, right, first, count, kind, length = struct.unpack_from("<HHIIBB", table, at)
            if left == 0xFFFF or length == 0:
                continue                # filled space
            name = table[at + 14:at + 14 + length].decode("latin-1")
            if name in (".", "..") or any(c in name for c in "/\\\0:") or at + 14 + length > size:
                raise Problem("The disc image is damaged or cut off. Copy it again.")
            waiting += [4 * next_one for next_one in (right, left) if next_one not in (0, 0xFFFF)]
            if kind & 0x10:
                walk(first, count, prefix + name + "/", depth + 1)
            else:
                files[prefix + name] = start + first * SECTOR, count

    walk(*struct.unpack_from("<II", head, 20), "", 0)
    return files


def map_file(path):
    """The bytes of a file, read when they are used."""
    if os.path.getsize(path) == 0:
        return memoryview(b"")
    with open(path, "rb") as f:
        return memoryview(mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ))


class Copy:
    """The files of the player's copy, by their names in small letters."""

    def __init__(self, path):
        self.path, self.files = path, {}        # {small letters: (path as on the disc, size, function that gives the bytes)}
        if not path.exists():
            raise Problem(f"There is nothing at {path}.")
        if path.is_dir():
            self._folder(path)
        else:
            data = map_file(path)
            for name, (offset, size) in list_image(data).items():
                if offset + size > len(data):
                    raise Problem(f"The disc image is cut off: {name} lies behind its end. Copy it again.")
                self.files[name.lower()] = name, size, lambda offset=offset, size=size: data[offset:offset + size]

    def _folder(self, path):
        """The folder with default.xex: this one, or one up to two folders further down."""
        for pattern in ("*", "*/*", "*/*/*"):
            for program in sorted(path.glob(pattern)):
                if program.name.lower() == "default.xex":
                    for file in program.parent.rglob("*"):
                        if file.is_file():
                            name = file.relative_to(program.parent).as_posix()
                            self.files[name.lower()] = name, file.stat().st_size, lambda file=file: map_file(file)
                    return
        raise Problem(f"There is no default.xex in {path}. Choose the folder with all files of the disc, or the .iso file.")

    def read(self, name):
        return self.files[name.lower()][2]()

    def movies(self):
        return sorted(name for name in self.files if name.startswith("movies/") and name.endswith(".bik"))

    def check(self):
        """Raises Problem if this copy cannot be used."""
        from tools.assets.rpf import Archive
        if "default.xex" not in self.files:
            raise Problem("There is no default.xex on this disc, so it is not a game.")
        program = bytes(self.read("default.xex"))
        if hashlib.sha256(program).hexdigest() != PROGRAM_DIGEST:
            if find_title(program) == TITLE:
                raise Problem("This is another edition of the game, or default.xex was changed. "
                              "You need an unchanged copy of the edition for the USA and Europe.")
            raise Problem("This is another game.")
        missing = [name for name in (*ARCHIVES, SOUNDS) if name.lower() not in self.files]
        if missing:
            raise Problem(f"The copy is not complete. Missing: {', '.join(missing)}")
        if len(self.movies()) < MOVIE_COUNT:
            raise Problem(f"The copy is not complete: only {len(self.movies())} of {MOVIE_COUNT} movies are there.")
        for name in (*ARCHIVES, SOUNDS):
            try:
                Archive(self.read(name), name)
            except ValueError as e:
                raise Problem(f"The copy is damaged: {e}")


def find_title(program):
    """The number of the title in a program of the console (XEX2)."""
    if program[:4] == b"XEX2" and len(program) >= 0x18:
        for i in range(min(struct.unpack_from(">I", program, 0x14)[0], (len(program) - 0x18) // 8)):
            key, place = struct.unpack_from(">II", program, 0x18 + 8 * i)
            if key == 0x40006 and place + 16 <= len(program):
                return struct.unpack_from(">I", program, place + 12)[0]
    return 0


# ── The folder for the console ───────────────────────────────────────────────────────────────────────────────────────────

class Place:
    """The folder "tabletennis", as the app looks for it."""

    def __init__(self, root):
        self.root = root
        self.game, self.archives = root / "game", root / "converted/assets"
        self.mark, self.record = root / "installing.txt", root / "installed.json"
        self.store, self.log, self.manifest = (self.archives / name for name in ("store.bin", "store.log", "manifest.json"))

    def map(self, archive):
        return self.archives / (archive.lower() + ".map")


def write_file(path, text):
    from tools.assets.store import replace
    replace(path, text.encode())


def copy_file(data, path, done):
    """A copy gets its name when it is whole."""
    path.parent.mkdir(parents=True, exist_ok=True)
    unfinished = path.with_name(path.name + ".new")
    with open(unfinished, "wb") as f:
        for at in range(0, len(data), 8 << 20):
            part = data[at:at + (8 << 20)]
            f.write(part)
            done(len(part))
        f.flush()
        os.fsync(f.fileno())
    os.replace(unfinished, path)


def count_jobs():
    """Each process can need a lot of memory."""
    try:
        memory = os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES")
    except (AttributeError, ValueError, OSError):       # Windows
        import ctypes
        status = (ctypes.c_ulonglong * 8)()
        ctypes.cast(status, ctypes.POINTER(ctypes.c_ulong))[0] = ctypes.sizeof(status)
        memory = status[1] if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)) else 0
    return max(1, min(os.cpu_count() or 1, memory // WORKER_MEMORY, 8))


def convert(copy, place, tables):
    from tools.assets.convert import Converter
    from tools.assets.layout import Layouts
    from tools.assets.rpf import Archive
    from tools.assets.store import Store
    archives = [(name, Archive(copy.read(name), name)) for name in ARCHIVES]
    sizes = {path: entry.stored for name, archive in archives for path, _, entry in archive.walk(name.lower() + "/")
             if path.endswith(".xeck")}
    layouts = Layouts.read("console", tables["console"]), Layouts.read("ps5", tables["host"])
    converter = Converter(Store(place.archives), [], False, *layouts)
    done = sum(size for path, size in sizes.items() if path in converter.store.files)

    def tell(path, is_done):
        nonlocal done
        done += sizes[path]
        show(done, sum(sizes.values()), "Converting players, arenas and menus")
    converter.tell = tell
    for name, archive in archives:
        converter.prepare(archive, name, count_jobs())
        converter.run(archive, name)
        if converter.failed or converter.missing:
            raise Problem("These files could not be converted: " + ", ".join([*converter.failed, *converter.missing]))
    return converter.store


def write_log(place, store, tables):
    """store.log, from which the app can go on, in place of the converter's own manifest: see src/installer/asset_store.cpp."""
    lines = [f"Table Tennis store 1 {tables['converter']} {int(tables['digest'], 16):016x}"]
    lines += [f"p {digest} {at} {size}" for digest, (at, size) in store.pieces.items()]
    for path, file in store.files.items():
        classes = [tables["numbers"][name] for name in file["classes"]]
        pieces = [number for at, size, _, where in file["pieces"] for number in (at, size, where)]
        lines.append(" ".join(map(str, ["f", file["stored"], file["size"], file["source"], len(classes), *classes,
                                        len(file["pieces"]), *pieces, path])))
    lines.append(f"e {store.manifest['end']}")
    write_file(place.log, "\n".join(lines) + "\n")


def prepare(copy, place):
    tables = json.loads(TABLES.read_text())
    if place.record.exists() and not place.mark.exists():
        print(f"{place.root} is finished already. Checking it.")
        return doctor(place)
    if place.store.exists() and not place.manifest.exists():
        raise Problem(f"{place.archives} has converted files that this script has not made. Nothing was changed. "
                      "Move or delete that folder, or choose another place.")
    copies = [name for name in (SOUNDS.lower(), *copy.movies())]

    def target(name):
        return place.game / (SOUNDS if name == SOUNDS.lower() else copy.files[name][0])
    copies = [name for name in copies if not target(name).exists() or target(name).stat().st_size != copy.files[name][1]]
    there = place.store.stat().st_size if place.store.exists() else 0
    needed = max(ARCHIVES_SIZE - there, 0) + sum(copy.files[name][1] for name in copies)
    place.root.mkdir(parents=True, exist_ok=True)
    free = shutil.disk_usage(place.root).free
    if free < needed:
        raise Problem(f"There is not enough room in {place.root}: {size_text(needed)} are needed, {size_text(free)} are free.")
    print(f"Writing to {place.root}. You can stop with Ctrl+C and run this again: it goes on where it was.")
    write_file(place.mark, "The game is not completely installed. It goes on at the next start.\n")
    store = convert(copy, place, tables)
    store.out.close()
    done, total = 0, sum(copy.files[name][1] for name in copies)

    def add(count):
        nonlocal done
        done += count
        show(done, total, "Copying sounds and movies")
    for name in copies:
        copy_file(copy.read(name), target(name), add)
    write_log(place, store, tables)
    record = {"game": f"{TITLE:08X}", "converter": tables["converter"], "layouts": tables["digest"]}
    record.update((copy.files[name][0], copy.files[name][1]) for name in copy.movies())
    write_file(place.record, json.dumps(record, indent=2) + "\n")      # the app reads it line by line
    problems = find_problems(place, tables)
    if problems:
        raise Problem("The finished folder is not right:\n  " + "\n  ".join(problems))
    place.manifest.unlink()
    place.mark.unlink()
    print(f"\nThe game is finished, and everything was checked: {place.root}")
    return 0


def show_next(place):
    print(f"""
Done: {place.root}

Next, one of these two ways:
  USB drive:  the folder has to be at the top of the drive, named "tabletennis". Connect the drive to the console.
  Network:    copy the whole folder to /data/tabletennis on the console, for instance with FTP.
Then start the app.""")


# ── HD textures and HD videos ──────────────────────────────────────────────────────────────────────────────────────────────

def check_hd(place, wants_textures, wants_videos):
    """Says before the long work what is missing for it."""
    if wants_videos and not (shutil.which("ffmpeg") and shutil.which("ffprobe")):
        raise Problem("The HD videos need FFmpeg. " + GET_FFMPEG)
    import torch
    if not (torch.cuda.is_available() or torch.backends.mps.is_available()):
        raise Problem("PyTorch finds no graphics chip that it can use, and without one HD takes days. Nothing was changed.\n"
                      "Windows, and Linux with AMD, need another PyTorch: see \"Graphics chips\" in docs/HD.md. "
                      "Without --hd the game is prepared as usual.")
    hd = place.archives / "hd"
    there = sum(f.stat().st_size for f in hd.rglob("*") if f.is_file()) if hd.is_dir() else 0
    needed = HD_TEXTURES_SIZE * wants_textures + HD_VIDEOS_SIZE * wants_videos - there
    if not place.record.exists():
        needed += ARCHIVES_SIZE - (place.store.stat().st_size if place.store.exists() else 0)
    free = shutil.disk_usage(place.root if place.root.exists() else place.root.parent).free
    if free < needed:
        raise Problem(f"There is not enough room for HD: {size_text(needed)} are needed, {size_text(free)} are free. Nothing was changed.")


def make_hd(copy, place, wants_textures, wants_videos):
    from tools.assets.rpf import Archive
    hd = place.archives / "hd"
    if wants_textures:
        from tools.assets import hd_textures
        print("\nHD textures:", flush=True)
        hd_textures.main(["--output", str(hd)], [(name.lower(), Archive(copy.read(name), name)) for name in sorted(ARCHIVES)])
    if wants_videos:
        from tools.assets import hd_movies
        print("\nHD videos:", flush=True)
        try:
            hd_movies.main(["--game", str(place.game), "--output", str(hd / "movies")])
        except SystemExit as e:
            if e.code:
                raise
    print("\nSwitch HD on in the game: hold R3, press left on the directional pad.")


# ── A package of one's own ─────────────────────────────────────────────────────────────────────────────────────────────────

def read_song(copy):
    """The song as a file that FFmpeg can read. The game has it as XMA2, in a wave bank (XWB) of the console."""
    from tools.assets.rpf import Archive
    sounds = Archive(copy.read(SOUNDS), SOUNDS)
    bank = sounds.read(next(entry for entry in sounds.entries if entry.path.lower() == MUSIC))
    parts = [struct.unpack_from(">II", bank, 8 + 8 * i) for i in range(5)]      # place and size
    entry_size, = struct.unpack_from(">I", bank, parts[0][0] + 72)
    length, sound, at, size = struct.unpack_from(">4I", bank, parts[1][0] + SONG * entry_size)
    length, channels, rate = length >> 4, sound >> 1 & 7, sound >> 4 & 0x3FFFF
    data = bytes(bank[parts[4][0] + at:parts[4][0] + at + size])
    more = struct.pack("<HIIIIIIIBBH", 1, 3, length, 0x10000, 0, length, 0, 0, 0, 4, -(-size // 0x10000))
    form = struct.pack("<HHIIHHH", 0x166, channels, rate, channels * rate * 2, channels * 2, 16, len(more)) + more
    chunks = b"WAVEfmt " + struct.pack("<I", len(form)) + form + b"data" + struct.pack("<I", size) + data
    return b"RIFF" + struct.pack("<I", len(chunks)) + chunks


def run_tool(what, *command, **options):
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **options)
    if result.returncode != 0:
        raise Problem(f"{what} failed:\n{result.stdout.decode(errors='replace').strip()[-2000:]}")


def make_package(copy, app, target, icon):
    ffmpeg = "ffmpeg", "-nostdin", "-v", "error", "-y", "-i"
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        if app.is_dir():
            shutil.copytree(app, folder / "app/PPSA99706")
        else:
            with zipfile.ZipFile(app) as f:
                f.extractall(folder / "app")
        title = folder / "app/PPSA99706"
        if not (title / "eboot.bin").is_file() or not (title / "sce_sys/param.json").is_file():
            raise Problem(f"{app} is not the app. Take the .zip file of the release, or a folder PPSA99706 with eboot.bin in it.")
        if icon:
            # The console takes 512 x 512. What is transparent gets a dark ground.
            run_tool("Reading the icon", *ffmpeg, icon, "-filter_complex",
                     "[0]scale=512:512:force_original_aspect_ratio=decrease,format=rgba[icon];color=0x301014:s=512x512[ground];"
                     "[ground][icon]overlay=(W-w)/2:(H-h)/2,format=rgb24", "-frames:v", "1", title / "sce_sys/icon0.png")
        print("Making the music for the home screen ...", flush=True)
        (folder / "song.xma").write_bytes(read_song(copy))
        run_tool("Reading the music", *ffmpeg, folder / "song.xma", "-ar", "48000", folder / "song.wav")
        run_tool("Converting the music", sys.executable, "-m", "ps5at9", "-i", folder / "song.wav", "-o", title / "sce_sys/snd0.at9",
                 "--duration", "max", "--fade-in", "0.05", "--fade-out", "3")
        print("Making the package ...", flush=True)
        run_tool("Making the package", sys.executable, "-m", "ps5_pkgkit", "build", title, "-o", folder / "new.pkg")
        run_tool("Checking the package", sys.executable, "-m", "ps5_pkgkit", "verify", folder / "new.pkg")
        shutil.move(folder / "new.pkg", target)
    print(f"""
Done: {target}

It is for you alone: the music belongs to the game. Close the game and install this package in place of the app.
Your folder "tabletennis" with the saved games stays as it is.""")
    return 0


# ── Doctor ───────────────────────────────────────────────────────────────────────────────────────────────────────────────

def read_map(path):
    """The end of the last piece in store.bin, and {class: digest}."""
    data = path.read_bytes()
    magic, form, version, count, _, pieces, names_size = struct.unpack_from("<4s3IQ2I", data)
    names = data[len(data) - names_size:]
    if magic != b"TTAM" or form != 1 or len(data) != 0x20 + 16 * count + 24 * pieces + names_size:
        raise ValueError
    classes, end = {}, 0
    for i in range(count):
        digest, name, _ = struct.unpack_from("<Q2I", data, 0x20 + 16 * i)
        classes[names[name:names.index(b"\0", name)].decode()] = f"{digest:016x}"
    for i in range(pieces):
        _, size, where = struct.unpack_from("<3Q", data, 0x20 + 16 * count + 24 * i)
        end = max(end, 0 if where == (1 << 64) - 1 else where + size)
    return version, end, classes


def find_problems(place, tables):
    from tools.assets.layout import Layouts
    from tools.assets.rpf import Archive
    problems, end = [], 0
    layouts = Layouts.read("ps5", tables["host"])
    for name in ARCHIVES:
        path = place.map(name)
        if not path.is_file():
            problems.append(f"{path} is missing.")
            continue
        try:
            version, last, classes = read_map(path)
        except (ValueError, struct.error):
            problems.append(f"{path} is damaged.")
            continue
        end = max(end, last)
        if version != tables["converter"] or any(n in layouts.classes and layouts.digest(n) != d for n, d in classes.items()):
            problems.append(f"{path} was made for another version of the app.")
    size = place.store.stat().st_size if place.store.is_file() else 0
    if size < end or size == 0:
        problems.append(f"{place.store} is " + (f"cut off: {size} bytes, at least {end} are needed." if size else "missing or empty."))
    elif place.log.is_file():
        problems += check_pieces(place)
    else:
        problems.append(f"{place.log} is missing. The game works without it, but the converted files cannot be checked.")
    sounds = place.game / SOUNDS
    if not sounds.is_file():
        problems.append(f"{sounds} is missing.")
    else:
        try:
            Archive(map_file(sounds), sounds.name)
        except ValueError as e:
            problems.append(f"{sounds} is damaged or cut off: {e}")
    return problems + check_movies(place) + check_hd_textures(place)


def check_pieces(place):
    """store.log has the digest of each piece."""
    pieces, bad = [], 0
    for line in place.log.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("p "):
            _, digest, at, size = line.split()
            pieces.append((int(at), int(size), digest))
    total, done, data = sum(size for _, size, _ in pieces), 0, map_file(place.store)
    for at, size, digest in sorted(pieces):
        bad += hashlib.sha256(data[at:at + size]).hexdigest() != digest
        done += size
        show(done, total, "Checking the converted files")
    if not pieces:
        return [f"{place.log} is damaged."]
    return [f"{place.store} is damaged: {bad} of {len(pieces)} parts are not right. Copy it again."] if bad else []


def check_movies(place):
    folder = place.game / "movies"
    there = {f"movies/{path.name}".lower(): path for path in folder.glob("*")} if folder.is_dir() else {}
    try:
        wanted = {k: v for k, v in json.loads(place.record.read_text()).items() if k.lower().startswith("movies/")}
    except (OSError, ValueError):
        wanted = {}         # copied by hand: only their number is known
    problems = [f"{place.game / name} is " + ("cut off or changed." if name.lower() in there else "missing.")
                for name, size in wanted.items() if name.lower() not in there or there[name.lower()].stat().st_size != size]
    count = sum(name.endswith(".bik") for name in there)
    if not wanted and count < MOVIE_COUNT:
        problems.append(f"{folder} has {count} movies, {MOVIE_COUNT} are needed.")
    return problems


def check_hd_textures(place):
    index, textures = (place.archives / "hd" / name for name in ("index.bin", "textures.bin"))
    if not index.is_file():
        return []
    data = index.read_bytes()
    if data[:4] != b"TTHD" or len(data) != 16 + 32 * struct.unpack_from("<I", data, 8)[0]:
        return [f"{index} is damaged or cut off."]
    end = max((sum(struct.unpack_from("<QI", data, at + 16)) for at in range(16, len(data), 32)), default=0)
    size = textures.stat().st_size if textures.is_file() else 0
    return [f"{textures} is cut off or missing: {size} bytes, at least {end} are needed."] if size < end else []


def doctor(place):
    if not place.root.is_dir() or not (place.game.is_dir() or place.archives.is_dir()):
        raise Problem(f"{place.root} has no folders \"game\" and \"converted\". Choose the folder \"tabletennis\" itself.")
    problems = find_problems(place, json.loads(TABLES.read_text()))
    if place.mark.exists():
        problems.insert(0, "It is not finished. Run \"prepare\" again with the same place, or let the app go on.")
    if place.root.name != "tabletennis":
        problems.append(f"On the console the folder has to be named \"tabletennis\", not \"{place.root.name}\".")
    for problem in problems:
        print(f"  ✗ {problem}")
    print(f"{len(problems)} problem{'s' * (len(problems) != 1)} found." if problems else "Everything is there and in order.")
    return 1 if problems else 0


# ── Start ────────────────────────────────────────────────────────────────────────────────────────────────────────────────

def get_packages(*names):
    """Starts again with a Python that has them. The user's own Python is not changed."""
    imports = "import " + ", ".join(names)
    try:
        exec(imports)
        return
    except ImportError:
        pass
    python = PRIVATE / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    if Path(sys.prefix).resolve() == PRIVATE.resolve():
        raise Problem(f"{', '.join(names)} does not work here. Delete the folder {PRIVATE} and start again.")
    try:
        if not python.exists() or subprocess.run([python, "-c", imports], capture_output=True).returncode != 0:
            print(f"Getting {', '.join(names)}, once, into {PRIVATE}", flush=True)
            if not python.exists() or subprocess.run([python, "-m", "pip", "--version"], capture_output=True).returncode != 0:
                subprocess.run([sys.executable, "-m", "venv", "--clear", PRIVATE], check=True)
            subprocess.run([python, "-m", "pip", "install", "--quiet", "--disable-pip-version-check",
                            *(WHEELS.get(name, name) for name in names)], check=True)
    except (subprocess.CalledProcessError, OSError):
        raise Problem(f"{', '.join(names)} could not be installed. Look whether you are online. On Ubuntu and Debian you also need: "
                      "sudo apt install python3-venv")
    try:
        sys.exit(subprocess.run([python, __file__, *sys.argv[1:]]).returncode)
    except KeyboardInterrupt:
        sys.exit(130)


def ask(question):
    """A path, also as a terminal writes it when a file is dragged into it."""
    while True:
        text = input(question).strip()
        if len(text) > 1 and text[0] == text[-1] and text[0] in "'\"":
            text = text[1:-1]
        elif os.name != "nt" and not Path(text).expanduser().exists():
            text = text.replace("\\", "")
        if text:
            return Path(text).expanduser()


def ask_yes(question):
    return input(question + " [y/N] ").strip().lower() in ("y", "yes")


def main():
    parser = argparse.ArgumentParser(usage=__doc__.partition("\n\n")[2], add_help=True)
    parser.add_argument("command", nargs="?", choices=("check", "prepare", "doctor", "package"))
    parser.add_argument("paths", nargs="*", type=Path)
    parser.add_argument("--hd", action="store_true")
    parser.add_argument("--hd-textures", action="store_true")
    parser.add_argument("--hd-videos", action="store_true")
    parser.add_argument("--icon", type=Path)
    options = parser.parse_args()
    if sys.version_info < (3, 9):
        raise Problem("This needs Python 3.9 or newer.")
    if options.command is None:
        print("This prepares your own copy of the game for the PlayStation 5.\n")
        options.command = "prepare"
        options.paths = [ask("1. Your copy: drag the .iso file, or the folder of the disc, into this window and press Enter: "),
                         ask("2. Where to write: drag a USB drive or a folder with 4.2 GB of free space here and press Enter: ")]
        print("3. HD is optional and can be added later. It needs a fast graphics chip and takes long.")
        options.hd_textures = ask_yes("   Larger textures? 45 minutes on a Mac with M5, 2.7 GB more, clear to see at 4K.")
        options.hd_videos = ask_yes("   Larger videos? 65 minutes, 0.4 GB more, little to see. Needs FFmpeg.")
        # The script may start itself again, with a Python that has the packages: it must not ask again.
        sys.argv[1:] = ["prepare", *map(str, options.paths), *["--hd-textures"] * options.hd_textures, *["--hd-videos"] * options.hd_videos]
    if len(options.paths) != {"prepare": 2, "package": 3}.get(options.command, 1):
        parser.error("wrong number of paths")
    wants_textures, wants_videos = options.hd or options.hd_textures, options.hd or options.hd_videos
    wants_hd = wants_textures or wants_videos
    if wants_hd and options.command != "prepare":
        parser.error("--hd is only for prepare")
    if options.icon and options.command != "package":
        parser.error("--icon is only for package")
    if (wants_hd or options.command == "package") and sys.version_info < (3, 11):
        raise Problem("HD and packages need Python 3.11 or newer.")
    first = options.paths[0].expanduser()
    get_packages("numpy", *["torch", "spandrel"] * wants_hd, *WHEELS if options.command == "package" else ())
    if options.command == "doctor":
        return doctor(Place(first.resolve()))
    copy = Copy(first)
    copy.check()
    print(f"This is the right disc, and it is complete: {first}")
    if options.command == "check":
        return 0
    if options.command == "package":
        app, target = (path.expanduser() for path in options.paths[1:])
        for path in (app, *[options.icon] * bool(options.icon)):
            if not path.exists():
                raise Problem(f"There is nothing at {path}.")
        if target.suffix.lower() != ".pkg" or not target.resolve().parent.is_dir():
            raise Problem(f"{target} has to be the name of a new .pkg file in a folder that exists.")
        if not shutil.which("ffmpeg"):
            raise Problem("This needs FFmpeg. " + GET_FFMPEG)
        return make_package(copy, app, target, options.icon)
    place = options.paths[1].expanduser().resolve()
    if not place.is_dir():
        raise Problem(f"There is no folder or drive {place}.")
    place = Place(place if place.name == "tabletennis" else place / "tabletennis")
    if wants_hd:
        check_hd(place, wants_textures, wants_videos)
    if prepare(copy, place) != 0:
        return 1
    if wants_hd:
        make_hd(copy, place, wants_textures, wants_videos)
    show_next(place)
    return 0


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    try:
        sys.exit(main())
    except Problem as e:
        sys.exit(f"\n{e}")
    except KeyboardInterrupt:
        sys.exit("\nStopped. What is finished is kept: run the same command again to go on.")
    except OSError as e:
        sys.exit(f"\nReading or writing failed: {e}\nLook whether the drive is still connected and has room, then run it again.")
