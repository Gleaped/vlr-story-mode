"""Makes pictures twice as large while staying true to them.

    python upscale.py <realesr-general-x4v3.pth> <folder of pictures> <output folder>

An AI model draws the finer edges. The result is then corrected until shrinking it
gives the original back, pixel for pixel, so colours, shapes and lettering can't
drift. Where the model strays too far from a plain enlargement, its result is mixed
with that one until it doesn't. Everything is listed in report.csv in the output folder.

The results are also collected in .pack files. Copy those to a folder named Textures
next to VLRStoryMode.dll and the game shows them instead of the originals. The originals
come from the game itself: with a folder named save-originals there, every background
you see is saved to it. Pictures made earlier are kept, so the script can be run again.

The model comes from https://github.com/xinntao/Real-ESRGAN/releases. Needs numpy,
pillow, onnx and onnxruntime (onnxruntime-directml uses the graphics card on Windows).
"""
import collections
import csv
import pathlib
import pickle
import struct
import sys
import zipfile

import numpy as np
import onnx
import onnxruntime
from onnx import TensorProto, helper, numpy_helper
from PIL import Image

TILE, BORDER = 256, 16
MAX_ERROR = 1     # Largest allowed difference, of 255, after shrinking back.
PACK_SIZE = 24 << 20
MAX_STRAY = 12.0  # Average difference from a plain enlargement in the worst 64x64 area.


def read_weights(path):
    """Reads a PyTorch file without PyTorch, allowing nothing but plain arrays in it."""
    archive = zipfile.ZipFile(path)
    root = archive.namelist()[0].split("/")[0]

    def rebuild(storage, offset, size, stride, *_):
        data = np.frombuffer(archive.read(f"{root}/data/{storage}"), np.float32)
        return data[offset:offset + int(np.prod(size))].reshape(size)

    class Reader(pickle.Unpickler):
        def find_class(self, module, name):
            if name == "_rebuild_tensor_v2":
                return rebuild
            if name == "OrderedDict":
                return collections.OrderedDict
            if module == "torch" and name == "FloatStorage":
                return name
            raise pickle.UnpicklingError(f"{module}.{name} is not allowed")

        def persistent_load(self, saved):
            return saved[2]

    weights = Reader(archive.open(f"{root}/data.pkl")).load()
    return weights.get("params", weights)


def build_model(weights):
    """The network is a chain of 3x3 filters, then a rearrangement into 4x4 pixels."""
    nodes, constants, last = [], [], "x"
    for index in sorted({int(name.split(".")[1]) for name in weights}):
        weight = weights[f"body.{index}.weight"]
        constants.append(numpy_helper.from_array(weight.reshape(-1, 1, 1) if weight.ndim == 1 else weight, f"w{index}"))
        if weight.ndim == 1:
            nodes.append(helper.make_node("PRelu", [last, f"w{index}"], [f"y{index}"]))
        else:
            constants.append(numpy_helper.from_array(weights[f"body.{index}.bias"], f"b{index}"))
            nodes.append(helper.make_node("Conv", [last, f"w{index}", f"b{index}"], [f"y{index}"], pads=[1] * 4))
        last = f"y{index}"
    constants.append(numpy_helper.from_array(np.array([1, 1, 4, 4], np.float32), "scales"))
    nodes += [
        helper.make_node("DepthToSpace", [last], ["detail"], blocksize=4, mode="CRD"),
        helper.make_node("Resize", ["x", "", "scales"], ["plain"], mode="nearest",
                         coordinate_transformation_mode="asymmetric", nearest_mode="floor"),
        helper.make_node("Add", ["detail", "plain"], ["out"]),
    ]
    shape = [1, 3, None, None]
    graph = helper.make_graph(nodes, "upscale", [helper.make_tensor_value_info("x", TensorProto.FLOAT, shape)],
                              [helper.make_tensor_value_info("out", TensorProto.FLOAT, shape)], constants)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)], ir_version=8)
    return onnxruntime.InferenceSession(model.SerializeToString(), providers=onnxruntime.get_available_providers())


