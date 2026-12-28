"""Makes the textures on rooms, characters and puzzle screens four times as large.

    python upscale_models.py <realesr-general-x4v3.pth> <folder of textures> <output folder>

Works like upscale.py: an AI model draws finer edges, then every group of 4x4 pixels is
corrected until its average is the original pixel again, so nothing drifts. Rough surfaces
such as concrete also get grain in the finest detail, as strong as the texture's own and
nothing on average. Lettering, edges and smooth areas get none.

Copy the .pack files to the Textures folder next to VLRStoryMode.dll. The originals come from
the game: with a folder named save-originals next to the plugin, all textures you come across
are saved to it. Move those of characters to a subfolder named "characters", and their eyes
and eyelashes to one named "eyes": characters get no grain, and the plugin rounds off and
lights every part it knows to be theirs.

Needs numpy, pillow, onnx, onnxruntime and etcpak. A large set takes hours without a
graphics card. Pictures made earlier are kept, so the script can be run again.
"""
import pathlib
import struct
import sys

import etcpak
import numpy as np
from PIL import Image

import upscale

SCALE, BORDER, TILE = 4, 16, 256
PACK_SIZE = 24 << 20
GRAIN = 1.3  # How strong the added grain is next to the texture's own.
KINDS = {"characters": 1, "eyes": 2, "round": 3}


def repeats(a, axis):
    """Whether the texture carries on at the opposite edge, as walls and floors do."""
    a = np.moveaxis(a, axis, 0)
    steps = np.abs(np.diff(a, axis=0)).mean((1, 2))
    return np.abs(a[0] - a[-1]).mean() <= max(np.percentile(steps, 90) * 1.5, 1)


def pad(a, border, wrap):
    for axis in (0, 1):
        width = [(0, 0)] * 3
        width[axis] = (border, border)
        a = np.pad(a, width, "wrap" if wrap[axis] else "reflect" if a.shape[axis] > border else "edge")
    return a


