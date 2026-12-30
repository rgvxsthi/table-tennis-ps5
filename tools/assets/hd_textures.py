"""hd_textures.py: makes larger textures out of those on the disc, for the setting "HD textures" of the hosts with OpenGL.

    python3 -m tools.assets.hd_textures --game FOLDER --output CONVERTED/assets/hd      everything
    ... TEXT...         only what is used in files with one of the texts in their path; level/brazil: both parts
    ... --list          only what there is and what would be done; the time is said soon after the start
    ... --view FOLDER   also writes each new picture as a .png beside the old one, to look at
    ... --device NAME   mps, cuda or cpu; default: the fastest there is

It can be stopped at any time and goes on where it was. A texture is made again only if its recipe has changed, see
the function `recipe`.
The pack is made of the pictures of the game and belongs to the owner of the game: keep it for yourself, do not share it.

Needs Python 3.11 with numpy, torch and spandrel. The model is PBRify RPLKSRd V3 (CC0 1.0), 30 MB, which the tool gets from
its author's page the first time and checks. Nothing is ever sent: all work is done on this computer.

The pack, little-endian, read by src/platform/opengl/gl_hd_textures.cpp:

    index.bin       "TTHD", version, number of textures, 0; for each texture, sorted by its first number:
                    content_hash (8 bytes), width, height of the original (2 bytes each), format of the original,
                    doublings of the size, levels, kind (1 byte each), offset (8 bytes), size, rank (4 bytes each)
    textures.bin    the levels of each texture one after the other, as blocks of BC7, only its modes 5 and 6; sorted by
                    rank and by the file of the game, so that what is loaded together is read together
    done.json       for this tool only
"""

import argparse
import hashlib
import itertools
import json
import multiprocessing
import os
import re
import struct
import sys
import time
import urllib.request
import warnings
from collections import Counter
from pathlib import Path

import numpy as np

from .rpf import Archive
from .store import replace
from .texture import Texture

VERSION = 2
MODEL = "https://github.com/Kim2091/Kim2091-Models/releases/download/4x-PBRify_RPLKSRd_V3/4x-PBRify_RPLKSRd_V3.pth"
MODEL_DIGEST = "1325a08842ebfc18aea90e71594aa9b9e82b9c7e16321dccf5b757884a22daf1"
COLOR, LETTERS = 0, 1                                       # kinds
PICTURES = {"diffusetex", "decaltex"}                       # what a shader reads as a picture; the rest is data
BC1, BC2, BC3, RGBA8 = 18, 19, 20, 6

# ── What is done with which texture ──────────────────────────────────────────────────────────────────────────────────


def recipe(use):
    """(method, how many times larger) or None: it stays as it is. To be changed here; what is changed is made again."""
    if use["dimension"] != 1 or use["format"] not in (BC1, BC2, BC3, RGBA8):
        return None                                         # cube maps; volumes, whose smaller levels have fewer layers
    paths, longest = " ".join(use["files"]), max(use["width"], use["height"])
    if "resource/flash/" in paths and re.search(r"-font\d+-", use["name"]):
        return "letters", 4
    if "resource/portraits/" in paths:
        return ("model", 2) if use["width"] == 1280 else None       # the others are for screens of 4:3
    if "resource/flash/" not in paths and (not use["variables"] or not use["variables"] <= PICTURES):
        return None                                         # normal maps, masks, light maps
    if longest < 16 or re.search(r"dummy|reflectionlod|shadow", use["name"]):
        return None
    if re.search(r"resource/(table|props)/", paths):
        return "model", 4 if longest <= 512 else 2          # the table fills the lower half of the picture
    return "model", 4 if longest <= 256 else 2


# ── The files of the game ────────────────────────────────────────────────────────────────────────────────────────────

TEXTURES = 0x8202CC84, 0x8202CD54       # the table of grcTextureXenon; the second one is only in pongui_001, which is older
REFERENCE, TEXTURE_VARIABLE = 0x8202CEDC, 6                 # the table of grcTextureReference; the type of a grmShaderVar


def rank(use):
    """How near a player sees it: 0 the players and the table, 1 the score, 2 the hall, 3 everything else. The game loads them in this
    order, and where there is no room for all of them the last ones stay as they are."""
    folders = (("/characters/", "/table/", "/props/"), ("/flash.rpf/pong_",), ("/level/", "/ambients/"))
    return next((i for i, names in enumerate(folders) if any(n in f for n in names for f in use["files"] if "/portraits/" not in f)), 3)


