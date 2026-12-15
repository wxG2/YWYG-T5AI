import argparse
from collections import deque
from contextlib import nullcontext
from dataclasses import dataclass, replace
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from importlib.util import find_spec
from io import BytesIO
import json
import os
from pathlib import Path
from queue import Queue
import re
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
from threading import Lock, Thread
import time
from zlib import compress, crc32

from host import chat_bridge
from bead_workshop import serve_bead_workshop
from host.local_web import is_local_browser, send_content, send_file, serve_studio_asset
from host.world_web import SYNC_PATH, WorldMirror, receive_world, serve_world
from host.character_store import (
    CHARACTER_DIR,
    MAX_CHARACTER_JSON_BYTES,
    find_character_json,
    is_valid_character_id,
    make_character_id,
    save_character_bundle,
    validate_character_json,
)


ROOT = Path(__file__).resolve().parent
HOST_DIR = ROOT / "host"

# Set to True and restart the Mac receiver to enable World sync and the browser view.
ENABLE_WEB_WORLD = True

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PORTRAIT_MAX_BYTES = 36 * 1024
RECENT_MATERIALS_LIMIT = 10
RECENT_MATERIALS_MAX_BYTES = 20 * 1024
PHOTO_MAX_BYTES = 4 * 1024 * 1024
IMPORT_LIMIT = 8
UPLOAD_PAGE = "/photo-to-world/"
UPLOAD_JOBS = UPLOAD_PAGE + "jobs"
UPLOAD_ASSET_DIR = HOST_DIR / "photo_to_world"
UPLOAD_ASSETS = {
    UPLOAD_PAGE: ("index.html", "text/html; charset=utf-8"),
    UPLOAD_PAGE + "style.css": ("style.css", "text/css; charset=utf-8"),
    UPLOAD_PAGE + "upload.mjs": ("upload.mjs", "text/javascript; charset=utf-8"),
}
CHARACTER_TIMESTAMP = re.compile(r"_(\d{12})(?:_(\d{1,2}))?$")


@dataclass(frozen=True)
class ImageJob:
    state: str
    updated_at: float
    payload: tuple[str, bytes] | None = None
    character_id: str | None = None
    browser: bool = False
    delivered: bool = False


