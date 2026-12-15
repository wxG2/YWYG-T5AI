"""Shared helpers for per-character IDs and directory-backed storage."""

from datetime import datetime
import json
from pathlib import Path
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
CHARACTER_DIR = ROOT / "generated" / "characters"
CHARACTER_ID_MAX_LEN = 32
CHARACTER_ID_RE = re.compile(r"^[a-z0-9_]{1,32}$")
MAX_CHARACTER_JSON_BYTES = 12000


def is_valid_character_id(character_id: object) -> bool:
    """Return True when character_id is a safe 1..32 char [a-z0-9_] identifier."""
    return isinstance(character_id, str) and CHARACTER_ID_RE.fullmatch(character_id) is not None


def character_json_path(character_dir: Path, character_id: str) -> Path:
    """Return the character setting JSON path inside the character's directory."""
    return character_dir / character_id / "character.json"


def find_character_json(character_dir: Path, character_id: str) -> Path:
    path = character_json_path(character_dir, character_id)
    if re.fullmatch(r"[0-9a-f]{32}", character_id) and not path.exists():
        # Older World saves still reference the original flat character files.
        return character_dir / f"{character_id}.json"
    return path


def validate_character_json(raw_text: str, require_name: bool = False) -> dict:
    """Validate character JSON string constraints and return the parsed object."""
    if "\0" in raw_text or len(raw_text.encode("utf-8")) > MAX_CHARACTER_JSON_BYTES:
        raise ValueError(f"expected a JSON object of at most {MAX_CHARACTER_JSON_BYTES} bytes without NUL")
    parsed = json.loads(raw_text)
    if not isinstance(parsed, dict):
        raise ValueError("character JSON must be an object")
    if require_name:
        name = parsed.get("name")
        if not isinstance(name, str) or not name.strip():
            raise ValueError("character JSON requires a nonempty string 'name'")
    return parsed


def _pinyin_slug(name: str) -> str:
    try:
        from pypinyin import lazy_pinyin
    except ImportError as error:
        raise RuntimeError("Creating character IDs requires pypinyin; run python -m pip install pypinyin") from error
    raw = "".join(lazy_pinyin(name or "role"))
    slug = re.sub(r"[^a-z0-9]+", "", raw.lower())
    return slug or "role"


def make_character_id(name: str, now: datetime | None = None,
                      existing_dir: Path | None = None) -> str:
    """Generate <pinyin>_<YYYYMMDDHHmm> capped to 32 ASCII [a-z0-9_] chars."""
    ts = (now or datetime.now()).strftime("%Y%m%d%H%M")
    slug = _pinyin_slug(name)
    max_slug_len = CHARACTER_ID_MAX_LEN - 1 - len(ts)
    candidate = f"{slug[:max_slug_len]}_{ts}"
    if existing_dir is None or not (existing_dir / candidate).exists():
        return candidate
    for idx in range(1, 100):
        suffix = f"_{ts}_{idx}"
        deduped = f"{slug[:CHARACTER_ID_MAX_LEN - len(suffix)]}{suffix}"
        if not (existing_dir / deduped).exists():
            return deduped
    raise RuntimeError(f"Too many character ID collisions for {candidate}")


def save_character_bundle(
    character_id: str,
    character_json_text: str,
    sprite_bytes: bytes,
    source_images: list[Path],
    character_dir: Path = CHARACTER_DIR,
    *,
    portrait_bytes: bytes | None = None,
) -> Path:
    """Populate a new character directory and publish its settings last."""
    if not is_valid_character_id(character_id):
        raise ValueError(f"invalid character ID: {character_id!r}")
    dest = character_dir / character_id
    dest.mkdir(parents=True, exist_ok=False)
    try:
        for index, image_path in enumerate(source_images, start=1):
            suffix = image_path.suffix.lower() or ".bin"
            target = dest / f"image_{index}{suffix}"
            with target.open("xb") as out, image_path.open("rb") as src:
                shutil.copyfileobj(src, out)

        (dest / "sprite.png").write_bytes(sprite_bytes)
        if portrait_bytes is not None:
            (dest / "portrait.png").write_bytes(portrait_bytes)
        (dest / "history.json").write_text("[]\n", encoding="utf-8")
        # Write character.json last as the ready marker for readers.
        settings = dest / ".character.json.tmp"
        settings.write_bytes(character_json_text.encode("utf-8"))
        settings.rename(dest / "character.json")
    except Exception:
        shutil.rmtree(dest, ignore_errors=True)
        raise
    return dest
