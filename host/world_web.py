"""Read-only Mac mirror of the T5 World, served by the photo receiver."""

from base64 import b64encode
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
from struct import Struct
from threading import Lock
from time import monotonic

from host.character_store import (
    CHARACTER_DIR, MAX_CHARACTER_JSON_BYTES, find_character_json,
    is_valid_character_id, validate_character_json,
)
from host.local_web import is_local_browser, send_content, send_file


PREFIX = "/world"
SYNC_PATH = PREFIX + "/sync"
ASSET_DIR = Path(__file__).resolve().parent / "world"
SCRIPT = "text/javascript; charset=utf-8"
FILES = {
    "": ("index.html", "text/html; charset=utf-8"),
    "style.css": ("style.css", "text/css; charset=utf-8"),
    "world.mjs": ("world.mjs", SCRIPT),
    "diorama.mjs": ("diorama.mjs", SCRIPT),
    "three.module.min.js": ("node_modules/three/build/three.module.min.js", SCRIPT),
    "three.core.min.js": ("node_modules/three/build/three.core.min.js", SCRIPT),
}
COLS, ROWS, EDGE = 15, 10, 32
CELL_COUNT = COLS * ROWS
SLOT_COUNT = 16
FRAME_BYTES = EDGE * EDGE * 4
DIRECTIONS = 4
ID_BYTES = 33
HEADER = Struct("<4sIBBBBB")
LAYOUT_BYTES = HEADER.size + CELL_COUNT * 2 + DIRECTIONS * FRAME_BYTES
MAX_BYTES = LAYOUT_BYTES + SLOT_COUNT * (1 + ID_BYTES + 2 * FRAME_BYTES)
ONLINE_SECONDS = 8
CARD_FIELDS = (
    "name", "first_greeting", "species", "birth_time", "origin", "appearance", "personality",
    "likes", "dislikes", "habits", "dream", "backstory", "speaking_style", "description", "background",
)


def wire_header(data):
    magic, revision, cols, rows, edge, cell, facing = HEADER.unpack_from(data)
    if (magic, cols, rows, edge) != (b"YWG1", COLS, ROWS, EDGE) or cell >= CELL_COUNT or facing >= DIRECTIONS:
        raise ValueError("Invalid world header")
    return revision, cell, facing


def sprite_frame(data):
    return b64encode(data).decode("ascii")


def wire_layout(data):
    if len(data) < LAYOUT_BYTES:
        raise ValueError("Incomplete world layout")
    terrain = data[HEADER.size:HEADER.size + CELL_COUNT].decode("ascii")
    cells = list(data[HEADER.size + CELL_COUNT:HEADER.size + CELL_COUNT * 2])
    if (set(terrain) - set(".pHFTW") or max(cells) > SLOT_COUNT
            or any(slot and tile != "." for slot, tile in zip(cells, terrain))):
        raise ValueError("Invalid terrain or placement")
    player = [sprite_frame(data[start:start + FRAME_BYTES])
              for start in range(LAYOUT_BYTES - DIRECTIONS * FRAME_BYTES, LAYOUT_BYTES, FRAME_BYTES)]
    assets = {}
    offset = LAYOUT_BYTES
    for slot in sorted(set(cells) - {0}):
        if offset + 1 + ID_BYTES > len(data):
            raise ValueError("Incomplete asset")
        count = data[offset]
        identity = data[offset + 1:offset + 1 + ID_BYTES]
        character = identity.rstrip(b"\0").decode("ascii")
        offset += 1 + ID_BYTES
        end = offset + count * FRAME_BYTES
        if count not in (1, 2) or end > len(data) or identity[-1] or (
                character and not is_valid_character_id(character)):
            raise ValueError("Invalid asset")
        assets[slot] = {"character": character,
                        "frames": [sprite_frame(data[start:start + FRAME_BYTES])
                                   for start in range(offset, end, FRAME_BYTES)]}
        offset = end
    if offset != len(data):
        raise ValueError("Unexpected world data")
    return {"cols": COLS, "rows": ROWS, "edge": EDGE, "terrain": terrain,
            "cells": cells, "player": player, "assets": assets}


