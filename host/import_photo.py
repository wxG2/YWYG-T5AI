#!/usr/bin/env python3
"""Queue local images for the T5 album using the running photo receiver."""

import argparse
from http.client import HTTPConnection, HTTPException
from pathlib import Path
import sys
import subprocess
import tempfile

from host.character_store import (
    CHARACTER_DIR,
    make_character_id,
    save_character_bundle,
    validate_character_json,
)
from receive_photo import device_image, prepare_device_sprite


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", nargs="+", type=Path, help="Local images to import")
    parser.add_argument("--character-bg", type=Path, help="Bind one image to this character JSON")
    args = parser.parse_args()
    if args.character_bg and len(args.images) != 1:
        parser.error("--character-bg requires exactly one image")
    background = None
    character_obj = None
    if args.character_bg:
        try:
            background = args.character_bg.read_bytes().decode("utf-8")
            character_obj = validate_character_json(background)
        except (OSError, UnicodeError, ValueError) as error:
            print(f"Cannot register character: {error}", file=sys.stderr)
            return 1

    for image in args.images:
        if not image.is_file():
            print(f"Image not found: {image}", file=sys.stderr)
            return 1
        try:
            with tempfile.TemporaryDirectory(prefix="ywyg-import-") as temp:
                if background is None:
                    content_type, data = device_image(image, Path(temp))
                else:
                    content_type, data = "image/png", prepare_device_sprite(image, Path(temp))
            character_id = None
            if background is not None:
                raw_name = character_obj.get("name")
                name = raw_name if isinstance(raw_name, str) and raw_name.strip() else image.stem
                character_id = make_character_id(name, existing_dir=CHARACTER_DIR)
                save_character_bundle(
                    character_id,
                    background,
                    data,
                    [image],
                    character_dir=CHARACTER_DIR,
                )
                print(f"Character ID: {character_id}")
            connection = HTTPConnection("127.0.0.1", 8080, timeout=30)
            try:
                headers = {"Content-Type": content_type}
                if character_id:
                    headers["X-Character-Id"] = character_id
                connection.request("POST", "/imports", body=data, headers=headers)
                response = connection.getresponse()
                response.read()
                if response.status != 202:
                    raise RuntimeError(f"Receiver returned HTTP {response.status}: {response.reason}")
            finally:
                connection.close()
            print(f"Queued: {image} ({content_type}, {len(data)} bytes)")
        except (OSError, RuntimeError, HTTPException, subprocess.SubprocessError) as error:
            print(f"Could not queue {image}: {error}", file=sys.stderr)
            return 1

    print("The receiver reports when the T5 saves each image.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
