from contextlib import closing
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
from http.client import HTTPConnection
from io import BytesIO
import json
from pathlib import Path
from queue import Queue
import socket
from struct import unpack_from
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from zlib import crc32, decompress

from PIL import Image

import character_store
import import_photo
from prepare_sprite import encode_portrait_png, prepare_sprite_sheet
import receive_photo


class Stage1BindingTest(unittest.TestCase):
    def test_chat_requires_workflow_port(self):
        script = Path(receive_photo.__file__)
        result = subprocess.run([sys.executable, str(script), "--chat"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn("--chat requires --workflow-port", result.stderr)

    def test_make_character_id_uses_pinyin_timestamp_and_dedupes(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            now = datetime(2026, 11, 26, 20, 15)
            cid = character_store.make_character_id("绒果", now=now, existing_dir=base)
            self.assertEqual(cid, "rongguo_202611262015")
            (base / cid).mkdir()
            self.assertEqual(character_store.make_character_id("绒果", now, base), f"{cid}_1")
            long_cid = character_store.make_character_id("超级无敌非常长名字的小像素精灵宝贝", now, base)
            self.assertEqual(len(long_cid), 32)
            self.assertTrue(long_cid.endswith("_202611262015"))
            self.assertTrue(character_store.is_valid_character_id(long_cid))

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.characters = self.root / "generated" / "characters"
        self.enterContext(mock.patch.object(receive_photo, "ROOT", self.root))
        self.enterContext(mock.patch.object(receive_photo, "CHARACTER_DIR", self.characters))
        self.server = receive_photo.PhotoServer(("127.0.0.1", 0), bind_and_activate=False)
        self.server.server_port = 0
        self.addCleanup(self.server.server_close)
        self.server.workflow_queue = Queue(maxsize=8)
        photo = BytesIO()
        Image.new("RGB", (64, 64), (200, 100, 50)).save(photo, format="JPEG")
        self.photo = photo.getvalue()
        (self.root / "prepare_sprite.py").symlink_to(Path(__file__).resolve().parents[1] / "prepare_sprite.py")

    def connect(self, *args, **kwargs):
        client, server = socket.socketpair()
        client.settimeout(5)

        self.server.process_request(server, ("127.0.0.1", 0))
        connection = HTTPConnection("127.0.0.1", timeout=5)
        connection.sock = client
        self.addCleanup(connection.close)
        return connection

    def request(self, method, path, body=None, headers=None):
        with closing(self.connect()) as connection:
            connection.request(method, path, body=body, headers=headers or {})
            response = connection.getresponse()
            return response.status, response.headers, response.read()

    def camera_result(self, soul_bytes, colors=((10, 20, 30), (40, 50, 60)), *, four_columns=False,
                      upload_path="/photo", upload_headers=None):
        status, headers, _ = self.request("POST", upload_path, self.photo, upload_headers)
        self.assertEqual(status, 200)
        result_path = "/result/" + headers["X-Result-Token"]
        self.assertEqual(self.request("GET", result_path)[0], 202)
        actual_run = subprocess.run

        def fake_cloud(cmd, **kwargs):
            if Path(cmd[1]).name != "run_photo_workflow.py":
                return actual_run(cmd, **kwargs)
            out_dir = Path(cmd[cmd.index("--output-dir") + 1])
            for idx, color in enumerate(colors, start=1):
                if four_columns:
                    image = Image.new("RGB", (448, 448), "white")
                    if color is not None:
                        for column, left in enumerate((28, 123, 235, 346)):
                            left += idx
                            image.paste((25, 20, 30), (left, 121, left + 58, 323))
                            fill = color if column == 0 else (10, 210, 30)
                            image.paste(fill, (left + 7, 129, left + 51, 315))
                        # A low tail overlaps the next column in x without touching it.
                        image.paste((25, 20, 30), (69 + idx, 310, 79 + idx, 337))
                        image.paste((25, 20, 30), (69 + idx, 328, 129 + idx, 337))
                        image.paste(color, (72 + idx, 331, 126 + idx, 334))
                else:
                    image = Image.new("RGB", (64, 64), "white")
                if not four_columns and color is not None:
                    image.paste(color, (16, 8, 48, 48))
                image.save(out_dir / f"workflow-image-{idx}-frame.jpeg", quality=100, subsampling=0)
            if soul_bytes is not None:
                (out_dir / "workflow-output-soul.json").write_bytes(soul_bytes)
            return subprocess.CompletedProcess(cmd[1:2], 0)

        queue = self.server.workflow_queue
        job = queue.get_nowait()
        with mock.patch.object(queue, "get", side_effect=[job, StopIteration]), \
                mock.patch.object(receive_photo.subprocess, "run", side_effect=fake_cloud):
            with self.assertRaises(StopIteration):
                receive_photo.workflow_worker(self.server, "/dev/null", "prompt", "AY")
        status, headers, data = self.request("GET", result_path)
        self.assertEqual(status, 200)
        self.assertEqual(headers["Content-Type"], "image/png")
        return headers.get("X-Character-Id"), data

    def test_browser_workflow_delivers_to_t5_without_a_browser_poll(self):
        path = receive_photo.UPLOAD_JOBS
        local = {"Host": "localhost:0"}
        upload = {**local, "Origin": "http://localhost:0", "Content-Type": "image/jpeg",
                  "X-Photo-Id": "a" * 32}
        character_id, sprite = self.camera_result(b'{"name":"Cat"}', upload_path=path, upload_headers=upload)

        # A browser retry gets the original job. T5 can collect it while the page is closed.
        status, headers, _ = self.request("POST", path, self.photo, upload)
        self.assertEqual(status, 200)
        token = headers["X-Result-Token"]
        self.assertTrue(self.server.workflow_queue.empty())
        status, headers, _ = self.request("GET", "/imports/next")
        self.assertEqual((status, headers["X-Result-Token"]), (200, token))
        status, headers, body = self.request("GET", "/result/" + token)
        self.assertEqual((status, headers["X-Character-Id"], body), (200, character_id, sprite))
        status_path = path + "/" + token
        self.assertEqual(json.loads(self.request("GET", status_path, headers=local)[2])["state"],
                         "waiting_for_t5")
        self.assertEqual(self.request("GET", "/imports/ack/" + token)[0], 200)
        self.assertEqual(json.loads(self.request("GET", status_path, headers=local)[2])["state"], "delivered")
        self.assertEqual(self.request("GET", "/imports/next")[0], 204)

    def test_browser_upload_validates_origin_and_reserves_an_import_slot(self):
        path = receive_photo.UPLOAD_JOBS
        upload = {"Host": "localhost:0", "Origin": "http://localhost:0", "Content-Type": "image/jpeg",
                  "X-Photo-Id": "b" * 32}
        other_origin = {**upload, "Origin": "http://example.test"}
        self.assertEqual(self.request("POST", path, self.photo, other_origin)[0], 403)
        self.assertEqual(self.request("POST", path, b"\xff\xd8fake\xff\xd9", upload)[0], 400)
        for _ in range(receive_photo.IMPORT_LIMIT - 1):
            self.assertEqual(self.request("POST", "/imports", self.photo, {"Content-Type": "image/jpeg"})[0], 202)
        self.assertEqual(self.request("POST", path, self.photo, upload)[0], 200)
        second = {**upload, "X-Photo-Id": "c" * 32}
        self.assertEqual(self.request("POST", path, self.photo, second)[0], 503)
        self.assertEqual(self.request("POST", "/imports", self.photo, {"Content-Type": "image/jpeg"})[0], 503)
        self.assertEqual(self.server.workflow_queue.qsize(), 1)

    def test_photo_result_binds_character_and_preserves_both_originals(self):
        soul = '{\r\n  "name": "绒果", "first_greeting": "你好呀"\r\n}\r\n'.encode()
        cid, sprite = self.camera_result(soul)
        self.assertRegex(cid, r"^rongguo_[0-9]{12}$")
        bundle = self.characters / cid
        self.assertEqual((bundle / "character.json").read_bytes(), soul)
        self.assertEqual(json.loads((bundle / "history.json").read_text()), [])
        self.assertEqual((bundle / "sprite.png").read_bytes(), sprite)
        self.assertTrue((bundle / "image_1.jpeg").is_file())
        self.assertTrue((bundle / "image_2.jpeg").is_file())
        self.assertLessEqual(len(sprite), 24 * 1024)
        with Image.open(BytesIO(sprite)) as sheet:
            self.assertEqual((sheet.size, sheet.mode), ((64, 32), "RGBA"))
            for index, color in enumerate(((10, 20, 30, 255), (40, 50, 60, 255))):
                frame = sheet.crop((32 * index, 0, 32 * (index + 1), 32))
                self.assertEqual(frame.getpixel((16, 16)), color)
                self.assertEqual(frame.getchannel("A").getbbox()[3], 30)
                self.assertLessEqual(len(frame.getcolors()), 16)

    def test_photo_result_with_one_image_stays_static(self):
        _, data = self.camera_result(b'{"name":"solo"}', colors=((10, 20, 30),))
        with Image.open(BytesIO(data)) as sprite:
            self.assertEqual((sprite.size, sprite.mode), ((64, 64), "RGBA"))
            self.assertEqual(sprite.getpixel((32, 32)), (10, 20, 30, 255))

    def test_four_column_workflow_publishes_first_pose_and_a_two_frame_portrait(self):
        cid, data = self.camera_result(b'{"name":"grid"}', colors=((180, 65, 33), (24, 65, 190)),
                                       four_columns=True)
        headers = {"X-YWYG-World": "1"}
        path = "/portrait/" + cid
        status, response, portrait = self.request("GET", path, headers=headers)
        self.assertEqual(status, 200)
        self.assertEqual(response["Content-Type"], "image/png")
        self.assertEqual(portrait, (self.characters / cid / "portrait.png").read_bytes())
        self.assertEqual(self.request("GET", path)[0], 403)
        self.assertEqual(self.request("GET", path, headers={**headers, "Origin": "http://example.com"})[0], 403)
        self.assertEqual(self.request("GET", "/portrait/../grid", headers=headers)[0], 404)
        with Image.open(BytesIO(data)) as world, Image.open(BytesIO(portrait)) as indexed:
            self.assertEqual(indexed.mode, "P")
            card = indexed.convert("RGBA")
            self.assertEqual((world.size, world.mode), ((64, 32), "RGBA"))
            self.assertEqual((card.size, card.mode), ((64, 128), "RGBA"))
            self.assertIsNotNone(world.getcolors(16))
            world_frames = (world.crop((0, 0, 32, 32)), world.crop((32, 0, 64, 32)))
            card_frames = (card.crop((0, 0, 64, 64)), card.crop((0, 64, 64, 128)))
            for first, second in (world_frames, card_frames):
                self.assertTrue(any(a and r > b + 80 for _, (r, _, b, a) in first.getcolors(4096)))
                self.assertTrue(any(a and b > r + 80 for _, (r, _, b, a) in second.getcolors(4096)))
            for image in (world, card):
                self.assertLess(image.getchannel("G").getextrema()[1], 145)

    def test_four_column_workflow_keeps_a_static_portrait_if_idle_is_missing(self):
        cid, data = self.camera_result(b'{"name":"grid"}', colors=((180, 65, 33), None), four_columns=True)
        with Image.open(BytesIO(data)) as world, Image.open(self.characters / cid / "portrait.png") as card:
            self.assertEqual(world.size, (64, 64))
            self.assertEqual(card.size, (64, 64))
            self.assertEqual(world.getpixel((32, 32)), card.convert("RGBA").getpixel((32, 32)))
            self.assertTrue((self.characters / cid / "image_2.jpeg").is_file())

    def test_portrait_compression_preserves_all_rgba_values(self):
        image = Image.new("RGBA", (64, 128))
        colors = [(34, 56, 78, 0), (34, 56, 78, 117), (34, 56, 78, 255), (80, 60, 40, 96)]
        image.putdata([colors[(x * 13 + y * 17) % 4] for y in range(128) for x in range(64)])
        compact = encode_portrait_png(image)
        with Image.open(BytesIO(compact)) as restored:
            self.assertEqual(restored.convert("RGBA").tobytes(), image.tobytes())
        image.putdata([(x, y, (x + y) % 256, x ^ y) for y in range(128) for x in range(64)])
        with Image.open(BytesIO(encode_portrait_png(image))) as restored:
            self.assertEqual(restored.convert("RGBA").tobytes(), image.tobytes())

    def test_recent_materials_are_lossless_and_sorted_by_generation_time(self):
        sprite = Image.new("RGBA", (64, 32), (12, 80, 50, 0))
        card = Image.new("RGBA", (64, 128), (34, 56, 78, 0))
        sprite.paste((210, 90, 30, 115), (4, 4, 23, 28))
        sprite.paste((30, 90, 210, 255), (36, 4, 55, 28))
        card.paste((210, 90, 30, 115), (8, 8, 46, 56))
        card.paste((30, 90, 210, 255), (8, 72, 46, 120))
        names = [f"role_{202612031100 + minute}" for minute in range(12)]
        display_profile = {"name": "雾檐", "first_greeting": "你好", "species": "小精灵",
                           "personality": "好奇、安静", "backstory": "住在树梢。"}
        settings = {**display_profile, "personality": ["好奇", "安静"],
                    "background": display_profile["backstory"], "backstory": [],
                    "system_prompt": "prompt excluded from flash", "history": ["history excluded from flash"]}
        for cid in [*reversed(names), "missing_202612031130", "legacy_202612031131"]:
            bundle = self.characters / cid
            bundle.mkdir(parents=True)
            (bundle / "character.json").write_text(json.dumps(settings), encoding="utf-8")
            sprite.save(bundle / "sprite.png")
            if cid in names:
                card.save(bundle / "portrait.png")
        Image.new("RGBA", (64, 64), (10, 20, 30, 254)).save(
            self.characters / "legacy_202612031131" / "portrait.png")

        path = "/materials/recent/"
        headers = {"X-YWYG-World": "1"}
        status, response, data = self.request("GET", path + "00000000", headers=headers)
        self.assertEqual(status, 200)
        self.assertEqual(response["Content-Type"], "application/octet-stream")
        self.assertEqual(data[:5], b"YWM1\x0a")
        offset = 5
        for expected in reversed(names[-10:]):
            cid, world_size, card_size = unpack_from("<33sHH", data, offset)
            self.assertEqual(cid.rstrip(b"\0").decode("ascii"), expected)
            offset += 37
            for size, original in ((world_size, sprite), (card_size, card)):
                with Image.open(BytesIO(data[offset:offset + size])) as image:
                    self.assertEqual(image.mode, "P")
                    self.assertEqual(image.convert("RGBA").tobytes(), original.tobytes())
                offset += size
        self.assertEqual(offset, len(data))
        self.assertEqual(self.request("GET", f"{path}{crc32(data):08x}", headers=headers)[0], 304)
        self.assertEqual(self.request("GET", path + "00000000")[0], 403)

        updated_headers = {**headers, "X-YWYG-Materials": "2"}
        status, _, packet = self.request("GET", f"{path}{crc32(data):08x}", headers=updated_headers)
        self.assertEqual(status, 200)
        self.assertEqual(packet[:5], b"YWM2\x0a")
        offset = 5
        for expected in reversed(names[-10:]):
            cid, world_size, card_size, profile_size = unpack_from("<33sHHH", packet, offset)
            self.assertEqual(cid.rstrip(b"\0").decode("ascii"), expected)
            offset += 39 + world_size + card_size
            text = decompress(packet[offset:offset + profile_size])
            self.assertTrue(text.endswith(b"\0"))
            self.assertEqual(json.loads(text[:-1]), display_profile)
            offset += profile_size
        self.assertEqual(offset, len(packet))
        self.assertEqual(self.request("GET", f"{path}{crc32(packet):08x}", headers=updated_headers)[0], 304)

    def test_unusable_second_frame_keeps_valid_first_frame(self):
        cid, data = self.camera_result(b'{"name":"solo"}', colors=((10, 20, 30), None))
        with Image.open(BytesIO(data)) as sprite:
            self.assertEqual(sprite.size, (64, 64))
            self.assertEqual(sprite.getpixel((32, 32)), (10, 20, 30, 255))
        self.assertTrue((self.characters / cid / "image_2.jpeg").is_file())

    def test_sheet_with_many_colors_fits_the_frame_palette(self):
        image = Image.new("RGBA", (28, 28))
        image.putdata([(x * 9, y * 9, (x * y) % 256, 255)
                       for y in range(28) for x in range(28)])
        source = self.root / "gradient.png"
        image.save(source)
        sheet = prepare_sprite_sheet(source, source, self.root / "sheet.png")
        for x in (0, 32):
            frame = sheet.crop((x, 0, x + 32, 32))
            self.assertLessEqual(len(frame.getcolors()), 16)
            self.assertEqual(frame.getchannel("A").getbbox(), (2, 2, 30, 30))

    def test_photo_result_without_json_remains_unbound(self):
        self.assert_unbound(None)

    def test_unfinished_request_does_not_block_photo_upload_or_result_queries(self):
        with closing(self.connect()) as stalled:
            stalled.sock.sendall(b"GET /imports/next HTTP/1.0\r\n")
            status, headers, _ = self.request("POST", "/photo", self.photo)
            self.assertEqual(status, 200)
            self.assertEqual(self.request("GET", "/result/" + headers["X-Result-Token"])[0], 202)
            stalled.sock.sendall(b"\r\n")
            with stalled.response_class(stalled.sock) as response:
                response.begin()
                self.assertEqual(response.status, 204)

    def test_workflow_queue_full_reports_error_without_losing_uploaded_photo(self):
        self.server.workflow_queue = Queue(maxsize=1)
        self.server.workflow_queue.put_nowait((None, "existing"))
        status, headers, _ = self.request("POST", "/photo", self.photo)
        self.assertEqual(status, 503)
        self.assertIsNone(headers.get("X-Result-Token"))
        self.assertEqual(self.server.jobs, {})
        photos = list((self.root / "photos").glob("*.jpg"))
        self.assertEqual([photo.read_bytes() for photo in photos], [self.photo])

    def test_receiver_advertises_idempotent_upload_support(self):
        status, headers, _ = self.request("HEAD", "/photo")
        self.assertEqual(status, 200)
        self.assertEqual(headers["X-Photo-Protocol"], "1")

    def test_concurrent_photo_retries_get_one_workflow_and_a_stable_receipt(self):
        photo_id = "a" * 32
        headers = {"X-Photo-Id": photo_id}
        with ThreadPoolExecutor(max_workers=2) as pool:
            requests = [pool.submit(self.request, "POST", "/photo", self.photo, headers)
                        for _ in range(2)]
            first, second = [request.result() for request in requests]
        self.assertEqual([first[0], second[0]], [200, 200])
        self.assertEqual(first[1]["X-Photo-Id"], photo_id)
        token = first[1]["X-Result-Token"]
        self.assertEqual(second[1]["X-Result-Token"], token)
        self.assertEqual(self.server.workflow_queue.qsize(), 1)
        self.assertEqual(len(list((self.root / "photos").glob("*.jpg"))), 1)

        self.server.server_close()
        self.server = receive_photo.PhotoServer(("127.0.0.1", 0), bind_and_activate=False)
        self.addCleanup(self.server.server_close)
        self.server.workflow_queue = Queue(maxsize=8)
        status, receipt, _ = self.request("POST", "/photo", self.photo, headers)
        self.assertEqual(status, 200)
        self.assertEqual(receipt["X-Result-Token"], token)
        self.assertTrue(self.server.workflow_queue.empty())

    def test_keyed_photo_retries_after_workflow_backpressure(self):
        headers = {"X-Photo-Id": "b" * 32}
        self.server.workflow_queue = Queue(maxsize=1)
        self.server.workflow_queue.put_nowait((None, "existing"))
        status, response, _ = self.request("POST", "/photo", self.photo, headers)
        self.assertEqual(status, 503)
        self.assertIsNone(response.get("X-Photo-Id"))
        self.server.workflow_queue.get_nowait()
        status, response, _ = self.request("POST", "/photo", self.photo, headers)
        self.assertEqual(status, 200)
        self.assertEqual(response["X-Photo-Id"], headers["X-Photo-Id"])
        self.assertEqual(self.server.workflow_queue.qsize(), 1)
        self.assertEqual(len(list((self.root / "photos").glob("*.jpg"))), 1)
        self.assertEqual(self.request("POST", "/photo", self.photo + b"\xff\xd9", headers)[0], 409)

    def test_unaccepted_photo_creates_no_receipt_or_job(self):
        self.assertEqual(self.request("POST", "/photo", self.photo, {"X-Photo-Id": "../photo"})[0], 400)
        headers = {"X-Photo-Id": "c" * 32}
        self.assertEqual(self.request("POST", "/photo", self.photo[:-2], headers)[0], 400)
        self.assertFalse((self.root / "photos").exists())
        self.assertTrue(self.server.workflow_queue.empty())

    def test_photo_result_with_invalid_json_remains_unbound(self):
        self.assert_unbound(b'{"name":')

    def assert_unbound(self, soul):
        cid, data = self.camera_result(soul)
        self.assertIsNone(cid)
        with Image.open(BytesIO(data)) as sheet:
            self.assertEqual(sheet.size, (64, 32))
        self.assertFalse(self.characters.exists())
        self.assertEqual(len(list((self.root / "generated").glob("workflow-image-*.jpeg"))), 2)

    def test_manual_import_publishes_sprite_and_validates_ids(self):
        photo = self.root / "manual.jpg"
        photo.write_bytes(self.photo)
        soul = self.root / "background.json"
        soul.write_text('{"name":"小猫"}', encoding="utf-8")
        with mock.patch.object(import_photo, "CHARACTER_DIR", self.characters), \
                mock.patch.object(import_photo, "HTTPConnection", side_effect=self.connect), \
                mock.patch("sys.argv", ["import_photo.py", str(photo), "--character-bg", str(soul)]):
            self.assertEqual(import_photo.main(), 0)
        status, headers, _ = self.request("GET", "/imports/next")
        self.assertEqual(status, 200)
        status, headers, sprite = self.request("GET", "/result/" + headers["X-Result-Token"])
        self.assertEqual(status, 200)
        cid = headers["X-Character-Id"]
        self.assertRegex(cid, r"^xiaomao_[0-9]{12}$")
        self.assertEqual((self.characters / cid / "sprite.png").read_bytes(), sprite)
        for invalid in ("", "wrong/name", "UPPER", "a" * 33, "missing"):
            with self.subTest(invalid=invalid):
                status, _, _ = self.request("POST", "/imports", sprite,
                                           {"Content-Type": "image/png", "X-Character-Id": invalid})
                self.assertEqual(status, 400)


if __name__ == "__main__":
    unittest.main()
