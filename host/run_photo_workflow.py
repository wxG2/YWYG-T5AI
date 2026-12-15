#!/usr/bin/env python3
"""Send a local photo to the product's Agent using a connected T5."""

import argparse
import json
import os
from pathlib import Path
import sys
import time

import serial


ROOT = Path(__file__).resolve().parents[1]
DEMO = ROOT / "host" / "workflow_client" / "build" / "workflow_variables_demo"
PREFIX = b"YWYG_CREDENTIALS:"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="T5 USB serial port")
    parser.add_argument("--image", type=Path, help="JPEG photo")
    parser.add_argument("--prompt", default="go")
    parser.add_argument("--soul-prompt", help="Run one chat with the given soul prompt, can't use with --case")
    parser.add_argument("--character-bg", type=Path, help="Character JSON file for the CHARACTER_BG input")
    parser.add_argument("--region", default="AY", help="Device region (default AY)")
    parser.add_argument("--output-dir", type=Path, default=ROOT / "generated",
                        help="Directory for generated images (default: YWYG/generated)")
    parser.add_argument("--case", nargs=2, metavar=("ACTION", "COUNT"), help="Workflow custom input values")
    args = parser.parse_args()

    if not DEMO.is_file():
        parser.error(f"Workflow demo is missing: {DEMO}")
    if args.character_bg and (args.soul_prompt or args.case):
        parser.error("--character-bg cannot be combined with --soul-prompt or --case")
    if not args.image and not (args.character_bg or args.soul_prompt):
        parser.error("--image is required unless a character background is supplied")
    if args.image and not args.image.is_file():
        parser.error(f"Photo does not exist: {args.image}")
    image_path = args.image.resolve() if args.image else None
    character_bg = None
    if args.character_bg:
        try:
            character_bg = args.character_bg.read_text(encoding="utf-8")
            if not isinstance(json.loads(character_bg), dict) or "\0" in character_bg:
                raise ValueError("expected a JSON object without NUL bytes")
        except (OSError, UnicodeError, ValueError) as error:
            parser.error(f"Cannot read character JSON: {error}")

    output_dir = args.output_dir.resolve()
    try:
        output_dir.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        parser.error(f"Cannot create output directory {output_dir}: {error}")
    if not output_dir.is_dir():
        parser.error(f"Output path is not a directory: {output_dir}")

    try:
        port = serial.Serial(port=None, baudrate=115200, timeout=0.5, exclusive=True)
        port.dtr = False
        port.rts = False
        port.port = args.port
        port.open()
        try:
            port.reset_input_buffer()
            port.write(b"ywyg_credentials\r\n")
            deadline = time.monotonic() + 10
            received = b""
            credentials = None
            while time.monotonic() < deadline:
                received += port.read(1024)
                while b"\n" in received:
                    line, received = received.split(b"\n", 1)
                    if b"YWYG_CREDENTIALS_UNAVAILABLE" in line:
                        raise RuntimeError("T5 is not activated")
                    if PREFIX in line:
                        credentials = json.loads(line.split(PREFIX, 1)[1].strip())
                        break
                if credentials is not None:
                    break
                received = received[-8192:]
            if credentials is None:
                raise RuntimeError("No credentials received. Check the port and debug firmware.")
        finally:
            port.close()
        env = os.environ.copy()
        for variable, key in (("TUYA_DEVICE_ID", "devid"),
                              ("TUYA_SECRET_KEY", "secret_key"),
                              ("TUYA_LOCAL_KEY", "local_key")):
            value = credentials.get(key)
            if not isinstance(value, str) or not value:
                raise RuntimeError("T5 returned incomplete credentials")
            env[variable] = value
        command = [str(DEMO), "--text", args.prompt, "--region", args.region, "--timeout", "180"]
        if image_path:
            command.extend(["--image", str(image_path)])
        if character_bg is not None or args.soul_prompt:
            command.extend(["--soul-prompt", character_bg if character_bg is not None else args.soul_prompt])
        if args.case:
            command.extend(["--case", *args.case])
        print(f"[Device ID] {credentials['devid']}", flush=True)
        os.chdir(output_dir)
        os.execve(DEMO, command, env)
    except (OSError, ValueError, RuntimeError, serial.SerialException) as error:
        print(f"Cannot start workflow: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
