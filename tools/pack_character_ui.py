#!/usr/bin/env python3
"""Rebuild flash assets from the supplied pixel-art PNGs without quantizing."""

import json
from pathlib import Path
from struct import iter_unpack

from PIL import Image

ROOT = Path(__file__).resolve().parents[1] / "generated/T5AI_CharacterUI"


def pack(image):
    pixels = list(iter_unpack("4B", image.convert("RGBA").tobytes()))
    colors = list(dict.fromkeys(pixels))
    bpp = next((bits for bits in (1, 2, 4) if len(colors) <= 1 << bits), None)
    if bpp is None:
        raise ValueError("expected at most 16 unique RGBA colors")

    palette = bytearray(4 * (1 << bpp))
    for index, (r, g, b, a) in enumerate(colors):
        palette[4 * index:4 * index + 4] = bytes((b, g, r, a))
    indices = {color: index for index, color in enumerate(colors)}
    stride = (image.width * bpp + 7) // 8
    bitmap = bytearray(stride * image.height)
    for y in range(image.height):
        row_start = y * image.width
        for x, color in enumerate(pixels[row_start:row_start + image.width]):
            bit = x * bpp
            bitmap[y * stride + bit // 8] |= indices[color] << (8 - bpp - bit % 8)
    return palette + bitmap


def main():
    layout = json.loads((ROOT / "layout.json").read_text(encoding="utf-8"))
    indexed = {}
    for name, bounds in layout["png"].items():
        with Image.open(ROOT / "assets" / name) as image:
            if image.size != (bounds["width"], bounds["height"]):
                raise ValueError(f"{name}: dimensions disagree with layout.json")
            indexed[Path(name).with_suffix(".bin")] = pack(image)

    output = ROOT / "indexed"
    output.mkdir(exist_ok=True)
    for name, data in indexed.items():
        (output / name).write_bytes(data)


if __name__ == "__main__":
    main()
