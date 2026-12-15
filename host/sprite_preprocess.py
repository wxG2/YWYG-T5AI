"""Extract the leftmost pose from white-background workflow sheets for T5."""

from PIL import Image, ImageChops, ImageFilter

from host.prepare_sprite import FRAME_EDGE, _limit_frame_colors, encode_device_png, encode_portrait_png, remove_background

CARD_PORTRAIT_EDGE = 64
FRAME_PADDING = 2
GRID_COLORS = 32


def _first_pose_mask(alpha):
    import cv2
    import numpy as np

    # Labels preserve separate silhouettes even when their horizontal bounds
    # overlap, for example when a tail reaches into the next column's x range.
    width, height = alpha.size
    occupied = (np.asarray(alpha) >= 128).astype(np.uint8)
    _, labels, stats, centers = cv2.connectedComponentsWithStats(occupied, connectivity=8)
    poses = [i for i, (_, _, w, h, area) in enumerate(stats[1:], 1)
             if w >= width / 28 and h >= height / 12 and area >= width * height / 270]
    if len(poses) != 4:
        return None
    poses.sort(key=lambda i: centers[i, 0])
    xs = centers[poses, 0]
    tops, heights = stats[poses, cv2.CC_STAT_TOP], stats[poses, cv2.CC_STAT_HEIGHT]
    if min(np.diff(xs)) < width / 16 or min(tops + heights) - max(tops) < min(heights) * 0.65:
        return None
    left = centers[:, 0] < (xs[0] + xs[1]) / 2
    left[0] = False
    return Image.fromarray(left[labels].astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(3))


def extract_first_pose(image):
    """Isolate the leftmost pose on a background-removed four-column sheet."""
    alpha = image.getchannel("A")
    mask = _first_pose_mask(alpha)
    if mask is None:
        return None
    pose = image.copy()
    pose.putalpha(ImageChops.multiply(alpha, mask))
    return Image.composite(pose, Image.new("RGBA", pose.size),
                           pose.getchannel("A").point(lambda value: 255 if value else 0))


def _open_pose_sheet(path):
    with Image.open(path) as source:
        return extract_first_pose(remove_background(source))


def _snap_pair(frames):
    import cv2
    import numpy as np
    import unfake
    from unfake.pixel import find_optimal_crop

    bbox = shared_bounds(frames)
    crops = [frame.crop(bbox) for frame in frames]
    first = unfake.alpha_binarization(np.array(crops[0]))
    step = unfake.runs_based_detect_accelerated(first) or 1
    if step <= 1:
        step = unfake.edge_aware_detect(first) or 1
    width, height = crops[0].size
    if not 1 < step <= min(width, height) // 4:
        return tuple(crops)

    # Keep all source pixels while aligning to the first frame's grid phase.
    # The idle pose inherits both the alignment and the fitted source palette.
    x, y = find_optimal_crop(cv2.cvtColor(first, cv2.COLOR_RGBA2GRAY), step)
    left, top = x % step - step if x else 0, y % step - step if y else 0
    columns, rows = (width - left + step - 1) // step, (height - top + step - 1) // step
    grid = (left, top, left + columns * step, top + rows * step)
    cells = [unfake.alpha_binarization(np.array(frame.crop(grid))) for frame in crops]
    palette_image, _ = unfake.quantize_colors(np.concatenate(cells, axis=1), GRID_COLORS)
    snapped = []
    for frame in np.split(palette_image, len(frames), axis=1):
        pixels = unfake.downscale_by_dominant_color(frame, step)
        pixels[pixels[:, :, 3] == 0] = 0
        snapped.append(Image.fromarray(pixels))
    return tuple(snapped) if all(frame.getchannel("A").getbbox() for frame in snapped) else tuple(crops)


def prepare_workflow_sheets(first, second=None):
    """Build World and card PNGs for four-column sheets, or request legacy processing."""
    try:
        original = _open_pose_sheet(first)
    except (OSError, ValueError):
        return None
    if original is None:
        return None

    frames = [original]
    if second is not None:
        try:
            idle = _open_pose_sheet(second)
        except (OSError, ValueError):
            idle = None
        if idle is not None and idle.size == original.size:
            frames.append(idle)
    snapped = _snap_pair(frames)
    bounds = shared_bounds(snapped)
    portrait_edge = CARD_PORTRAIT_EDGE
    portrait_frames = resize_frames(snapped, bounds, portrait_edge, 2 * FRAME_PADDING)
    portrait = Image.new("RGBA", (portrait_edge, portrait_edge * len(portrait_frames)))
    for index, frame in enumerate(portrait_frames):
        portrait.paste(frame, (0, index * portrait_edge))
    if len(frames) == 2:
        world = device_sheet(resize_frames(snapped, bounds, FRAME_EDGE, FRAME_PADDING))
    else:
        world, = portrait_frames
    return encode_device_png(world), encode_portrait_png(portrait)


def shared_bounds(frames):
    if not frames or any(frame.size != frames[0].size for frame in frames):
        raise ValueError("Frames must use the same source canvas size")
    boxes = [frame.getchannel("A").getbbox() for frame in frames]
    if any(box is None for box in boxes):
        raise ValueError("Each frame must have a visible foreground")
    return (min(box[0] for box in boxes), min(box[1] for box in boxes),
            max(box[2] for box in boxes), max(box[3] for box in boxes))


def resize_frames(frames, bounds, edge, padding):
    if not 0 <= 2 * padding < edge:
        raise ValueError("Padding must leave room inside the canvas")
    left, top, right, bottom = bounds
    width, height = right - left, bottom - top
    scale = (edge - 2 * padding) / max(width, height)
    size = (max(1, round(width * scale)), max(1, round(height * scale)))
    origin = ((edge - size[0]) // 2, edge - padding - size[1])
    result = []
    for frame in frames:
        character = frame.crop(bounds).resize(size, Image.Resampling.NEAREST)
        canvas = Image.new("RGBA", (edge, edge))
        canvas.paste(character, origin)
        result.append(canvas)
    return tuple(result)


def device_sheet(frames):
    sheet = Image.new("RGBA", (2 * FRAME_EDGE, FRAME_EDGE))
    for index, frame in enumerate(frames):
        alpha = frame.getchannel("A")
        if not alpha.getbbox():
            raise ValueError("A frame became empty at T5 size")
        sheet.paste(frame, (index * FRAME_EDGE, 0), alpha.point(lambda value: 255 if value else 0))
    _limit_frame_colors(sheet)
    return sheet