def shrink(a):
    h, w = a.shape[:2]
    return a.reshape(h // SCALE, SCALE, w // SCALE, SCALE, -1).mean((1, 3))


def enlarge(a, border, wrap):
    a = pad(a, border, wrap)
    size = (a.shape[1] * SCALE, a.shape[0] * SCALE)
    big = np.stack([np.asarray(Image.fromarray(a[..., c]).resize(size, Image.Resampling.BICUBIC)) for c in range(a.shape[2])], -1)
    return big[border * SCALE:-border * SCALE, border * SCALE:-border * SCALE]


def spread(a):
    return a.repeat(SCALE, 0).repeat(SCALE, 1)


def redraw(session, a, wrap):
    h, w = a.shape[:2]
    padded, b = pad(a, BORDER, wrap), BORDER * SCALE
    out = np.empty((h * SCALE, w * SCALE, 3), np.float32)
    for y in range(0, h, TILE):
        for x in range(0, w, TILE):
            th, tw = min(TILE, h - y), min(TILE, w - x)
            tile = padded[y:y + th + 2 * BORDER, x:x + tw + 2 * BORDER]
            big = session.run(None, {"x": tile.transpose(2, 0, 1)[None] / 255})[0][0].transpose(1, 2, 0) * 255
            out[y * SCALE:(y + th) * SCALE, x * SCALE:(x + tw) * SCALE] = big[b:b + th * SCALE, b:b + tw * SCALE]
    return out


def settle(big, original, low, high):
    """Shifts groups until they average to the original, within limits that prevent halos."""
    low, high = spread(low), spread(high)
    for _ in range(40):
        big = np.clip(big, low, high)
        off = original - shrink(big)
        if np.abs(off).max() < 0.02:
            break
        big = big + spread(off)
    return np.clip(big, low, high)


def match(big, original, wrap):
    around = pad(original, 1, wrap)
    h, w = original.shape[:2]
    around = np.stack([around[y:y + h, x:x + w] for y in range(3) for x in range(3)])
    for _ in range(3):
        big = big + enlarge(original - shrink(big), 4, wrap)
    return settle(big, original, around.min(0), around.max(0))


def blur(a, radius, mode):
    size = 2 * radius + 1
    p = np.pad(a.astype(np.float64), radius, mode)
    p = np.pad(p.cumsum(0).cumsum(1), ((1, 0), (1, 0)))
    return ((p[size:, size:] - p[:-size, size:] - p[size:, :-size] + p[:-size, :-size]) / size ** 2).astype(np.float32)


def grain(original, wrap, seed):
    mode = "wrap" if all(wrap) else "edge"
    light = original @ np.array([0.3, 0.59, 0.11], np.float32)
    rough = blur(np.abs(light - blur(light, 1, mode)), 2, mode)
    # The calmest spot nearby decides, so edges and lettering don't count as rough.
    rough = np.minimum.reduce([np.roll(rough, (y, x), (0, 1)) for y in (-3, 0, 3) for x in (-3, 0, 3)])
    rough = np.minimum(blur(rough, 2, mode) * GRAIN, 9)
    random, (h, w) = np.random.default_rng(seed), light.shape
    fine = random.standard_normal((h * 4, w * 4)).astype(np.float32)
    fine = (fine + np.roll(fine, 1, 0) + np.roll(fine, 1, 1) + np.roll(fine, (1, 1), (0, 1))) / 2
    noise = 0.6 * fine + 0.8 * random.standard_normal((h * 2, w * 2)).astype(np.float32).repeat(2, 0).repeat(2, 1)
    noise = noise[..., None]
    return (noise - spread(shrink(noise))) * spread(rough[..., None])


def whole(big):
    """Rounds to whole numbers, passing what is lost on within each group so its average stays."""
    h, w = big.shape[:2]
    groups = big.reshape(h // SCALE, SCALE, w // SCALE, SCALE, -1).swapaxes(1, 2).reshape(h // SCALE, w // SCALE, SCALE ** 2, -1)
    total = np.rint(groups.cumsum(2))
    groups = np.clip(np.diff(total, axis=2, prepend=0), 0, 255)
    return groups.reshape(h // SCALE, w // SCALE, SCALE, SCALE, -1).swapaxes(1, 2).reshape(h, w, -1).astype(np.uint8)


def upscale_texture(session, pixels, seed, with_grain):
    original, alpha = pixels[..., :3].astype(np.float32), pixels[..., 3:].astype(np.float32)
    wrap = repeats(original, 0), repeats(original, 1)
    drawn, plain = redraw(session, original, wrap), np.clip(enlarge(original, BORDER, wrap), 0, 255)
    big, share = match(drawn, original, wrap), 1.0
    while (stray := upscale.distance(big, plain)) > upscale.MAX_STRAY and share > 0.1:
        share *= 0.95 * upscale.MAX_STRAY / stray
        big = match(plain + (drawn - plain) * share, original, wrap)
    if with_grain:
        big = settle(big + grain(original, wrap, seed), original, np.zeros_like(original), np.full_like(original, 255))
    alpha = match(enlarge(alpha, BORDER, wrap), alpha, wrap)
    return whole(np.concatenate([big, alpha], -1))


def blocks(picture):
    """The picture and all its smaller sizes in BC7."""
    out, levels, a = [], 0, picture.astype(np.float32)
    while True:
        h, w = a.shape[:2]
        filled = np.pad(np.rint(a).astype(np.uint8), ((0, -h % 4), (0, -w % 4), (0, 0)), "edge")
        out.append(etcpak.compress_bc7(np.ascontiguousarray(filled).tobytes(), filled.shape[1], filled.shape[0]))
        levels += 1
        if h == w == 1 or (h > 1 and h % 2) or (w > 1 and w % 2):
            return b"".join(out), levels
        if h > 1:
            a = (a[::2] + a[1::2]) / 2
        if w > 1:
            a = (a[:, ::2] + a[:, 1::2]) / 2


def write_packs(target, made):
    groups, size = [], PACK_SIZE
    for value, path in made:
        data = path.read_bytes()
        if size + len(data) > PACK_SIZE:
            groups.append([])
            size = 0
        groups[-1].append((value, data))
        size += len(data)
    for old in target.glob("models-*.pack"):
        old.unlink()
    for number, group in enumerate(groups, 1):
        position, table = 8 + 24 * len(group), b""
        for value, data in group:
            w, h, levels, kind = struct.unpack_from("<4H", data)
            table += struct.pack("<QII4H", value, position, len(data) - 8, w, h, levels, kind)
            position += len(data) - 8
        (target / f"models-{number:03}.pack").write_bytes(
            b"VLRB" + struct.pack("<I", len(group)) + table + b"".join(data[8:] for _, data in group))


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    session = upscale.build_model(upscale.read_weights(sys.argv[1]))
    source, target = pathlib.Path(sys.argv[2]), pathlib.Path(sys.argv[3])
    target.mkdir(parents=True, exist_ok=True)
    made = []
    for path in sorted(p for p in source.rglob("*") if p.suffix.lower() in (".dds", ".bmp", ".png")):
        picture = Image.open(path)
        if picture.width == 960 or picture.width * picture.height < 256:
            continue  # Backgrounds are for upscale.py.
        value, kind = upscale.checksum(picture), KINDS.get(path.parent.name, 0)
        result = target / f"{value:016x}.blocks"
        if not result.exists():
            big = upscale_texture(session, np.array(picture.convert("RGBA")), value & 0xFFFFFFFF, not kind)
            data, levels = blocks(big)
            result.write_bytes(struct.pack("<4H", big.shape[1], big.shape[0], levels, kind) + data)
            print(path.name, flush=True)
        made.append((value, result))
    write_packs(target, made)


if __name__ == "__main__":
    main()
