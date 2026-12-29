"""Makes the textures on rooms, characters and puzzle screens four times as large.

    python upscale_models.py <realesr-general-x4v3.pth> <folder of textures> <output folder>

An AI model draws finer edges, then the result is corrected so that groups of 4x4 pixels
average to the original pixel again and nothing drifts. Rough surfaces such as concrete also
get grain in the finest detail, as strong as the texture's own and nothing on average.
Lettering, edges and smooth areas get none.

Copy the .pack files to the Textures folder next to VLRStoryMode.dll. The originals come from
the game: with a folder named save-originals next to the plugin, all textures you come across
are saved to it. Move those of characters to a subfolder named "characters", and their eyes
and eyelashes to one named "eyes": characters get no grain, and the plugin rounds off and
lights every part it knows to be theirs. Textures in one named "round" are rounded off too, and
those in one named "printed" (doors with arrows, signs, screens) get crisp edges. Only
those in one named "rough" (walls, floors, ceilings) get grain, here and in the plugin.

Needs numpy, pillow, onnx, onnxruntime and etcpak. A large set takes hours without a
graphics card. Pictures made earlier are kept, so the script can be run again.
"""
import pathlib
import struct
import sys

import numpy as np
from PIL import Image

import upscale

SCALE, BORDER, TILE = 4, 16, 256
PACK_SIZE = 24 << 20
LIGHT = np.array([0.3, 0.59, 0.11], np.float32)
MAX_STRAY = 14.0 # Average difference from a plain enlargement in the worst 64x64 area.
GRAIN = 1.3  # How strong the added grain is next to the texture's own.
KINDS = {"characters": 1, "eyes": 2, "round": 3, "printed": 4, "rough": 5}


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


def enlarge(a, border, wrap, how=Image.Resampling.BICUBIC):
    a = pad(a, border, wrap)
    size = (a.shape[1] * SCALE, a.shape[0] * SCALE)
    big = np.stack([np.asarray(Image.fromarray(a[..., c]).resize(size, how)) for c in range(a.shape[2])], -1)
    return big[border * SCALE:-border * SCALE, border * SCALE:-border * SCALE]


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


def blur(a, radius, wrap):
    size = 2 * radius + 1
    p = pad(a[..., None].astype(np.float64), radius, wrap)[..., 0]
    p = np.pad(p.cumsum(0).cumsum(1), ((1, 0), (1, 0)))
    return ((p[size:, size:] - p[:-size, size:] - p[size:, :-size] + p[:-size, :-size]) / size ** 2).astype(np.float32)


def find_lines(original, wrap):
    """1 along clear lines and edges such as arrows and lettering, 0 in smooth or speckled areas."""
    light = pad((original @ LIGHT)[..., None], 1, wrap)[..., 0]
    across, down = (light[1:-1, 2:] - light[1:-1, :-2]) / 2, (light[2:, 1:-1] - light[:-2, 1:-1]) / 2
    xx, yy, xy = (blur(blur(a, 1, wrap), 2, wrap) for a in (across * across, down * down, across * down))
    strength = np.maximum(xx + yy, 0)
    one_way = np.sqrt((xx - yy) ** 2 + 4 * xy * xy) / (strength + 1e-3)
    lines = np.clip((one_way - 0.35) / 0.35, 0, 1) * np.clip((np.sqrt(strength) - 8) / 8, 0, 1)
    around = pad(lines[..., None], 1, wrap)[..., 0]
    h, w = lines.shape
    return blur(np.max([around[y:y + h, x:x + w] for y in range(3) for x in range(3)], 0), 1, wrap)[..., None]


def limits(original, wrap):
    """The darkest and brightest nearby. They change gradually, so they leave no steps."""
    h, w = original.shape[:2]
    around = pad(original, 2, wrap)
    around = np.stack([around[y:y + h, x:x + w] for y in range(5) for x in range(5)])
    return (enlarge(a, 4, wrap, Image.Resampling.BILINEAR) for a in (around.min(0), around.max(0)))


