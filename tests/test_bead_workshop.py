from http.client import HTTPConnection
from io import BytesIO
import json
from pathlib import Path
import tempfile
from threading import Thread
import unittest
from unittest.mock import patch

from PIL import Image

import bead_workshop
from receive_photo import PhotoServer


class BeadWorkshopTest(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        root = Path(directory)
        self.enterContext(patch.object(bead_workshop, "CHARACTER_DIR", root / "characters"))
        character = root / "characters" / "local_role"
        character.mkdir(parents=True)

        image = Image.new("RGB", (40, 40), "white")
        image.paste("red", (10, 10, 30, 30))
        image.save(character / "image_1.jpeg")
        (character / "character.json").write_text("{}", encoding="utf-8")
        (character / "history.json").write_text("[]", encoding="utf-8")
        legacy = root / "characters" / "legacy_role"
        legacy.mkdir()
        image.save(legacy / "imgae_1.jpeg")
        (root / "characters" / "linked_role").symlink_to(character, target_is_directory=True)
        (root / "characters" / "linked_file").mkdir()
        (root / "characters" / "linked_file" / "imgae_1.jpeg").symlink_to(character / "image_1.jpeg")

        self.server = self.enterContext(PhotoServer(("127.0.0.1", 0)))
        server_thread = Thread(target=self.server.serve_forever, kwargs={"poll_interval": .01}, daemon=True)
        server_thread.start()
        self.addCleanup(server_thread.join)
        self.addCleanup(self.server.shutdown)

    def get(self, path, **headers):
        connection = HTTPConnection("127.0.0.1", self.server.server_port, timeout=2)
        self.addCleanup(connection.close)
        connection.request("GET", path, headers=headers)
        response = connection.getresponse()
        return response.status, response.headers, response.read()

    def test_preview_never_serves_local_roles_or_receiver_routes(self):
        with bead_workshop.ThreadingHTTPServer(("127.0.0.1", 0), bead_workshop.WorkshopPreview) as preview:
            thread = Thread(target=preview.serve_forever, kwargs={"poll_interval": .01})
            thread.start()
            try:
                with patch.object(self, "server", preview):
                    self.assertEqual(self.get("/bead-workshop/")[0], 200)
                    self.assertEqual(self.get("/bead-workshop/", Host="example.com")[0], 403)
                    self.assertEqual(self.get("/bead-workshop/characters")[0], 204)
                    for path in ("/bead-workshop/characters/local_role/original", "/.env",
                                 "/photo", "/imports/next", "/world/"):
                        self.assertEqual(self.get(path)[0], 404)
            finally:
                preview.shutdown()
                thread.join()

    def test_shared_studio_assets_keep_the_local_view_boundary(self):
        paths = {
            "/studio-assets/studio.css": "text/css; charset=utf-8",
            "/studio-assets/icons.svg": "image/svg+xml",
            "/studio-assets/world-garden.webp": "image/webp",
            "/studio-assets/bead-sample.webp": "image/webp",
            "/studio-assets/bead-sample.png": "image/png",
        }
        for route, content_type in paths.items():
            with self.subTest(route=route):
                status, headers, body = self.get(route)
                self.assertEqual((status, headers["Content-Type"]), (200, content_type))
                self.assertTrue(body)
                self.assertEqual(self.get(route, Host="example.com")[0], 403)
        self.assertEqual(self.get("/studio-assets/../receive_photo.py")[0], 404)

    def test_original_alias_and_reused_foreground_at_original_resolution(self):
        status, _, body = self.get("/bead-workshop/characters")
        self.assertEqual((status, json.loads(body)), (200, [
            {"id": "local_role", "name": "local_role", "images": ["image_1.jpeg"]},
        ]))
        self.assertEqual(self.get("/bead-workshop/characters/local_role/imgae_1.jpeg")[2],
                         self.get("/bead-workshop/characters/local_role/image_1.jpeg")[2])
        self.assertEqual(self.get("/bead-workshop/characters/legacy_role/imgae_1.jpeg")[0], 200)
        self.assertEqual(self.get("/bead-workshop/characters/local_role/original?pose=first")[2],
                         self.get("/bead-workshop/characters/local_role/original")[2])
        status, headers, body = self.get("/bead-workshop/characters/local_role/original?background=remove")
        self.assertEqual(status, 200)
        self.assertEqual(headers["Content-Type"], "image/png")
        self.assertEqual(headers["Cross-Origin-Resource-Policy"], "same-origin")
        with Image.open(BytesIO(body)) as image:
            self.assertEqual(image.size, (40, 40))
            self.assertEqual(image.getpixel((0, 0))[3], 0)
            self.assertEqual(image.getpixel((20, 20))[3], 255)

    def test_chinese_name_and_first_pose_from_each_original(self):
        character = bead_workshop.CHARACTER_DIR / "local_role"
        (character / "image_1.jpeg").unlink()
        (character / "character.json").write_text('{"name":"雾檐","system_prompt":"internal"}', encoding="utf-8")
        filenames = ["image_1.png", "image_2.png"]
        colors = [(170, 25, 40), (30, 45, 190)]
        for filename, color in zip(filenames, colors):
            sheet = Image.new("RGB", (400, 300), "white")
            for index, x in enumerate((20, 120, 220, 320)):
                sheet.paste(color if index == 0 else (30, 210, 40), (x, 80, x + 60, 210))
            sheet.paste(color, (70, 200, 105, 210))
            sheet.save(character / filename)

        status, _, body = self.get("/bead-workshop/characters")
        self.assertEqual((status, json.loads(body)), (200, [
            {"id": "local_role", "name": "雾檐", "images": filenames},
        ]))
        for filename, color in zip(filenames, colors):
            path = f"/bead-workshop/characters/local_role/{filename}?pose=first"
            for query, background in (("", (255, 255, 255, 255)), ("&background=remove", (0, 0, 0, 0))):
                status, headers, body = self.get(path + query)
                self.assertEqual((status, headers["Content-Type"]), (200, "image/png"))
                with Image.open(BytesIO(body)) as image:
                    self.assertEqual(image.size, (85, 130))
                    self.assertEqual(set(image.getdata()), {(*color, 255), background})

    def test_allowlist_and_loopback_host(self):
        self.assertEqual(self.get("/bead-workshop/")[0], 200)
        self.assertEqual(self.get("/bead-workshop/", Host="example.test")[0], 403)
        for path in ("local_role/character.json", "local_role/history.json", "local_role/image_3.jpeg",
                     "linked_role/original", "linked_file/original"):
            self.assertEqual(self.get("/bead-workshop/characters/" + path)[0], 404)
        self.assertEqual(self.get("/result/not-a-token")[0], 404)
