"""hd_movies.py: makes the movies of the menus larger, 1280x720 to 2560x1440, for the setting "HD videos" of the hosts with FFmpeg.

    python3 -m tools.assets.hd_movies   all movies for wide screens, the main menu first: 23, about 400 MB
    ... TEXT...         only movies with one of the texts in their name
    ... --game FOLDER   the files of the game; default: gamefiles
    ... --output FOLDER where the new movies go; default: converted/assets/hd/movies, where the program looks for them
    ... --list          only what there is and what is done already
    ... --check         also measures each new movie against the original, see the function `check`
    ... --device NAME   mps, cuda or cpu; default: the fastest there is
    ... --lossless      NAME.mkv without any further loss (FFV1), for work on the pictures; the program does not play it

It can be stopped at any time: a movie that is finished stays, half a movie is never left behind. A movie is made again only if
it or VERSION has changed.
The new movies are made of the pictures of the game and belong to the owner of the game: keep them for yourself, do not share them.

Needs ffmpeg and ffprobe with the encoder mpeg4 (or ffv1), which are in every usual build, and Python 3.11 with numpy, torch and
spandrel. The model is realesr-animevideov3 of Real-ESRGAN (BSD, 3 clauses), 2.5 MB, which the tool gets from its author's page
the first time and checks. Nothing is ever sent: all work is done on this computer.

It writes OUTPUT/NAME.mp4, MPEG-4 part 2, with the number of pictures and the rate of the original. That is the only format that
the program on the console can read. The planes stay YCbCr 4:2:0 with 16 to 235: the game's own shader turns them into colours.
There is no sound in them; that of the logos and of the attract movie stays in the original file.

What is done with each picture:
1. The noise of the compression goes: up to three pictures before and after are moved to where this one has the same thing, and
   those parts of them that fit are averaged in. Never over a cut.
2. The model makes it four times larger, which is then halved.
3. What the model has changed too much comes back from the picture before the model: all slow changes of colour, and the fine
   details that it takes for noise. So nothing gets another colour, and small letters stay.
The logos are only resampled: they are clean, and no edge of them may move.
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
import urllib.request
import warnings
from collections import deque
from fractions import Fraction
from pathlib import Path

import numpy as np

VERSION = 1
MODEL = "https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesr-animevideov3.pth"
MODEL_DIGEST = "b8a8376811077954d82ca3fcf476f1ac3da3e8a68a4f4d71363008000a18b75d"
FACTOR = 2
NEIGHBOURS = 3          # pictures before and after
PLAIN = "logos"         # only resampled
# A key picture every 30, and none refers over it: there the program goes on if it had to leave pictures out.
MPEG4 = "-c:v mpeg4 -q:v 2 -mbd rd -trellis 2 -bf 2 -g 30 -flags +cgop -sc_threshold 1000000000".split()
FFV1 = "-c:v ffv1 -level 3 -slices 16 -g 1".split()
DETAIL, DETAIL_LIMIT = 0.7, 4.0     # how much of the fine difference comes back; the edges that the model made sharper differ by more

# ── Files ────────────────────────────────────────────────────────────────────────────────────────────────────────────


def probe(path, count=False):
    """width, height, pictures each second as text, number of pictures (only with count)"""
    text = subprocess.run(["ffprobe", "-v", "error", *(["-count_frames"] if count else []), "-select_streams", "v", "-of", "json",
                           "-show_entries", "stream=width,height,avg_frame_rate,pix_fmt,nb_read_frames", path],
                          check=True, capture_output=True, text=True).stdout
    found = json.loads(text)["streams"][0]
    if found["pix_fmt"] != "yuv420p":
        raise RuntimeError(f"the planes are {found['pix_fmt']}, this tool knows only yuv420p")
    return found["width"], found["height"], found["avg_frame_rate"], int(found.get("nb_read_frames", 0))


def pictures(path, width, height):
    """The three planes of each picture."""
    size, half = width * height, (height // 2, width // 2)
    with subprocess.Popen(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-map", "0:v", "-fps_mode", "passthrough", "-f", "rawvideo",
                           "-pix_fmt", "yuv420p", "-"], stdout=subprocess.PIPE) as reader:
        while len(data := reader.stdout.read(size * 3 // 2)) == size * 3 // 2:
            data = np.frombuffer(data, np.uint8)
            yield data[:size].reshape(height, width), data[size:size * 5 // 4].reshape(half), data[size * 5 // 4:].reshape(half)
    if reader.returncode or data:
        raise RuntimeError(f"ffmpeg could not read all of {path}")


# ── Pictures: tensors with 1 x 1 x height x width, 0 to 255 ──────────────────────────────────────────────────────────


def filtered(x, weights, axis):
    import torch.nn.functional as F
    border = weights.shape[-1] // 2
    edges = (0, 0, border, border) if axis == 2 else (border, border, 0, 0)
    return F.conv2d(F.pad(x, edges, mode="replicate"), weights[:, None, :, None] if axis == 2 else weights[:, None, None])


def blur(x, radius):
    import torch
    place = torch.arange(-3 * radius, 3 * radius + 1, device=x.device).float()
    weights = torch.exp(-place ** 2 / (2 * radius * radius))
    weights = (weights / weights.sum())[None]
    return filtered(filtered(x, weights, 3), weights, 2)


def resample(x, factor=FACTOR):
    """Lanczos with three lobes."""
    import torch
    place = (np.arange(factor)[:, None] + 0.5) / factor - 0.5
    distance = np.arange(-3, 4) - place
    weights = np.sinc(distance) * np.sinc(distance / 3) * (abs(distance) < 3)
    weights = torch.tensor(weights / weights.sum(1, keepdims=True), dtype=torch.float32, device=x.device)
    h, w = x.shape[2:]
    x = filtered(x, weights, 3).permute(0, 2, 3, 1).reshape(1, 1, h, w * factor)
    return filtered(x, weights, 2).permute(0, 2, 1, 3).reshape(1, 1, h * factor, w * factor)


def shrink(x, factor=2):
    import torch.nn.functional as F
    return F.avg_pool2d(x, factor)


def moved(x, flow):
    import torch
    import torch.nn.functional as F
    h, w = x.shape[2:]
    down, across = torch.meshgrid(torch.arange(h, device=x.device), torch.arange(w, device=x.device), indexing="ij")
    grid = torch.stack([(across + flow[:, 0] + 0.5) * 2 / w - 1, (down + flow[:, 1] + 0.5) * 2 / h - 1], -1)
    return F.grid_sample(x, grid, mode="bicubic", padding_mode="border", align_corners=False)


def find_flow(a, b):
    """Where each texel of a is in b, after Lucas and Kanade: from the smallest of six sizes to the largest."""
    import torch
    import torch.nn.functional as F
    sizes = [(a, b)]
    for _ in range(5):
        sizes.append(tuple(shrink(x) for x in sizes[-1]))
    flow = torch.zeros(1, 2, *sizes[-1][0].shape[2:], device=a.device)
    for a, b in reversed(sizes):
        if flow.shape[2:] != a.shape[2:]:
            flow = F.interpolate(flow, size=a.shape[2:], mode="bilinear", align_corners=False) * 2
        for _ in range(4):
            now = moved(b, flow)
            middle = F.pad((now + a) / 2, (1, 1, 1, 1), mode="replicate")
            dx, dy = (middle[..., 1:-1, 2:] - middle[..., 1:-1, :-2]) / 2, (middle[..., 2:, 1:-1] - middle[..., :-2, 1:-1]) / 2
            xx, xy, yy, xt, yt = (blur(p, 3) for p in (dx * dx, dx * dy, dy * dy, dx * (a - now), dy * (a - now)))
            xx, yy = xx + 0.3, yy + 0.3                     # what has no structure does not move
            determinant = xx * yy - xy * xy
            step = torch.cat([yy * xt - xy * yt, xx * yt - xy * xt], 1) / determinant
            flow = flow + step.clamp(-1.5, 1.5)
        flow = torch.cat([blur(part, 2) for part in flow.split(1, 1)], 1)
    return flow


def is_cut(a, b):
    a, b = shrink(a, 8), shrink(b, 8)
    change, light = float((a - b).abs().mean()), max(float(a.mean()), float(b.mean())) - 16
    return change > 5 and change > 0.3 * light


def clean(planes, others):
    """The planes with what fits of the other pictures averaged in."""
    import torch
    y, u, v = planes
    sums, weight, weight_color = [y.clone(), u.clone(), v.clone()], torch.ones_like(y), torch.ones_like(u)
    for other_y, other_u, other_v in others:
        flow = find_flow(y, other_y)
        there = moved(other_y, flow)
        still_error, error = blur((other_y - y).abs(), 3), blur((there - y).abs(), 3)
        is_still = still_error < error + 0.4                # most of the menu; so it is not made softer by moving
        there, error, flow = torch.where(is_still, other_y, there), torch.where(is_still, still_error, error), flow * ~is_still
        fits = torch.exp(-(error / 1.2) ** 2 - ((there - y) / 6) ** 2)
        there_u, there_v = (moved(p, shrink(flow) / 2) for p in (other_u, other_v))
        fits_color = shrink(fits) * torch.exp(-((there_u - u).abs() + (there_v - v).abs()) / 4)
        for i, (part, w) in enumerate(((there, fits), (there_u, fits_color), (there_v, fits_color))):
            sums[i] += w * part
        weight, weight_color = weight + fits, weight_color + fits_color
    return sums[0] / weight, sums[1] / weight_color, sums[2] / weight_color


class Model:
    """The network, four times larger. It works on red, green and blue; which matrix is used matters little, as its colours are
    put right afterwards."""

    def __init__(self, folder, device):
        from spandrel import ModelLoader
        path = folder / MODEL.rsplit("/", 1)[1]
        if not path.exists():
            print(f"getting {MODEL}", flush=True)
            with urllib.request.urlopen(MODEL) as answer:
                new = path.with_suffix(".new")
                new.write_bytes(answer.read())
                new.replace(path)
        if hashlib.sha256(path.read_bytes()).hexdigest() != MODEL_DIGEST:
            raise SystemExit(f"{path} is not the file that this tool knows; delete it")
        warnings.filterwarnings("ignore")
        self.net = ModelLoader(device="cpu").load_from_file(path).model.eval().to(device)
        self.is_half = device != "cpu"
        if self.is_half:
            self.net.half()

    def enlarge(self, planes):
        """The planes, twice as large, and the colour planes still as large as the light."""
        import torch
        y, u, v = (planes[0] - 16) * 1.164383, resample(planes[1]) - 128, resample(planes[2]) - 128
        x = (torch.cat([y + 1.596027 * v, y - 0.391762 * u - 0.812968 * v, y + 2.017232 * u], 1) / 255).clamp(0, 1)
        r, g, b = shrink(self.net(x.half() if self.is_half else x).float() * 255).split(1, 1)
        return (16 + 0.256788 * r + 0.504129 * g + 0.097906 * b, shrink(128 - 0.148223 * r - 0.290993 * g + 0.439216 * b),
                shrink(128 + 0.439216 * r - 0.367788 * g - 0.071427 * b))


def enlarge(planes, model):
    out = []
    for big, small in zip(model.enlarge(planes), planes):
        change = small - shrink(big)
        slow = blur(change, 2)
        fine = DETAIL * DETAIL_LIMIT * ((change - slow) / DETAIL_LIMIT).tanh()
        out.append(big + resample(slow + fine))
    return out


# ── Movies ───────────────────────────────────────────────────────────────────────────────────────────────────────────


def larger(source, width, height, model, device):
    """The planes of each new picture as bytes."""
    import torch
    around, ahead, cuts = deque(), NEIGHBOURS + 1, 0        # (number of the scene, planes); the current one is around[here]
    reader, here, is_end = pictures(source, width, height), 0, False
    with torch.inference_mode():
        while True:
            while not is_end and len(around) - here < ahead:
                planes = next(reader, None)
                if planes is None:
                    is_end = True
                    break
                planes = [torch.from_numpy(p.copy()).to(device).float()[None, None] for p in planes]
                cuts += bool(around) and is_cut(around[-1][1][0], planes[0])
                around.append((cuts, planes))
            if here == len(around):
                return
            scene, planes = around[here]
            if model is None:
                new = [resample(p) for p in planes]
            else:
                new = enlarge(clean(planes, [p for i, (s, p) in enumerate(around) if s == scene and i != here]), model)
            yield b"".join((p + 0.5).clamp(16, most).byte().cpu().numpy().tobytes() for p, most in zip(new, (235, 240, 240)))
            here += 1
            if here > NEIGHBOURS:
                around.popleft()
                here -= 1


def make(source, target, model, device):
    width, height, rate, _ = probe(source)
    new = target.with_suffix(".new" + target.suffix)
    writer = subprocess.Popen(["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s",
                               f"{width * FACTOR}x{height * FACTOR}", "-r", rate, "-i", "-", *(FFV1 if target.suffix == ".mkv" else MPEG4),
                               "-color_range", "tv", "-metadata", f"comment=hd_version={VERSION}", new], stdin=subprocess.PIPE)
    count = 0
    try:
        try:
            for data in larger(source, width, height, model, device):
                writer.stdin.write(data)
                count += 1
        finally:
            writer.communicate()
        if writer.returncode:
            raise RuntimeError("ffmpeg could not write it")
        expected, made = (width * FACTOR, height * FACTOR, rate, probe(source, True)[3]), probe(new, True)
        is_same_rate = abs(Fraction(made[2]) / Fraction(rate) - 1) < 1e-5   # ffprobe says 60 for the 5000000/83333 of the attract movie
        if not is_same_rate or made[:2] + made[3:] != expected[:2] + expected[3:]:
            raise RuntimeError(f"size, rate and pictures are {made} and not {expected}")
        os.replace(new, target)
    finally:
        new.unlink(missing_ok=True)
    return count


def is_done(source, target):
    if not target.exists() or target.stat().st_mtime < source.stat().st_mtime:
        return False
    text = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format_tags", target], capture_output=True, text=True).stdout
    return bool(re.search(rf"hd_version={VERSION}\s", text, re.I))


def check(source, target):
    """Made small again, a new picture must have the light and the colours of the original: the largest difference of the
    averages of a whole picture, and that of areas of 80 x 80 texels. Then the change from the last picture to the first one."""
    width, height, _, _ = probe(source)
    whole, areas, ends, step = 0.0, 0.0, [], [0.0, 0.0]
    for old, new in zip(pictures(source, width, height), pictures(target, width * FACTOR, height * FACTOR), strict=True):
        for plane, (a, b) in enumerate(zip(old, new)):
            side = 80 if plane == 0 else 40
            a = a.reshape(a.shape[0] // side, side, -1, side).mean((1, 3))
            b = b.reshape(b.shape[0] // side // FACTOR, side * FACTOR, -1, side * FACTOR).mean((1, 3))
            whole, areas = max(whole, abs(a.mean() - b.mean())), max(areas, abs(a - b).max())
        ends = [ends[0] if ends else (old[0], new[0]), (old[0], new[0])]
    step = [np.abs(ends[0][i].astype(np.int16) - ends[1][i]).mean() for i in (0, 1)]
    return f"average off by {whole:.2f}, areas by {areas:.2f} of 255; last to first picture {step[0]:.2f}, new {step[1]:.2f}"


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("wanted", nargs="*")
    parser.add_argument("--game", type=Path, default=Path("gamefiles"))
    parser.add_argument("--output", type=Path, default=Path("converted/assets/hd/movies"))
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--device")
    parser.add_argument("--lossless", action="store_true")
    options = parser.parse_args(arguments)
    order = ("mainmenu", "movie_", "attract", "logos")
    sources = sorted((p for p in (options.game / "movies").iterdir() if p.name.lower().endswith("_w.bik")
                      and (not options.wanted or any(w.lower() in p.name.lower() for w in options.wanted))),
                     key=lambda p: (next((i for i, name in enumerate(order) if p.name.lower().startswith(name)), 9), p.name))
    if not sources:
        raise SystemExit(f"no movies in {options.game / 'movies'}")
    targets = {source: options.output / f"{source.stem}.{'mkv' if options.lossless else 'mp4'}" for source in sources}
    if options.list:
        for source, target in targets.items():
            width, height, rate, count = probe(source, True)
            print(f"{source.name}: {width}x{height}, {rate} each second, {count} pictures, {'done' if is_done(source, target) else 'to do'}")
        return
    options.output.mkdir(parents=True, exist_ok=True)
    import torch
    device = options.device or ("cuda" if torch.cuda.is_available() else "mps" if torch.backends.mps.is_available() else "cpu")
    model, failed = None, 0
    for source, target in targets.items():
        try:
            if not is_done(source, target):
                started = time.time()
                if source.name.lower().startswith(PLAIN):
                    count = make(source, target, None, device)
                else:
                    model = model or Model(options.output, device)
                    count = make(source, target, model, device)
                print(f"{source.name}: {count} pictures, {target.stat().st_size / 1e6:.0f} MB, {time.time() - started:.0f} s", flush=True)
            if options.check:
                print(f"{source.name}: {check(source, target)}", flush=True)
        except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError) as error:
            failed += 1
            print(f"{source.name}: NOT made: {error}", flush=True)
        except KeyboardInterrupt:
            print("stopped; the same command goes on from here")
            sys.exit(1)
    done = [target for target in targets.values() if target.exists()]
    print(f"{len(done)} of {len(targets)} movies, {sum(t.stat().st_size for t in done) / 1e6:.0f} MB, are in {options.output.resolve()}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