def compact_card_profile(path, character_id):
    with path.open("rb") as file:
        settings = validate_character_json(file.read(MAX_CHARACTER_JSON_BYTES + 1).decode("utf-8"))

    def display_field(key, limit):
        value = settings.get(key)
        if isinstance(value, list):
            value = "、".join(item.strip() for item in value if isinstance(item, str) and item.strip())
        return chat_bridge.card_text(value, limit)

    profile = {
        "name": chat_bridge.card_text(settings.get("name"), 128, character_id),
        "first_greeting": chat_bridge.card_text(settings.get("first_greeting"), 1024),
        "species": display_field("species", 128),
        "personality": display_field("personality", 384),
        "backstory": next((text for key in ("backstory", "background", "description")
                           if (text := display_field(key, 1024))), ""),
    }
    # The five fields are bounded in UTF-8 bytes. Remove control characters
    # that would take six bytes each after JSON escaping.
    profile = {key: "".join(c if ord(c) >= 32 or c in "\n\r\t" else " " for c in text)
               for key, text in profile.items() if text}
    data = json.dumps(profile, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    return compress(data + b"\0", level=9)


def recent_materials(directory, *, include_profiles=False):
    """Pack the newest ready pairs of indexed PNGs and optional display profiles."""
    from PIL import Image
    from host.prepare_sprite import encode_indexed_png

    candidates = []
    for bundle in directory.iterdir() if directory.is_dir() else ():
        stamp = CHARACTER_TIMESTAMP.search(bundle.name)
        settings = bundle / "character.json"
        if (not stamp or not is_valid_character_id(bundle.name) or bundle.is_symlink() or
                settings.is_symlink() or not settings.is_file()):
            continue
        try:
            candidates.append((stamp[1], settings.stat().st_mtime_ns, int(stamp[2] or 0), bundle))
        except OSError:
            continue

    packet = bytearray(b"YWM2\0" if include_profiles else b"YWM1\0")
    for _, _, _, bundle in sorted(candidates, reverse=True):
        paths = (bundle / "sprite.png", bundle / "portrait.png")
        allowed = (((32, 32), (64, 32), (64, 64)), ((64, 64), (64, 128)))
        images = []
        dimensions = []
        try:
            for path, sizes in zip(paths, allowed):
                if path.is_symlink() or not 33 <= path.stat().st_size <= PORTRAIT_MAX_BYTES:
                    break
                with Image.open(path, formats=["PNG"]) as image:
                    if image.size not in sizes or image.n_frames != 1:
                        break
                    rgba = image.convert("RGBA")
                    if not rgba.getchannel("A").getbbox():
                        break
                    dimensions.append(image.size)
                    images.append(encode_indexed_png(rgba))
        except (OSError, ValueError, Image.DecompressionBombError):
            continue
        if len(images) != 2 or any(image is None for image in images):
            continue
        if (dimensions[0] == (64, 32)) != (dimensions[1] == (64, 128)):
            continue
        sprite, portrait = images
        entry = struct.pack("<33sHH", bundle.name.encode("ascii"), len(sprite), len(portrait))
        profile = b""
        if include_profiles:
            try:
                profile = compact_card_profile(bundle / "character.json", bundle.name)
            except (OSError, ValueError, RecursionError):
                continue
            entry += struct.pack("<H", len(profile))
        if len(packet) + len(entry) + len(sprite) + len(portrait) + len(profile) > RECENT_MATERIALS_MAX_BYTES:
            break
        packet.extend(entry + sprite + portrait + profile)
        packet[4] += 1
        if packet[4] == RECENT_MATERIALS_LIMIT:
            break
    return bytes(packet)


def is_hex_id(value):
    return len(value) == 32 and all(c in "0123456789abcdef" for c in value)


def save_photo_file(path, data):
    """Commit a complete file and its directory entry before acknowledging it."""
    temp_path = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".incoming-", delete=False) as output:
            temp_path = Path(output.name)
            output.write(data)
            output.flush()
            os.fsync(output.fileno())
        os.replace(temp_path, path)
        directory = os.open(path.parent, os.O_RDONLY)
        try:
            os.fsync(directory)
        finally:
            os.close(directory)
    finally:
        if temp_path is not None:
            temp_path.unlink(missing_ok=True)


