#!/bin/sh
set -eu

cd "$(dirname "$0")/.."
sdk_dir=${TUYAOPEN_DIR:-"$HOME/agent/TuyaOpen"}
lvgl_dir="$sdk_dir/src/liblvgl/v9/lvgl"
cmake_bin=${CMAKE:-cmake}
python_bin=${PYTHON:-.venv/bin/python}
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT

"$python_bin" -B - "$test_dir" "$@" <<'PY'
from pathlib import Path
import struct
import sys
import zlib
from PIL import Image
from host.prepare_sprite import encode_portrait_png

out = Path(sys.argv[1])
for index, filename in enumerate(sys.argv[2:]):
    path = Path(filename)
    with Image.open(path) as image:
        (out / f"sample-{index}-{path.parent.name}.png").write_bytes(encode_portrait_png(image))

for depth in (1, 2, 4, 8):
    colors = min(1 << depth, 32)
    image = Image.new("P", (64, 128))
    palette = bytes(channel for i in range(colors) for channel in (i * 67 % 256, i * 43 % 256, i * 17 % 256))
    alpha = bytes(64 + i * 37 % 192 for i in range(colors))
    image.putpalette(palette)
    image.putdata([(x + 5*y + y//64) % colors for y in range(128) for x in range(64)])
    image.save(out / f"test-{depth}-bit.png", transparency=alpha, bits=depth)
    if depth == 8:
        image.info["transparency"] = alpha
        image.convert("RGBA").save(out / "test-legacy-rgba.png")

        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

        # Exercise multi-chunk IDAT and all five filters in one valid indexed PNG.
        pixels = image.tobytes()
        filtered = bytearray()
        for y in range(128):
            mode = y % 5
            filtered.append(mode)
            for x in range(64):
                i = y * 64 + x
                left = pixels[i-1] if x else 0
                above = pixels[i-64] if y else 0
                corner = pixels[i-65] if x and y else 0
                paeth = min((left, above, corner), key=lambda v: abs(left + above - corner - v))
                filtered.append((pixels[i] - (0, left, above, (left + above)//2, paeth)[mode]) % 256)
        packed = zlib.compress(filtered)
        preamble = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 128, 8, 3, 0, 0, 0))
        (out / "test-split-idat.png").write_bytes(preamble + chunk(b"PLTE", palette) + chunk(b"tRNS", alpha) +
            chunk(b"IDAT", packed[:len(packed)//2]) + chunk(b"IDAT", packed[len(packed)//2:]) + chunk(b"IEND", b""))

image = Image.new("RGBA", (64, 128))
image.putdata([(x, y, x ^ y, (x*y) % 256) for y in range(128) for x in range(64)])
image.save(out / "test-high-color.png")
PY

sed 's/#define LV_USE_SDL[[:space:]]*1/#define LV_USE_SDL 0/' \
    "$sdk_dir/src/liblvgl/v9/conf/lv_conf.h" > "$test_dir/lv_conf.h"
"$cmake_bin" -S "$lvgl_dir" -B "$test_dir/build" -DLV_CONF_PATH="$test_dir/lv_conf.h" \
    -DLV_CONF_INCLUDE_SIMPLE=ON -DCMAKE_BUILD_TYPE=Release \
    '-DCMAKE_C_FLAGS=-DLVGL_PC_SIMULATOR=1 -Dmalloc=bench_malloc -Drealloc=bench_realloc -Dfree=bench_free -Dcalloc=bench_calloc' \
    -DLV_CONF_BUILD_DISABLE_DEMOS=ON -DLV_CONF_BUILD_DISABLE_EXAMPLES=ON -DLV_CONF_BUILD_DISABLE_THORVG_INTERNAL=ON
"$cmake_bin" --build "$test_dir/build" --target lvgl --parallel 8
cc -O2 -Wall -Wextra -Werror -DLVGL_PC_SIMULATOR=1 -DLV_CONF_INCLUDE_SIMPLE \
    -I"$test_dir" -I"$lvgl_dir" -Isrc -Iinclude \
    tests/test_portrait_render.c src/example_portrait.c src/example_image.c "$test_dir/build/lib/liblvgl.a" \
    -lm -o "$test_dir/portrait-benchmark"
"$test_dir/portrait-benchmark" "$test_dir"/*.png
