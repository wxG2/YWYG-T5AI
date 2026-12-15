#!/usr/bin/env python3
"""Prepare a static sprite or a two-frame RGBA sprite sheet for T5."""
import argparse
from io import BytesIO
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageOps

T5_MAX_EDGE = 64
T5_MAX_BYTES = 24 * 1024
FRAME_EDGE = 32
FRAME_COLORS = 16
RESAMPLING = {
    'nearest': Image.Resampling.NEAREST,
    'box': Image.Resampling.BOX,
    'lanczos': Image.Resampling.LANCZOS,
}


def remove_background(image, threshold=230, tolerance=35):
    image = ImageOps.exif_transpose(image).convert('RGBA')
    # Keep the existing alpha channel if the input already has transparency.
    if image.getchannel('A').getextrema()[0] < 255:
        return image

    r, g, b, _ = image.split()
    low = ImageChops.darker(ImageChops.darker(r, g), b)
    high = ImageChops.lighter(ImageChops.lighter(r, g), b)
    spread = ImageChops.subtract(high, low)
    bright = low.point(lambda p: 255 if p >= threshold else 0)
    neutral = spread.point(lambda p: 255 if p <= tolerance else 0)
    mask = ImageChops.multiply(bright, neutral)

    # Add a white border so one flood fill reaches all four image edges.
    mask = ImageOps.expand(mask, border=1, fill=255)
    ImageDraw.floodfill(mask, (0, 0), 128)
    mask = mask.crop((1, 1, image.width + 1, image.height + 1))
    # Only edge-connected background becomes transparent.
    image.putalpha(mask.point(lambda p: 0 if p == 128 else 255))
    return image


def _prepare_frame(src, size, padding, threshold, tolerance, resampling):
    if not 1 <= size <= T5_MAX_EDGE or padding < 1 or 2 * padding >= size:
        raise ValueError('size must be at most 64 and 1 <= padding < size / 2')
    if not 0 <= threshold <= 255 or not 0 <= tolerance <= 255:
        raise ValueError('threshold and tolerance must be between 0 and 255')
    if resampling not in RESAMPLING:
        raise ValueError('unknown resampling method')
    with Image.open(src) as source:
        image = remove_background(source, threshold, tolerance)
    bbox = image.getchannel('A').getbbox()
    if bbox is None:
        raise ValueError('No foreground pixels found')
    image = image.crop(bbox)
    available = size - 2 * padding
    scale = min(available / image.width, available / image.height)
    width = max(1, round(image.width * scale))
    height = max(1, round(image.height * scale))
    image = image.resize((width, height), RESAMPLING[resampling])
    canvas = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    x = (size - width) // 2
    y = size - padding - height
    canvas.alpha_composite(image, (x, y))
    return canvas


def _write_sprite(canvas, dst, *sources):
    dst = Path(dst)
    if any(Path(src).resolve() == dst.resolve() for src in sources):
        raise ValueError('source and destination must be different files')
    data = encode_device_png(canvas)
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(data)
    return canvas


def encode_device_png(canvas):
    output = BytesIO()
    canvas.save(output, format='PNG', optimize=True)
    if output.tell() > T5_MAX_BYTES:
        raise ValueError('PNG exceeds the T5 limit of 24 KiB')
    return output.getvalue()


def encode_indexed_png(canvas):
    """Encode the exact RGBA colors as an indexed PNG when they fit in 8-bit indices."""
    image = canvas.convert("RGBA")
    colors = image.getcolors(256)
    if colors is None:
        return None

    # Map the existing RGBA values exactly, including partial alpha.
    palette = sorted(color for _, color in colors)
    indices = {color: index for index, color in enumerate(palette)}
    pixels = image.tobytes()
    indexed = Image.frombytes("P", image.size, bytes(
        indices[pixel] for pixel in zip(pixels[::4], pixels[1::4], pixels[2::4], pixels[3::4])
    ))
    indexed.putpalette([channel for color in palette for channel in color[:3]])
    alpha = bytes(color[3] for color in palette).rstrip(b"\xff")
    compact = BytesIO()
    indexed.save(compact, format="PNG", optimize=True, transparency=alpha)
    return compact.getvalue()


def encode_portrait_png(canvas):
    compact = encode_indexed_png(canvas)
    rgba = BytesIO()
    canvas.convert("RGBA").save(rgba, format="PNG", optimize=True)
    return compact if compact is not None and len(compact) < rgba.tell() else rgba.getvalue()


def prepare_sprite(src, dst, size=64, padding=2, threshold=230, tolerance=35,
                   resampling='box'):
    frame = _prepare_frame(src, size, padding, threshold, tolerance, resampling)
    return _write_sprite(frame, dst, src)


def _limit_frame_colors(frame):
    if frame.getcolors(FRAME_COLORS) is not None:
        return
    # Quantize only visible pixels so the palette can't map the silhouette to transparency.
    pixels = frame.load()
    visible = [(x, y) for y in range(frame.height) for x in range(frame.width) if pixels[x, y][3]]
    foreground = Image.new('RGBA', (len(visible), 1))
    foreground.putdata([pixels[pos] for pos in visible])
    foreground = foreground.quantize(colors=FRAME_COLORS - 1,
                                     method=Image.Quantize.FASTOCTREE).convert('RGBA')
    for i, pos in enumerate(visible):
        pixels[pos] = foreground.getpixel((i, 0))


def prepare_sprite_sheet(first, second, dst, padding=2, threshold=230, tolerance=35,
                         resampling='box'):
    sheet = Image.new('RGBA', (2 * FRAME_EDGE, FRAME_EDGE))
    for index, src in enumerate((first, second)):
        frame = _prepare_frame(src, FRAME_EDGE, padding, threshold, tolerance, resampling)
        _limit_frame_colors(frame)
        sheet.paste(frame, (index * FRAME_EDGE, 0))
    return _write_sprite(sheet, dst, first, second)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('src')
    parser.add_argument('dst')
    parser.add_argument('--second-frame', help='Add this image as the right frame of a 64x32 sheet')
    parser.add_argument('--size', type=int, help='Static sprite edge in pixels (default and maximum: 64)')
    parser.add_argument('--padding', type=int, default=2)
    parser.add_argument('--threshold', type=int, default=230)
    parser.add_argument('--tolerance', type=int, default=35)
    parser.add_argument('--resampling', choices=RESAMPLING, default='box',
                        help='Resize filter (default: box)')
    args = parser.parse_args()
    if args.second_frame:
        if args.size is not None:
            parser.error('--size applies only to static sprites')
        result = prepare_sprite_sheet(args.src, args.second_frame, args.dst, args.padding,
                                      args.threshold, args.tolerance, args.resampling)
    else:
        size = T5_MAX_EDGE if args.size is None else args.size
        result = prepare_sprite(args.src, args.dst, size, args.padding,
                                args.threshold, args.tolerance, args.resampling)
    print(f'{args.dst}: {result.width}x{result.height} {result.mode}, '
          f'{Path(args.dst).stat().st_size} bytes ({args.resampling})')