def shrink(a):
    h, w = a.shape[:2]
    return a.reshape(h // 2, 2, w // 2, 2, -1).mean((1, 3))


def enlarge(a, how=Image.Resampling.BICUBIC):
    size = (a.shape[1] * 2, a.shape[0] * 2)
    return np.stack([np.asarray(Image.fromarray(a[..., c]).resize(size, how)) for c in range(a.shape[2])], -1)


def redraw(session, a):
    """Runs the model in tiles and halves its fourfold result."""
    h, w = a.shape[:2]
    padded = np.pad(a, ((BORDER, BORDER), (BORDER, BORDER), (0, 0)), "reflect")
    out = np.empty((h * 2, w * 2, 3), np.float32)
    for y in range(0, h, TILE):
        for x in range(0, w, TILE):
            th, tw = min(TILE, h - y), min(TILE, w - x)
            tile = padded[y:y + th + 2 * BORDER, x:x + tw + 2 * BORDER]
            big = session.run(None, {"x": tile.transpose(2, 0, 1)[None] / 255})[0][0].transpose(1, 2, 0) * 255
            b = BORDER * 4
            out[y * 2:(y + th) * 2, x * 2:(x + tw) * 2] = shrink(big[b:b + th * 4, b:b + tw * 4])
    return out


def match(big, original):
    """Moves each group of four pixels until their average is the original pixel, never
    brighter or darker than the original is around that spot, which prevents halos."""
    around = np.stack([np.roll(np.pad(original, ((1, 1), (1, 1), (0, 0)), "edge"), (y, x), (0, 1))[1:-1, 1:-1]
                       for y in (-1, 0, 1) for x in (-1, 0, 1)])
    low, high = (enlarge(a, Image.Resampling.NEAREST) for a in (around.min(0), around.max(0)))
    for step in range(24):
        how = Image.Resampling.BICUBIC if step < 4 else Image.Resampling.NEAREST
        big = np.clip(big + enlarge(original - shrink(big), how), low, high)
    return np.rint(big).astype(np.uint8)


def distance(big, plain):
    """How far two pictures are apart in the 64x64 area where they differ most."""
    difference = np.abs(big - plain).mean(-1)
    h, w = (n // 64 * 64 for n in difference.shape)
    return difference[:h, :w].reshape(h // 64, 64, w // 64, 64).mean((1, 3)).max() if h and w else difference.mean()


def upscale(session, picture):
    """Returns the larger picture, its largest error after shrinking, and how far it strays."""
    alpha = np.asarray(picture.getchannel("A"), np.float32)[..., None] if "A" in picture.getbands() else None
    original = np.asarray(picture.convert("RGB"), np.float32)
    drawn, plain = redraw(session, original), np.clip(enlarge(original), 0, 255)
    big = match(drawn, original)
    share = 1.0  # Of the model in the result.
    while (stray := distance(big, plain)) > MAX_STRAY and share > 0.1:
        share *= 0.95 * MAX_STRAY / stray
        big = match(plain + (drawn - plain) * share, original)
    error = np.abs(np.rint(shrink(big.astype(np.float32))) - original).max()
    if alpha is not None:  # See-through edges are only enlarged.
        big = np.concatenate([big, np.clip(enlarge(alpha), 0, 255).astype(np.uint8)], -1)
    return Image.fromarray(big), float(error), float(stray)


def checksum(picture):
    """What the plugin recognises the original by: 64-bit FNV-1a of blue, green, red, alpha."""
    value = 0xCBF29CE484222325
    for byte in picture.convert("RGBA").tobytes("raw", "BGRA"):
        value = (value ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return value


def write_packs(target, made):
    """Packs hold "VLRT", the number of pictures, each one's checksum, position and size, then the PNG files."""
    groups, size = [], PACK_SIZE
    for item in made:
        length = item[1].stat().st_size
        if size + length > PACK_SIZE:
            groups.append([])
            size = 0
        groups[-1].append(item)
        size += length
    for old in target.glob("backgrounds-*.pack"):
        old.unlink()
    for number, group in enumerate(groups, 1):
        files = [path.read_bytes() for _, path in group]
        position, table = 8 + 16 * len(group), b""
        for (value, _), data in zip(group, files):
            table += struct.pack("<QII", value, position, len(data))
            position += len(data)
        (target / f"backgrounds-{number:03}.pack").write_bytes(b"VLRT" + struct.pack("<I", len(group)) + table + b"".join(files))


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    session = build_model(read_weights(sys.argv[1]))
    source, target = pathlib.Path(sys.argv[2]), pathlib.Path(sys.argv[3])
    target.mkdir(parents=True, exist_ok=True)
    made = []
    with open(target / "report.csv", "a", newline="") as report:
        rows = csv.writer(report)
        if not report.tell():
            rows.writerow(["picture", "error", "stray", "kept"])
        for path in sorted(p for p in source.iterdir() if p.suffix.lower() in (".png", ".dds", ".bmp")):
            picture, result = Image.open(path), target / (path.stem + ".png")
            if result.exists():
                made.append((checksum(picture), result))
                continue
            big, error, stray = upscale(session, picture)
            kept = error <= MAX_ERROR and stray <= MAX_STRAY
            if kept:
                big.save(result)
                made.append((checksum(picture), result))
            rows.writerow([path.name, f"{error:.0f}", f"{stray:.2f}", "yes" if kept else "no"])
            print(path.name, f"error {error:.0f}, stray {stray:.2f},", "kept" if kept else "left out", flush=True)
    write_packs(target, made)


if __name__ == "__main__":
    main()