def device_image(source, tempdir):
    with source.open("rb") as image:
        is_png = image.read(8) == PNG_SIGNATURE
    has_alpha = is_png and "hasAlpha: yes" in subprocess.check_output(
        ["/usr/bin/sips", "-g", "hasAlpha", str(source)], text=True
    )
    image_format = "png" if has_alpha else "jpeg"
    converted = tempdir / f"device.{image_format}"
    subprocess.run(
        ["/usr/bin/sips", "-s", "format", image_format, "-Z", "64" if has_alpha else "480",
         str(source), "--out", str(converted)], check=True, stdout=subprocess.DEVNULL,
    )
    data = converted.read_bytes()
    if has_alpha:
        # The original retains its metadata. The device needs only the data and transparency chunks.
        kept = bytearray(PNG_SIGNATURE)
        offset = len(PNG_SIGNATURE)
        while offset + 12 <= len(data):
            length = int.from_bytes(data[offset:offset + 4], "big")
            kind = data[offset + 4:offset + 8]
            end = offset + 12 + length
            if end > len(data):
                break
            if kind in {b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND"}:
                kept.extend(data[offset:end])
            if kind == b"IEND" and len(kept) <= 24 * 1024:
                return "image/png", bytes(kept)
            offset = end
        raise RuntimeError("Converted PNG is invalid or exceeds 24 KiB")

    if not 4 <= len(data) <= 256 * 1024 or not (
        data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9")
    ):
        raise RuntimeError("Converted JPEG is invalid or exceeds 256 KiB")
    return "image/jpeg", data


def prepare_device_sprite(source, tempdir, *, second_frame=None):
    sprite = tempdir / "sprite.png"
    command = [sys.executable, str(HOST_DIR / "prepare_sprite.py"), str(source), str(sprite)]
    if second_frame is None:
        subprocess.run(command, check=True)
    else:
        try:
            subprocess.run([*command, "--second-frame", str(second_frame)], check=True)
        except subprocess.CalledProcessError:
            print("Could not prepare a two-frame sprite; trying the first frame alone.", flush=True)
            subprocess.run(command, check=True)
    data = sprite.read_bytes()
    if (len(data) > 24 * 1024 or len(data) < 33 or
        not data.startswith(PNG_SIGNATURE) or data[12:16] != b"IHDR" or
        not 1 <= int.from_bytes(data[16:20], "big") <= 64 or
        not 1 <= int.from_bytes(data[20:24], "big") <= 64 or
        data[24:26] != b"\x08\x06"):
        raise RuntimeError("Prepared sprite is not a device-ready RGBA PNG")
    return data


def save_unbound_images(images):
    output_folder = ROOT / "generated"
    output_folder.mkdir(exist_ok=True)
    for image in images:
        destination = output_folder / image.name
        with destination.open("xb") as output, image.open("rb") as source:
            shutil.copyfileobj(source, output)
        print(f"Generated image saved: {destination}", flush=True)


def workflow_worker(server, port, prompt, region):
    queue = server.workflow_queue
    while True:
        filename, token = queue.get()
        try:
            print(f"Starting image workflow for {filename}", flush=True)
            with tempfile.TemporaryDirectory(prefix="ywyg-workflow-") as temp:
                tempdir = Path(temp)
                result = subprocess.run(
                    [sys.executable, str(HOST_DIR / "run_photo_workflow.py"),
                     "--port", port, "--image", str(filename),
                     "--prompt", prompt, "--region", region,
                     "--output-dir", str(tempdir)],
                    cwd=tempdir, check=False, timeout=240,
                )
                print(f"result: {result}", flush=True)
                images = sorted(tempdir.glob("workflow-image-*"))
                outputs = sorted(tempdir.glob("workflow-output-*.json"))
                if result.returncode:
                    raise RuntimeError(
                        f"Workflow client exited with code {result.returncode}; "
                        f"saved {len(images)} image file(s) in the temporary directory"
                    )
                if not images:
                    raise RuntimeError("Workflow client finished without saving any image files")
                try:
                    from host.sprite_preprocess import prepare_workflow_sheets

                    first = images[0]
                    second = images[1] if len(images) > 1 else None
                    assets = prepare_workflow_sheets(first, second)
                    if assets is None:
                        data, portrait = prepare_device_sprite(first, tempdir, second_frame=second), None
                    else:
                        data, portrait = assets
                except (ImportError, OSError, RuntimeError, ValueError, subprocess.SubprocessError):
                    save_unbound_images(images)
                    raise

                character_id = None
                if outputs:
                    try:
                        soul_text = outputs[0].read_bytes().decode("utf-8")
                        soul = validate_character_json(soul_text, require_name=True)
                        character_id = make_character_id(soul["name"], existing_dir=CHARACTER_DIR)
                        char_dir = save_character_bundle(
                            character_id, soul_text, data, images, character_dir=CHARACTER_DIR,
                            portrait_bytes=portrait,
                        )
                        print(f"Character committed: {character_id} -> {char_dir}", flush=True)
                    except (OSError, UnicodeError, ValueError, RuntimeError) as error:
                        character_id = None
                        print(f"Character binding skipped: {error}", flush=True)

                if character_id is None:
                    save_unbound_images(images)

                with server.state_lock:
                    job = server.jobs[token]
                    server.jobs[token] = replace(job, state="ready", updated_at=time.monotonic(),
                                                 payload=("image/png", data), character_id=character_id)
                    if job.browser:
                        server.imports.append(token)
                print(f"Sprite ready for device: image/png, {len(data)} bytes (character={character_id})", flush=True)
        except (ImportError, OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
            with server.state_lock:
                server.jobs[token] = replace(server.jobs[token], state="failed", updated_at=time.monotonic())
            print(f"Image workflow failed for {filename}: {error}", flush=True)
        finally:
            queue.task_done()


class PhotoReceiver(BaseHTTPRequestHandler):
    # Apply the timeout before reading the request line or headers.
    timeout = 30

    def log_message(self, format, *args):
        # Request paths contain bearer tokens; never write them to logs.
        pass

    def do_HEAD(self):
        if self.path != "/photo":
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("X-Photo-Protocol", "1")
        self.end_headers()

    def do_GET(self):
        if self.path == UPLOAD_PAGE.rstrip("/") or self.path.startswith(UPLOAD_PAGE):
            self.serve_upload_page()
            return
        if (serve_studio_asset(self) or serve_bead_workshop(self)
                or (self.server.world is not None and serve_world(self))):
            return
        if self.path.startswith("/portrait/"):
            self.send_portrait(self.path.removeprefix("/portrait/"))
            return
        if self.path.startswith("/materials/recent/"):
            self.send_recent_materials(self.path.removeprefix("/materials/recent/"))
            return
        if self.path == "/imports/next":
            with self.server.state_lock:
                token = self.server.imports[0] if self.server.imports else None
            if token is None:
                self.send_response(204)
            else:
                self.send_response(200)
                self.send_header("X-Result-Token", token)
            self.end_headers()
            return
        prefix = "/imports/ack/"
        if self.path.startswith(prefix):
            token = self.path[len(prefix):]
            if not is_hex_id(token):
                self.send_error(400)
                return
            with self.server.state_lock:
                imported = self.server.imports and self.server.imports[0] == token
                if imported:
                    self.server.imports.popleft()
                    self.server.import_jobs.pop(token, None)
                    job = self.server.jobs.get(token)
                    if job and job.browser:
                        self.server.jobs[token] = replace(job, delivered=True, updated_at=time.monotonic())
            if imported:
                print("Image imported into device album", flush=True)
            self.send_response(200)
            self.end_headers()
            return
        prefix = "/result/"
        token = self.path[len(prefix):] if self.path.startswith(prefix) else ""
        with self.server.state_lock:
            job = (self.server.jobs.get(token) or self.server.import_jobs.get(token)) if len(token) == 32 else None
        if job is None:
            self.send_error(404)
        elif job.state == "processing":
            self.send_response(202)
            self.end_headers()
        elif job.state == "failed":
            self.send_error(500, "Workflow failed")
        else:
            content_type, data = job.payload
            character_id = job.character_id
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            if character_id:
                self.send_header("X-Character-Id", character_id)
            try:
                self.end_headers()
                self.wfile.write(data)
            except OSError as error:
                print(f"Image result transfer interrupted: {error}", flush=True)
                return
            print(f"Image result sent: {content_type}, {len(data)} bytes (character={character_id})", flush=True)

    def serve_upload_page(self):
        if not is_local_browser(self):
            self.send_error(403)
            return
        if self.path == UPLOAD_PAGE.rstrip("/"):
            self.send_response(308)
            self.send_header("Location", UPLOAD_PAGE)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path in UPLOAD_ASSETS:
            name, content_type = UPLOAD_ASSETS[self.path]
            send_file(self, UPLOAD_ASSET_DIR / name, content_type)
            return
        if self.path == UPLOAD_PAGE + "status":
            status = {"workflowEnabled": self.server.workflow_queue is not None}
        elif self.path.startswith(UPLOAD_JOBS + "/"):
            token = self.path.removeprefix(UPLOAD_JOBS + "/")
            with self.server.state_lock:
                self.server.expire_jobs(time.monotonic())
                job = self.server.jobs.get(token)
            if job is None or not job.browser:
                self.send_error(404)
                return
            state = job.state
            if state == "ready":
                state = "delivered" if job.delivered else "waiting_for_t5"
            status = {"state": state, "characterId": job.character_id}
        else:
            self.send_error(404)
            return
        payload = json.dumps(status).encode("utf-8")
        send_content(self, "application/json; charset=utf-8", BytesIO(payload), len(payload))

    def send_recent_materials(self, revision):
        if self.headers.get("Origin") is not None or self.headers.get_all("X-YWYG-World") != ["1"]:
            self.send_error(403)
            return
        if not re.fullmatch(r"[0-9a-f]{8}", revision):
            self.send_error(404)
            return
        try:
            data = recent_materials(CHARACTER_DIR,
                                    include_profiles=self.headers.get_all("X-YWYG-Materials") == ["2"])
        except (ImportError, OSError):
            self.send_error(503)
            return
        if data[4] == 0 or revision == f"{crc32(data):08x}":
            self.send_response(304)
            self.end_headers()
            return
        send_content(self, "application/octet-stream", BytesIO(data), len(data))

    def send_portrait(self, character_id):
        if self.headers.get("Origin") is not None or self.headers.get_all("X-YWYG-World") != ["1"]:
            self.send_error(403)
            return
        if not is_valid_character_id(character_id):
            self.send_error(404)
            return
        bundle = CHARACTER_DIR / character_id
        path = bundle / "portrait.png"
        ready = bundle / "character.json"
        if bundle.is_symlink() or path.is_symlink() or ready.is_symlink() or not ready.is_file():
            self.send_error(404)
            return
        try:
            with path.open("rb") as source:
                data = source.read(PORTRAIT_MAX_BYTES + 1)
            if (not 33 <= len(data) <= PORTRAIT_MAX_BYTES or not data.startswith(PNG_SIGNATURE)
                    or data[12:16] != b"IHDR" or int.from_bytes(data[16:20], "big") != 64
                    or int.from_bytes(data[20:24], "big") not in (64, 128)):
                raise ValueError("Invalid portrait PNG")
            if data[25] != 3:
                try:
                    from PIL import Image
                    from host.prepare_sprite import encode_portrait_png
                except ImportError:
                    pass
                else:
                    with Image.open(BytesIO(data)) as portrait:
                        compact = encode_portrait_png(portrait)
                    if len(compact) < len(data):
                        data = compact
        except (OSError, ValueError):
            self.send_error(404)
            return
        send_content(self, "image/png", BytesIO(data), len(data))

    def receive_import(self, length):
        if self.client_address[0] != "127.0.0.1":
            self.send_error(403)
            return
        content_type = self.headers.get("Content-Type")
        limit = 24 * 1024 if content_type == "image/png" else 256 * 1024
        if content_type not in ("image/png", "image/jpeg") or not 4 <= length <= limit:
            self.send_error(400, "Invalid device image")
            return
        data = self.rfile.read(length)
        valid = (data.startswith(PNG_SIGNATURE) if content_type == "image/png" else
                 data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9"))
        if len(data) != length or not valid:
            self.send_error(400, "Incomplete device image")
            return
        character_id = self.headers.get("X-Character-Id")
        if character_id is not None and (not is_valid_character_id(character_id) or
                                         not find_character_json(CHARACTER_DIR, character_id).is_file()):
            self.send_error(400, "Unknown character ID")
            return
        token = secrets.token_hex(16)
        with self.server.state_lock:
            queued = not self.server.import_queue_full()
            if queued:
                self.server.import_jobs[token] = ImageJob("ready", time.monotonic(), (content_type, data), character_id)
                self.server.imports.append(token)
        if not queued:
            self.send_error(503, "Import queue is full")
            return
        self.send_response(202)
        self.end_headers()
        print(f"Image queued for device album ({len(data)} bytes)", flush=True)

    def accept_photo(self, data, photo_id, *, browser=False):
        folder = ROOT / "photos"
        folder.mkdir(exist_ok=True)
        with self.server.state_lock:
            now = time.monotonic()
            self.server.expire_jobs(now)
            queue = self.server.workflow_queue
            if browser and queue is None:
                return 503, None
            receipt = None
            if photo_id is not None:
                source = "web" if browser else "photo"
                filename = folder / f"{source}-{photo_id}.jpg"
                receipt = filename.with_suffix(".receipt")
                if filename.exists():
                    if filename.read_bytes() != data:
                        return 409, None
                    if receipt.exists():
                        token = receipt.read_text(encoding="ascii").strip()
                        if token != "-" and not is_hex_id(token):
                            raise ValueError("Invalid photo receipt")
                        if browser and token not in self.server.jobs:
                            return 410, None
                        return 200, None if token == "-" else token
                else:
                    # A receipt also guards against re-running a workflow if its JPEG was removed.
                    if receipt.exists():
                        return 409, None
                    if browser and (len(self.server.jobs) >= 64 or queue.full() or self.server.import_queue_full()):
                        return 503, None
                    save_photo_file(filename, data)
            else:
                filename = folder / (datetime.now().strftime("%Y%m%d_%H%M%S_%f") + ".jpg")
                with filename.open("xb") as photo:
                    photo.write(data)

            token = None
            if queue is not None:
                if len(self.server.jobs) >= 64 or queue.full():
                    print(f"Image workflow queue full; photo saved: {filename}", flush=True)
                    return 503, None
                token = secrets.token_hex(16)
            if receipt is not None:
                save_photo_file(receipt, ((token or "-") + "\n").encode("ascii"))
            if token is not None:
                # All producers hold state_lock. The worker can only free queue slots.
                self.server.jobs[token] = ImageJob("processing", now, browser=browser)
                queue.put_nowait((filename, token))
                print(f"Queued image workflow for {filename}", flush=True)
            else:
                print(f"Saved {filename} ({len(data)} bytes)", flush=True)
            return 200, token

    def do_POST(self):
        if self.path == SYNC_PATH:
            if self.server.world is not None:
                receive_world(self)
            else:
                # The device keeps sending sync requests while Web World is off on the Mac.
                try:
                    self.send_response(410)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                except ConnectionError:
                    pass
            return
        browser = self.path == UPLOAD_JOBS
        if browser and (
            not is_local_browser(self)
            or self.headers.get_all("Origin") != ["http://" + self.headers["Host"]]
            or self.headers.get_all("Content-Type") != ["image/jpeg"]
        ):
            self.send_error(403)
            return
        if browser and self.server.workflow_queue is None:
            self.send_error(503, "Image workflow is disabled")
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if self.path == "/imports":
                self.receive_import(length)
                return
            if (not browser and self.path != "/photo") or not 0 < length <= PHOTO_MAX_BYTES:
                self.send_error(400)
                return
            ids = self.headers.get_all("X-Photo-Id", [])
            if (ids or browser) and (len(ids) != 1 or not is_hex_id(ids[0])):
                self.send_error(400, "Invalid photo ID")
                return
            photo_id = ids[0] if ids else None
            data = self.rfile.read(length)
            if len(data) != length or not (data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9")):
                self.send_error(400, "Incomplete JPEG")
                return
            if browser:
                from PIL import Image

                try:
                    with Image.open(BytesIO(data), formats=("JPEG",)) as image:
                        if max(image.size) > 1600:
                            self.send_error(400, "JPEG dimensions exceed browser upload limit")
                            return
                        image.load()
                except (OSError, Image.DecompressionBombError):
                    self.send_error(400, "Invalid JPEG")
                    return
            status, token = self.accept_photo(data, photo_id, browser=browser)
            if status != 200:
                self.send_error(status)
                return
        except (OSError, ValueError) as error:
            print(f"Photo receive failed: {error}", flush=True)
            self.send_error(500)
            return

        try:
            self.send_response(status)
            if photo_id is not None:
                self.send_header("X-Photo-Id", photo_id)
            if token:
                self.send_header("X-Result-Token", token)
            self.end_headers()
        except OSError as error:
            print(f"Photo acknowledgement interrupted: {error}", flush=True)


class PhotoServer(ThreadingHTTPServer):
    def __init__(self, address, bind_and_activate=True):
        self.state_lock = Lock()
        self.world = WorldMirror() if ENABLE_WEB_WORLD else None
        self.workflow_queue = None
        self.jobs = {}
        self.imports = deque()
        self.import_jobs = {}
        super().__init__(address, PhotoReceiver, bind_and_activate)

    # Call while holding state_lock. A browser job reserves an import slot
    # before invoking the cloud, then transfers that reservation to the FIFO.
    def import_queue_full(self):
        generating = sum(job.browser and job.state == "processing" for job in self.jobs.values())
        return len(self.imports) + generating >= IMPORT_LIMIT

    def expire_jobs(self, now):
        for token, job in list(self.jobs.items()):
            awaiting_device = job.browser and job.state == "ready" and not job.delivered
            if not awaiting_device and job.state != "processing" and now - job.updated_at > 900:
                del self.jobs[token]


def main():
    parser = argparse.ArgumentParser(description="Receive photos from the camera.")
    parser.add_argument("--workflow-port", help="T5 USB serial port; enables automatic image generation")
    parser.add_argument("--chat", action="store_true", help="also serve character chat; requires --workflow-port")
    parser.add_argument("--workflow-logs", action="store_true", help="show chat diagnostics and conversation output")
    parser.add_argument("--prompt", default="go")
    parser.add_argument("--region", default="AY", help="Device region (default AY)")
    args = parser.parse_args()
    if args.chat and not args.workflow_port:
        parser.error("--chat requires --workflow-port")
    if args.workflow_logs and not args.chat:
        parser.error("--workflow-logs requires --chat")
    if args.workflow_port:
        missing = [name for name in ("PIL", "serial", "pypinyin", "unfake") if find_spec(name) is None]
        if missing:
            parser.error("Missing automatic workflow dependencies: " + ", ".join(missing) +
                         "; install them with: python -m pip install Pillow pyserial pypinyin unfake==1.0.7")

    chat = (chat_bridge.open_chat_server("0.0.0.0", chat_bridge.DEFAULT_PORT, args.workflow_port)
            if args.chat else nullcontext((None, None)))
    try:
        # Finish chat's serial handshake before photo jobs can open the same port.
        with PhotoServer(("0.0.0.0", 8080)) as server, chat as (chat_server, workflow_env):
            if args.workflow_port:
                server.workflow_queue = Queue(maxsize=8)
                Thread(target=workflow_worker, args=(server, args.workflow_port, args.prompt, args.region),
                       daemon=True).start()
                print("Automatic image workflow enabled. Each received photo triggers a cloud request.", flush=True)
            print(f"Waiting for photos on port 8080; saving to {ROOT / 'photos'}", flush=True)
            print(f"YWYG 照片生图：http://127.0.0.1:8080{UPLOAD_PAGE}", flush=True)
            if server.world is not None:
                print("YWYG World：http://127.0.0.1:8080/world/", flush=True)
            print("YWYG 拼豆工坊：http://127.0.0.1:8080/bead-workshop/", flush=True)
            if chat_server is None:
                server.serve_forever()
            else:
                Thread(target=server.serve_forever, daemon=True).start()
                try:
                    chat_bridge.serve_chat(chat_server, args.region, workflow_env, args.workflow_logs)
                finally:
                    server.shutdown()
    except KeyboardInterrupt:
        return 0
    except (OSError, ValueError) as error:
        print(f"Cannot start services: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