class WorldMirror:
    def __init__(self):
        self.lock = Lock()
        self.snapshot = None
        self.revision = None
        self.layout_key = None
        self.pose = None
        self.seen_at = 0

    def receive(self, data):
        revision, cell, facing = wire_header(data)
        layout = wire_layout(data) if len(data) > HEADER.size else None
        if layout is not None:
            # Pose changes independently of the layout and textures.
            key = sha256(data[:HEADER.size - 2] + data[HEADER.size:]).hexdigest()
        with self.lock:
            if layout is None and self.revision != revision:
                return 409  # Ask for a full snapshot after a restart or missed edit.
            current = layout if layout is not None else self.snapshot
            if current["cells"][cell] or current["terrain"][cell] not in ".p":
                raise ValueError("Invalid player location")
            if layout is not None:
                self.snapshot = layout
                self.layout_key = key
                self.revision = revision
            self.pose = {"cell": cell, "facing": facing}
            self.seen_at = monotonic()
        return 204

    def state(self, known_layout):
        with self.lock:
            if self.snapshot is None:
                return {"online": False}
            state = {"online": monotonic() - self.seen_at < ONLINE_SECONDS,
                     "layout": self.layout_key, "pose": self.pose}
            if known_layout != self.layout_key:
                state["map"] = self.snapshot
            return state

    def has_character(self, character_id):
        with self.lock:
            return self.snapshot is not None and any(
                asset["character"] == character_id for asset in self.snapshot["assets"].values())


def receive_world(request):
    if request.headers.get("Origin") is not None or request.headers.get_all("X-YWYG-World") != ["1"]:
        request.send_error(403)
        return
    try:
        lengths = request.headers.get_all("Content-Length", [])
        if request.headers.get("Transfer-Encoding") or len(lengths) != 1:
            raise ValueError("Expected a fixed-length snapshot")
        length = int(lengths[0])
        if request.headers.get("Content-Type") != "application/octet-stream" or not HEADER.size <= length <= MAX_BYTES:
            raise ValueError("Invalid world body")
        data = request.rfile.read(length)
        if len(data) != length:
            raise ValueError("Incomplete world body")
        status = request.server.world.receive(data)
    except (OSError, ValueError):
        request.send_error(400)
        return
    request.send_response(status)
    request.end_headers()


def send_json(request, payload):
    body = json.dumps(payload, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")
    send_content(request, "application/json; charset=utf-8", BytesIO(body), len(body))


def send_character(request, character_id):
    if not is_valid_character_id(character_id) or not request.server.world.has_character(character_id):
        request.send_error(404)
        return
    path = find_character_json(CHARACTER_DIR, character_id)
    try:
        if path.is_symlink() or path.parent.is_symlink():
            raise ValueError("Invalid character path")
        with path.open("rb") as source:
            raw = source.read(MAX_CHARACTER_JSON_BYTES + 1)
        if len(raw) > MAX_CHARACTER_JSON_BYTES:
            raise ValueError("Oversized character record")
        card = validate_character_json(raw.decode("utf-8"))
        # Character cards only expose display fields. History and system prompts stay in the bridge.
        payload = {}
        for field in CARD_FIELDS:
            value = card.get(field)
            if field != "name" and isinstance(value, list):
                value = " · ".join(item for item in value if isinstance(item, str) and item.strip())
            if isinstance(value, str) and value.strip() and "\0" not in value:
                payload[field] = value
        send_json(request, payload)
    except (OSError, ValueError):
        request.send_error(404)


def serve_world(request):
    path, _, query = request.path.partition("?")
    if path != PREFIX and not path.startswith(PREFIX + "/"):
        return False
    if not is_local_browser(request):
        request.send_error(403)
    elif path == PREFIX:
        request.send_response(308)
        request.send_header("Location", PREFIX + "/")
        request.send_header("Content-Length", "0")
        request.end_headers()
    else:
        resource = path[len(PREFIX) + 1:]
        if resource in FILES:
            name, content_type = FILES[resource]
            send_file(request, ASSET_DIR / name, content_type)
        elif resource == "state":
            send_json(request, request.server.world.state(query.removeprefix("layout=")))
        elif resource.startswith("character/"):
            send_character(request, resource.removeprefix("character/"))
        else:
            request.send_error(404)
    return True
