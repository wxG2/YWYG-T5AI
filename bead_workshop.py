"""Local browser entry point on the existing YWYG photo receiver."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
import json
from pathlib import Path
from urllib.parse import parse_qs

from host.character_store import CHARACTER_DIR, MAX_CHARACTER_JSON_BYTES, is_valid_character_id, validate_character_json
from host.local_web import is_local_browser, send_content, send_file, serve_studio_asset


PREFIX = "/bead-workshop"
ASSET_DIR = Path(__file__).resolve().parent / "host" / "bead_workshop"
ASSETS = {
    "": ("index.html", "text/html; charset=utf-8"),
    "favicon.png": ("favicon.png", "image/png"),
    "style.css": ("style.css", "text/css; charset=utf-8"),
    "workshop.mjs": ("workshop.mjs", "text/javascript; charset=utf-8"),
    "pattern.mjs": ("pattern.mjs", "text/javascript; charset=utf-8"),
    "convert-worker.mjs": ("convert-worker.mjs", "text/javascript; charset=utf-8"),
    "render.mjs": ("render.mjs", "text/javascript; charset=utf-8"),
    "palettes.json": ("palettes.json", "application/json; charset=utf-8"),
    "palette-credits.html": ("palette-credits.html", "text/html; charset=utf-8"),
    "beadcolors-MIT.txt": ("beadcolors-MIT.txt", "text/plain; charset=utf-8"),
}
IMAGE_EXTENSIONS = {"jpeg": "image/jpeg", "jpg": "image/jpeg", "png": "image/png", "webp": "image/webp"}
JPEG_ALIASES = ("image_1.jpeg", "imgae_1.jpeg")
FIRST_IMAGES = (*JPEG_ALIASES, *(f"image_1.{ext}" for ext in IMAGE_EXTENSIONS if ext != "jpeg"))
SECOND_IMAGES = tuple(f"image_2.{ext}" for ext in IMAGE_EXTENSIONS)


def character_image(character_id, filenames=FIRST_IMAGES):
    if not is_valid_character_id(character_id):
        return None
    folder = CHARACTER_DIR / character_id
    if folder.is_symlink():
        return None
    for filename in filenames:
        candidate = folder / filename
        if candidate.is_file() and not candidate.is_symlink():
            return candidate
    return None


def character_options():
    entries = sorted(CHARACTER_DIR.iterdir()) if CHARACTER_DIR.is_dir() else ()
    for entry in entries:
        first = character_image(entry.name)
        settings = entry / "character.json"
        if first is None or settings.is_symlink() or not settings.is_file():
            continue
        name = entry.name
        try:
            with settings.open("rb") as file:
                profile = validate_character_json(file.read(MAX_CHARACTER_JSON_BYTES + 1).decode("utf-8"),
                                                  require_name=True)
            name = profile["name"].strip()
        except (OSError, ValueError):
            pass
        second = character_image(entry.name, SECOND_IMAGES)
        yield {"id": entry.name, "name": name, "images": [path.name for path in (first, second) if path]}


def send_processed_image(request, path, *, first_pose, strip_background):
    try:
        from PIL import Image
        from host.prepare_sprite import remove_background
        from host.sprite_preprocess import extract_first_pose
    except ImportError:
        request.send_error(503, "Install Pillow for character image processing")
        return

    output = BytesIO()
    try:
        with Image.open(path) as source:
            foreground = remove_background(source)
            pose = extract_first_pose(foreground) if first_pose else None
            if pose is not None:
                image = pose.crop(pose.getchannel("A").getbbox())
                if not strip_background:
                    image = Image.alpha_composite(Image.new("RGBA", image.size, "white"), image)
            elif strip_background:
                image = foreground
            else:
                image = None
            if image is not None:
                image.save(output, format="PNG")
    except ImportError:
        request.send_error(503, "Install OpenCV for character pose extraction")
        return
    except (OSError, ValueError, Image.DecompressionBombError):
        request.send_error(422, "Cannot process character image")
        return
    if image is None:
        send_file(request, path, IMAGE_EXTENSIONS[path.suffix[1:]])
        return
    size = output.tell()
    output.seek(0)
    send_content(request, "image/png", output, size)


def serve_bead_workshop(request, *, preview=False):
    path, _, query = request.path.partition("?")
    if path != PREFIX and not path.startswith(PREFIX + "/"):
        return False

    if not is_local_browser(request):
        request.send_error(403)
        return True

    if path == PREFIX:
        request.send_response(308)
        request.send_header("Location", PREFIX + "/" + ("?" + query if query else ""))
        request.send_header("Content-Length", "0")
        request.end_headers()
        return True

    resource = path[len(PREFIX) + 1:]
    if resource in ASSETS:
        name, content_type = ASSETS[resource]
        send_file(request, ASSET_DIR / name, content_type)
    elif preview:
        if resource == "characters":
            request.send_response(204)
            request.end_headers()
        else:
            request.send_error(404)
    elif resource == "characters":
        content = json.dumps(list(character_options())).encode("utf-8")
        send_content(request, "application/json; charset=utf-8", BytesIO(content), len(content))
    else:
        parts = resource.split("/")
        image = None
        if len(parts) == 3 and parts[0] == "characters" and parts[2] in ("original", *FIRST_IMAGES, *SECOND_IMAGES):
            name = parts[2]
            filenames = FIRST_IMAGES if name == "original" else (name,)
            if name in JPEG_ALIASES:
                filenames += tuple(alias for alias in JPEG_ALIASES if alias != name)
            image = character_image(parts[1], filenames)
        if image is None:
            request.send_error(404)
        else:
            params = parse_qs(query)
            first_pose = params.get("pose") == ["first"]
            strip_background = params.get("background") == ["remove"]
            if first_pose or strip_background:
                send_processed_image(request, image, first_pose=first_pose, strip_background=strip_background)
            else:
                send_file(request, image, IMAGE_EXTENSIONS[image.suffix[1:]])
    return True


class WorkshopPreview(BaseHTTPRequestHandler):
    """Loopback preview with no receiver, workflow or character data."""
    timeout = 10

    def do_GET(self):
        if not (serve_studio_asset(self) or serve_bead_workshop(self, preview=True)):
            self.send_error(404)

    def log_message(self, format, *args):
        pass  # Paths can contain local identifiers.


if __name__ == "__main__":
    with ThreadingHTTPServer(("127.0.0.1", 0), WorkshopPreview) as server:
        print(f"YWYG · http://127.0.0.1:{server.server_port}{PREFIX}/", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