def content_hash(width, height, data_format, data):
    """Of the first level, its rows one after the other. The same as GetContentHash in gl_hd_textures.cpp."""
    words = np.frombuffer(data + b"\0" * (-len(data) % 8), "<u8").copy()
    words ^= np.arange(1, len(words) + 1, dtype=np.uint64) * np.uint64(0x9E3779B97F4A7C15)
    words *= np.uint64(0xBF58476D1CE4E5B9)
    words ^= words >> np.uint64(32)
    words *= np.uint64(0x94D049BB133111EB)
    words ^= words >> np.uint64(29)
    total = int(np.add.reduce(words, dtype=np.uint64)) ^ (width << 40 | height << 20 | data_format)
    return total * 0xD6E8FEB86659FD93 % (1 << 64)


def find_textures(data):
    """[(name, the Texture, names of the shader variables that have it)] of a resource file.

    The converter walks from the first object to all others and needs the layouts of all classes for it. Here it is enough
    to look for the tables of functions, which the file still has at the start of each object."""
    words = np.frombuffer(data, ">u4", len(data) // 4).astype(np.int64)
    base = int(words[2])

    def at(address):
        return int(words[(address - base) // 4])

    def text(address):
        start = address - base
        return data[start:data.index(b"\0", start)].decode("latin-1").lower() if 0 < start < len(data) else ""

    objects = {base + 4 * int(i): set() for i in np.flatnonzero(np.isin(words, TEXTURES))}
    owner = {address: address for address in objects}
    owner.update((base + 4 * int(i), int(words[i + 4])) for i in np.flatnonzero(words == REFERENCE))
    for i in np.flatnonzero(words[5:] == TEXTURE_VARIABLE):
        target = owner.get(int(words[i]))
        if target in objects:
            objects[target].add(text(int(words[i + 4])))
    found = []
    for address, variables in objects.items():
        header = at(address + 0x10)
        if header:
            texture = Texture([at(header + 0x10 + 4 * i) for i in range(6)])
            found.append((text(at(address + 0x0C)), texture, variables))
    return found


def read_levels(data, texture):
    base = struct.unpack_from(">I", data, 8)[0]
    return texture.read(lambda address, size: data[address - base:address - base + size].ljust(size, b"\0"))


tasks = []          # for the processes of scan()


def scan_file(number):
    path, archive, entry = tasks[number]
    data, out = archive.read(entry), []
    for name, texture, variables in find_textures(data):
        first = Texture(texture.words)
        first.levels = 1
        levels = read_levels(data, first)
        content = b"".join(levels[key].tobytes() for key in sorted(levels))
        out.append((content_hash(texture.width, texture.height, texture.format, content), name, texture, variables))
    return path, out


def open_archives(game):
    """[(name in small letters, archive)]"""
    assets = game / "assets"
    return [(file.relative_to(game).as_posix().lower(), Archive.open(file)) for file in sorted(assets.rglob("*.rpf"))
            if file.relative_to(assets).parts[0].lower() != "audio"]


def scan(archives):
    """{content_hash: what is known about the texture}"""
    for archive_name, archive in archives:
        tasks.extend(t for t in archive.walk(archive_name + "/") if t[0].endswith(".xeck"))
    if not tasks:
        raise SystemExit("no archives of the game")
    uses = {}

    def add(results):
        for path, found in results:
            for key, name, t, variables in found:
                use = uses.setdefault(key, {"name": name, "files": [], "variables": set(), "source": path, "width": t.width,
                                            "height": t.height, "format": t.format, "dimension": t.dimension, "levels": t.levels})
                use["files"].append(path)
                use["variables"] |= variables
    if os.name == "nt":                                     # has no fork
        add(map(scan_file, range(len(tasks))))
    else:
        with multiprocessing.get_context("fork").Pool(maxtasksperchild=8) as pool:
            add(pool.imap(scan_file, range(len(tasks))))
    return uses


# ── Blocks ───────────────────────────────────────────────────────────────────────────────────────────────────────────


def _colors(blocks, has_four):
    ends = blocks[:, :4].copy().view("<u2").astype(np.int32)
    r, g, b = ends >> 11, ends >> 5 & 63, ends & 31
    a, d = np.moveaxis(np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], -1), 1, 0)
    four = ((ends[:, 0] > ends[:, 1]) | has_four)[:, None]
    palette = np.full((len(blocks), 4, 4), 255, np.uint8)
    palette[:, 0, :3], palette[:, 1, :3] = a, d
    palette[:, 2, :3] = np.where(four, (2 * a + d + 1) // 3, (a + d) // 2)
    palette[:, 3, :3] = np.where(four, (a + 2 * d + 1) // 3, 0)
    palette[:, 3, 3] = np.where(four[:, 0], 255, 0)
    index = blocks[:, 4:].copy().view("<u4") >> np.arange(0, 32, 2, dtype=np.uint32) & 3
    return palette[np.arange(len(blocks))[:, None], index]


def _alphas(blocks):
    ends = blocks[:, :2].astype(np.int32)
    a, d = ends[:, :1], ends[:, 1:]
    seven = (a * np.arange(6, 0, -1) + d * np.arange(1, 7) + 3) // 7
    five = np.concatenate([(a * np.arange(4, 0, -1) + d * np.arange(1, 5) + 2) // 5, a * 0, a * 0 + 255], 1)
    palette = np.concatenate([a, d, np.where(a > d, seven, five)], 1).astype(np.uint8)
    bits = np.concatenate([blocks[:, 2:], np.zeros((len(blocks), 2), np.uint8)], 1).copy().view("<u8")
    return palette[np.arange(len(blocks))[:, None], (bits >> np.arange(0, 48, 3, dtype=np.uint64) & np.uint64(7)).astype(np.int64)]


def decode(rows, data_format, width, height):
    """rows: rows x blocks x bytes. Returns height x width x 4, the parts in the order of OpenGL."""
    high, wide = rows.shape[:2]
    if data_format == RGBA8:
        return rows.reshape(high, wide, 4).copy()
    blocks = np.ascontiguousarray(rows).reshape(high * wide, -1)
    texels = _colors(blocks[:, -8:], data_format != BC1)
    if data_format == BC2:
        texels[..., 3] = np.stack([blocks[:, :8] & 15, blocks[:, :8] >> 4], -1).reshape(-1, 16) * 17
    elif data_format == BC3:
        texels[..., 3] = _alphas(blocks[:, :8])
    return texels.reshape(high, wide, 4, 4, 4).swapaxes(1, 2).reshape(high * 4, wide * 4, 4)[:height, :width]


WEIGHTS = {4: (0, 21, 43, 64), 16: (0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64)}     # of BC7


def fit(x, step_count, snap):
    """The line through the colours of each block: (error, first end, last end, step of each texel).
    x: blocks x 16 x parts. snap: makes an end what can be stored."""
    import torch
    steps = torch.tensor(WEIGHTS[step_count], dtype=torch.float32, device=x.device) / 64
    mean = x.mean(1, keepdim=True)
    d = x - mean
    spread = d.transpose(1, 2) @ d
    widest = spread.diagonal(dim1=1, dim2=2).argmax(1)
    axis = spread[torch.arange(len(x), device=x.device), widest][:, None]           # its direction, by powers
    for _ in range(8):
        axis = axis / axis.norm(dim=2, keepdim=True).clamp_min(1e-6)
        axis = axis @ spread
    axis = axis / axis.norm(dim=2, keepdim=True).clamp_min(1e-6)
    t = (d * axis).sum(2)
    low, high = (mean[:, 0] + end[:, None] * axis[:, 0] for end in (t.amin(1), t.amax(1)))
    best = None
    for _ in range(3):
        a, b = snap(low.clamp(0, 255)), snap(high.clamp(0, 255))
        palette = (a[:, None] * (1 - steps[:, None]) + b[:, None] * steps[:, None] + 0.5).floor()
        error, index = ((x[:, :, None] - palette[:, None]) ** 2).sum(3).min(2)
        now = [error.sum(1), a, b, index]
        better = now[0] < best[0] if best else None
        best = [torch.where(better.view(-1, *[1] * (n.dim() - 1)), n, o) for n, o in zip(now, best)] if best else now
        f = steps[index]                                    # the best ends for these steps
        aa, ab, bb = ((1 - f) ** 2).sum(1), ((1 - f) * f).sum(1), (f ** 2).sum(1)
        pa, pb = ((1 - f)[..., None] * x).sum(1), (f[..., None] * x).sum(1)
        determinant = (aa * bb - ab * ab)[:, None]
        fits = determinant.abs() > 1e-3
        safe = torch.where(fits, determinant, torch.ones_like(determinant))
        low = torch.where(fits, (bb[:, None] * pa - ab[:, None] * pb) / safe, low)
        high = torch.where(fits, (aa[:, None] * pb - ab[:, None] * pa) / safe, high)
    return best


def join(fields):
    """[(numbers, bits)] from the lowest bit up, as blocks of 16 bytes."""
    words = np.zeros((len(fields[0][0]), 2), np.uint64)
    place = 0
    for numbers, bits in fields:
        numbers = numbers.astype(np.uint64)
        words[:, place // 64] |= numbers << np.uint64(place % 64)
        if place % 64 + bits > 64:
            words[:, 1] |= numbers >> np.uint64(64 - place)
        place += bits
    assert place == 128
    return words


def fields_of(steps, bits):
    """The first one has a bit less, so its highest bit must be 0: see turned()."""
    return [(steps[:, i], bits - (i == 0)) for i in range(16)]


def turned(low, high, steps, count):
    turn = steps[:, 0] >= count // 2
    return (np.where(turn[:, None], high, low), np.where(turn[:, None], low, high),
            np.where(turn[:, None], count - 1 - steps, steps))


def encode(picture, device):
    """Blocks of BC7: mode 6 has one line through all four parts with 16 steps; mode 5, for hard edges of the alpha, one
    line for the colour and one for the alpha with 4 steps each."""
    import torch
    picture = np.pad(picture, ((0, -picture.shape[0] % 4), (0, -picture.shape[1] % 4), (0, 0)), "edge")
    h, w = picture.shape[:2]
    all_blocks = torch.from_numpy(picture.reshape(h // 4, 4, w // 4, 4, 4).swapaxes(1, 2).reshape(-1, 16, 4).copy())

    def numbers(result):
        return [r.cpu().numpy().astype(np.int64) for r in result[1:]]

    out = []
    for texels in all_blocks.split(1 << 17):
        x = texels.to(device).float()
        is_solid = (x[..., 3].amin(1) == 255)[:, None]

        def snap(end):                                      # 7 bits for each part and one more for all four together
            even, odd = (end / 2).round().clamp(0, 127) * 2, ((end - 1) / 2).round().clamp(0, 127) * 2 + 1
            use_odd = is_solid | (((odd - end) ** 2).sum(1, keepdim=True) < ((even - end) ** 2).sum(1, keepdim=True))
            return torch.where(use_odd, odd, even)

        def snap_color(end):                                # 7 bits, of which the highest comes again as the lowest
            seven = (end * 127 / 255).round()
            return seven * 2 + (seven / 64).floor()

        one = fit(x, 16, snap)
        low, high, steps = turned(*numbers(one), 16)
        ends = [(end[:, part] >> 1, 7) for part in range(4) for end in (low, high)]
        words = join([(np.full(len(low), 0x40), 7), *ends, (low[:, 0] & 1, 1), (high[:, 0] & 1, 1), *fields_of(steps, 4)])
        if not is_solid.all():
            color, alpha = fit(x[..., :3], 4, snap_color), fit(x[..., 3:], 4, torch.round)
            low, high, steps = turned(*numbers(color), 4)
            ends = [(end[:, part] >> 1, 7) for part in range(3) for end in (low, high)]
            low, high, alpha_steps = turned(*numbers(alpha), 4)
            two = join([(np.full(len(low), 0x20), 8), *ends, (low[:, 0], 8), (high[:, 0], 8), *fields_of(steps, 2),
                        *fields_of(alpha_steps, 2)])
            words = np.where((color[0] + alpha[0] < one[0]).cpu().numpy()[:, None], two, words)
        out.append(words.astype("<u8").tobytes())
    return b"".join(out)


# ── Larger pictures ──────────────────────────────────────────────────────────────────────────────────────────────────


def goes_on(picture):
    """(across, down): whether the picture goes on at the opposite edge, so that copies side by side have no seam."""
    out = []
    for axis in (1, 0):
        lines = np.moveaxis(picture.astype(np.float32), axis, 0)
        out.append(bool(np.abs(lines[0] - lines[-1]).mean() < 2 * np.abs(np.diff(lines, axis=0)).mean() + 1.5))
    return out


def pad(picture, count, wraps):
    picture = np.pad(picture, ((0, 0), (count, count), (0, 0)), "wrap" if wraps[0] else "symmetric")
    return np.pad(picture, ((count, count), (0, 0), (0, 0)), "wrap" if wraps[1] else "symmetric")


def resample(picture, factor, wraps):
    """Lanczos with three lobes."""
    border = 4
    place = (np.arange(factor) + 0.5) / factor - 0.5
    taps = np.floor(place)[:, None] + np.arange(-2, 4)
    weights = np.sinc(taps - place[:, None]) * np.sinc((taps - place[:, None]) / 3)
    weights /= weights.sum(1, keepdims=True)
    picture = pad(picture.astype(np.float32), border, wraps)
    for axis in (0, 1):
        lines = np.moveaxis(picture, axis, 0)
        count = len(lines) - 2 * border
        big = np.empty((count, factor, *lines.shape[1:]), np.float32)
        for i in range(factor):
            big[:, i] = sum(w * lines[border + int(t):border + int(t) + count] for w, t in zip(weights[i], taps[i]))
        picture = np.moveaxis(big.reshape(count * factor, *lines.shape[1:]), 0, axis)
    return picture


def shrink(picture, factor):
    h, w, parts = picture.shape
    if h < factor or w < factor:
        picture = np.repeat(np.repeat(picture, max(factor // h, 1), 0), max(factor // w, 1), 1)
        h, w = picture.shape[:2]
    return picture.reshape(h // factor, factor, w // factor, factor, parts).mean((1, 3))


class Model:
    """The network, four times larger. Works on squares, so that every size of texture needs the same memory."""
    FACTOR, SQUARE, BORDER = 4, 256, 16

    def __init__(self, folder, device):
        import torch
        from spandrel import ModelLoader
        path = folder / MODEL.rsplit("/", 1)[1]
        if not path.exists():
            print(f"getting {MODEL}", flush=True)
            with urllib.request.urlopen(MODEL) as answer:
                replace(path, answer.read())
        if hashlib.sha256(path.read_bytes()).hexdigest() != MODEL_DIGEST:
            raise SystemExit(f"{path} is not the file that this tool knows; delete it")
        warnings.filterwarnings("ignore")
        self.torch, self.device = torch, device
        self.net = ModelLoader(device="cpu").load_from_file(path).model.eval().to(device)
        if device != "cpu":
            self.net.half()

    def _square(self, squares):
        torch = self.torch
        with torch.inference_mode():
            x = torch.from_numpy(np.ascontiguousarray(squares)).permute(0, 3, 1, 2).to(self.device)
            x = x.half() if self.device != "cpu" else x
            return self.net(x).float().clamp(0, 1).permute(0, 2, 3, 1).cpu().numpy()

    def enlarge(self, picture, wraps):
        f, size, border = self.FACTOR, self.SQUARE, self.BORDER
        source = pad(picture.astype(np.float32) / 255, border, wraps)
        h, w = source.shape[:2]
        out = np.empty((h * f, w * f, 3), np.float32)
        for y in range(0, max(h - 2 * border, 1), size - 2 * border):
            for x in range(0, max(w - 2 * border, 1), size - 2 * border):
                y0, x0 = max(min(y, h - size), 0), max(min(x, w - size), 0)
                big = self._square(source[None, y0:y0 + size, x0:x0 + size])[0]
                top, left = border if y0 else 0, border if x0 else 0
                out[(y0 + top) * f:(y0 + size) * f, (x0 + left) * f:(x0 + size) * f] = big[top * f:, left * f:]
        return out[border * f:-border * f, border * f:-border * f] * 255


def keep_colors(big, picture, wraps):
    """Adds the slow part of what has changed. The model shifts colours a little; the noise of the compression that it took
    away must not come back, so nothing finer than about 4 texels is added."""
    factor = big.shape[0] // picture.shape[0]
    change = pad(picture.astype(np.float32) - shrink(big, factor), 8, wraps)
    for _ in range(3):
        for axis in (0, 1):
            change = (np.roll(change, 1, axis) + 2 * change + np.roll(change, -1, axis)) / 4
    return big + resample(change, factor, (False, False))[8 * factor:-8 * factor, 8 * factor:-8 * factor]


def enlarge(picture, method, factor, model):
    """picture: height x width x 4, 0 to 255. Returns the same, larger."""
    if method == "letters":                                 # white, the shape is in the alpha
        alpha = resample(picture[..., 3:], factor, (False, False))
        big = np.full((*alpha.shape[:2], 4), 255, np.float32)
        big[..., 3:] = (alpha - 127.5) * 2 + 127.5
    else:
        color, alpha = picture[..., :3], picture[..., 3:]
        wraps = goes_on(color)
        big = keep_colors(model.enlarge(color, wraps), color, wraps)
        if alpha.min() == alpha.max():
            big_alpha = np.full((*big.shape[:2], 1), alpha.min(), np.float32)
        else:
            big_alpha = resample(alpha, model.FACTOR, wraps)
            if ((alpha < 24) | (alpha > 231)).mean() > 0.7:     # the edge of something; soft ones get hairs from the model
                sharp = model.enlarge(np.repeat(alpha, 3, 2), wraps).mean(2, keepdims=True)
                rest = min(alpha.mean(), 255 - alpha.mean())
                if abs(sharp.mean() - alpha.mean()) < 0.035 * rest:
                    big_alpha = sharp
                else:                                       # it makes single hairs thinner, those in the colour too
                    big = resample(color, model.FACTOR, wraps)
        big = np.concatenate([big, big_alpha], 2)
        if factor < model.FACTOR:
            big = shrink(big, model.FACTOR // factor)
    return big.clip(0, 255)


# ── The pack ─────────────────────────────────────────────────────────────────────────────────────────────────────────


class Pack:
    def __init__(self, folder):
        self.folder = folder
        folder.mkdir(parents=True, exist_ok=True)
        done = folder / "done.json"
        if (folder / "done.new").exists() and not (folder / "textures.new").exists():
            os.replace(folder / "done.new", done)               # it was stopped in the middle of arrange
        self.done = json.loads(done.read_text()) if done.exists() else {}
        self.out = open(folder / "textures.bin", "r+b" if (folder / "textures.bin").exists() else "w+b")
        self.out.truncate(max((d["offset"] + d["size"] for d in self.done.values()), default=0))
        self.out.seek(0, os.SEEK_END)

    def add(self, key, use, plan, data, levels):
        self.done[f"{key:016x}"] = {"recipe": list(plan), "offset": self.out.tell(), "size": len(data), "levels": levels, "name": use["name"],
                                    "width": use["width"], "height": use["height"], "format": use["format"]}
        self.out.write(data)

    def arrange(self, uses):
        """What the game loads together lies together."""
        known = [(rank(uses[int(key, 16)]), uses[int(key, 16)]["source"], d["offset"], d) for key, d in self.done.items() if int(key, 16) in uses]
        known.sort(key=lambda k: k[:3])
        for number, _, _, d in known:
            d["rank"] = number
        order = [k[3] for k in known] + [d for key, d in self.done.items() if int(key, 16) not in uses]
        places = list(itertools.accumulate((d["size"] for d in order), initial=0))
        if [d["offset"] for d in order] != places[:-1]:
            print("putting the textures in order", flush=True)
            with open(self.folder / "textures.new", "wb") as new:
                for d in order:
                    self.out.seek(d["offset"])
                    new.write(self.out.read(d["size"]))
                new.flush()
                os.fsync(new.fileno())
            for d, place in zip(order, places):
                d["offset"] = place
            replace(self.folder / "done.new", json.dumps(self.done).encode())
            self.out.close()
            os.replace(self.folder / "textures.new", self.folder / "textures.bin")
            os.replace(self.folder / "done.new", self.folder / "done.json")
            self.out = open(self.folder / "textures.bin", "r+b")
            self.out.seek(0, os.SEEK_END)
        self.save()

    def save(self):
        self.out.flush()
        os.fsync(self.out.fileno())
        table = b"".join(struct.pack("<Q2H4BQ2I", int(key, 16), d["width"], d["height"], d["format"], d["recipe"][1].bit_length() - 1,
                                     d["levels"], LETTERS if d["recipe"][0] == "letters" else COLOR, d["offset"], d["size"], d.get("rank", 3))
                         for key, d in sorted(self.done.items()))
        replace(self.folder / "done.json", json.dumps(self.done).encode())
        replace(self.folder / "index.bin", struct.pack("<4s3I", b"TTHD", VERSION, len(self.done), 0) + table)


def make(key, use, plan, data, model, device, view):
    """The levels of a texture as blocks, and their number: the new ones, then those that the original has."""
    texture = next(t for name, t, _ in find_textures(data) if name == use["name"] and (t.width, t.height, t.format) ==
                   (use["width"], use["height"], use["format"]))
    levels = read_levels(data, texture)
    first = decode(levels[0, 0], texture.format, texture.width, texture.height)
    big = enlarge(first, *plan, model)
    if view is not None:
        from PIL import Image
        view.mkdir(parents=True, exist_ok=True)
        name = f"{re.split(r'[/]', use['name'])[-1]}_{key:016x}"
        Image.fromarray(first).save(view / f"{name}_old.png")
        Image.fromarray((big + 0.5).astype(np.uint8)).save(view / f"{name}_new.png")
    out, factor = [], plan[1]
    while factor > 1:
        out.append(encode((big + 0.5).astype(np.uint8), device))
        big, factor = shrink(big, 2), factor // 2
    for level in range(texture.levels):
        picture = decode(levels[level, 0], texture.format, max(texture.width >> level, 1), max(texture.height >> level, 1))
        if plan[0] == "letters":
            picture[..., :3] = 255
        out.append(encode(picture, device))
    return b"".join(out), len(out)


def main(arguments=None, archives=None):
    """archives: as from open_archives, instead of --game"""
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("wanted", nargs="*")
    parser.add_argument("--game", type=Path, default=Path("gamefiles"))
    parser.add_argument("--output", type=Path, default=Path("converted/assets/hd"))
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--view", type=Path)
    parser.add_argument("--device")
    options = parser.parse_args(arguments)
    started = time.time()
    uses = scan(archives or open_archives(options.game))
    source = {path: (archive, entry) for path, archive, entry in tasks}
    wanted = [w.lower().split("/") for w in options.wanted]
    chosen = {key: use for key, use in uses.items()
              if not wanted or any(all(part in path for part in w) for w in wanted for path in use["files"])}
    plans = {key: plan for key, use in chosen.items() if (plan := recipe(use))}
    counts, texels = Counter(), Counter()
    for key, (method, factor) in plans.items():
        use = uses[key]
        counts[method, factor] += 1
        texels[method, factor] += use["width"] * use["height"]
    print(f"{len(chosen)} textures, {len(plans)} of them get larger ({time.time() - started:.0f} s to look at the files)")
    for kind, count in counts.most_common():
        print(f"  {kind[0]} {kind[1]}x: {count}, {texels[kind] / 1e6:.0f} million texels, about {texels[kind] * kind[1] ** 2 * 4 / 3e6:.0f} MB")
    if options.list:
        return
    pack = Pack(options.output)
    todo = sorted((k for k, plan in plans.items() if pack.done.get(f"{k:016x}", {}).get("recipe") != list(plan)),
                  key=lambda k: uses[k]["source"])
    print(f"{len(plans) - len(todo)} are there already", flush=True)
    if not todo:
        pack.arrange(uses)
        return
    import torch
    device = options.device or ("cuda" if torch.cuda.is_available() else "mps" if torch.backends.mps.is_available() else "cpu")
    model = Model(options.output, device)
    cost = {k: uses[k]["width"] * uses[k]["height"] * (1 if plans[k][0] == "model" else 0.05) + 20000 for k in todo}
    whole, finished, started, saved, last = sum(cost.values()), 0, time.time(), time.time(), (None, None)
    try:
        for number, key in enumerate(todo, 1):
            use = uses[key]
            if last[0] != use["source"]:
                archive, entry = source[use["source"]]
                last = use["source"], archive.read(entry)
            pack.add(key, use, plans[key], *make(key, use, plans[key], last[1], model, device, options.view))
            finished += cost[key]
            if time.time() - saved > 20 or number == len(todo):
                pack.save()
                saved = time.time()
                left = (saved - started) * (whole / finished - 1)
                print(f"{number} of {len(todo)}, {pack.out.tell() >> 20} MB, {left / 60:.0f} minutes left", flush=True)
    except KeyboardInterrupt:
        pack.save()
        print("stopped; the same command goes on from here")
        sys.exit(1)
    pack.arrange(uses)
    print(f"done in {(time.time() - started) / 60:.1f} minutes")


if __name__ == "__main__":
    main()