def soften(a, wrap):
    a = pad(a, 1, wrap)
    a = (a[:-2] + 2 * a[1:-1] + a[2:]) / 4
    return (a[:, :-2] + 2 * a[:, 1:-1] + a[:, 2:]) / 4


def match(big, original, lines, wrap):
    """Brings the average of each group back to the original pixel. Next to lines it is only
    the average over a few pixels that counts: an exact match would give them saw-tooth edges."""
    low, high = limits(original, wrap)
    for _ in range(2):
        off = original - shrink(big)
        off += (soften(off, wrap) - off) * lines
        big = np.clip(big + enlarge(off, 4, wrap), low, high)
    return big


def grain(original, wrap, seed):
    light = original @ LIGHT
    rough = blur(np.abs(light - blur(light, 1, wrap)), 2, wrap)
    # The calmest spot nearby decides, so edges and lettering don't count as rough.
    rough = np.minimum.reduce([np.roll(rough, (y, x), (0, 1)) for y in (-3, 0, 3) for x in (-3, 0, 3)])
    rough = np.minimum(blur(rough, 2, wrap) * GRAIN, 9)
    random, (h, w) = np.random.default_rng(seed), light.shape
    fine = random.standard_normal((h * 4, w * 4)).astype(np.float32)
    fine = (fine + np.roll(fine, 1, 0) + np.roll(fine, 1, 1) + np.roll(fine, (1, 1), (0, 1))) / 2
    noise = 0.6 * fine + 0.8 * random.standard_normal((h * 2, w * 2)).astype(np.float32).repeat(2, 0).repeat(2, 1)
    noise = noise[..., None]
    return (noise - shrink(noise).repeat(SCALE, 0).repeat(SCALE, 1)) * enlarge(rough[..., None], 4, wrap, Image.Resampling.BILINEAR)


def upscale_outline(session, alpha, wrap):
    """See-through edges are redrawn as well, or they would keep the steps of the original."""
    if alpha.min() == alpha.max():
        return alpha.repeat(SCALE, 0).repeat(SCALE, 1)
    drawn = redraw(session, alpha.repeat(3, 2), wrap).mean(-1, keepdims=True)
    low, high = limits(alpha, wrap)
    drawn = np.clip(drawn + enlarge(soften(alpha - shrink(drawn), wrap), 4, wrap), low, high)
    return np.where(high - low < 2, np.clip(enlarge(alpha, BORDER, wrap), 0, 255), drawn)


def upscale_texture(session, pixels, seed=0, with_grain=False, most=1.0):
    """`most` is the model's largest share; the rest is a plain enlargement. In areas without
    lines its share stays low, because it turns speckles into shapes that were never there."""
    original, alpha = pixels[..., :3].astype(np.float32), pixels[..., 3:].astype(np.float32)
    wrap = repeats(original, 0), repeats(original, 1)
    lines, plain = find_lines(original, wrap), np.clip(enlarge(original, BORDER, wrap), 0, 255)
    where = enlarge(lines, 4, wrap, Image.Resampling.BILINEAR)
    drawn = plain + (redraw(session, original, wrap) - plain) * (0.4 + (most - 0.4) * where)
    big, share = match(drawn, original, lines, wrap), 1.0
    while (stray := upscale.distance(big, plain)) > MAX_STRAY and share > 0.1:
        share *= 0.95 * MAX_STRAY / stray
        big = match(plain + (drawn - plain) * share, original, lines, wrap)
    if with_grain:
        big = big + grain(original, wrap, seed) * (1 - where)
    big = np.concatenate([big, upscale_outline(session, alpha, wrap)], -1)
    return np.rint(np.clip(big, 0, 255)).astype(np.uint8)


def blocks(picture):
    """The picture and all its smaller sizes in BC7."""
    import etcpak  # Only needed here.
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
            big = upscale_texture(session, np.array(picture.convert("RGBA")), value & 0xFFFFFFFF, kind == KINDS["rough"])
            data, levels = blocks(big)
            result.write_bytes(struct.pack("<4H", big.shape[1], big.shape[0], levels, kind) + data)
            print(path.name, flush=True)
        made.append((value, result))
    write_packs(target, made)


if __name__ == "__main__":
    main()
