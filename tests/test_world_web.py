from http.client import HTTPConnection
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
from threading import Thread
import unittest
from unittest.mock import patch

from receive_photo import PhotoServer


HEADER = struct.Struct("<4sIBBBBB")
PLAYER = bytes(32 * 32 * 4 * 4)
SPRITE = bytes([0x11, 0x32, 0xA4, 0xFF]) * (32 * 32)
HEADERS = {"Content-Type": "application/octet-stream", "X-YWYG-World": "1"}


def packet(revision, position, facing=1, *, layout=False, placed=False):
    data = HEADER.pack(b"YWG1", revision, 15, 10, 32, position, facing)
    if not layout:
        return data
    terrain = b"." * 150
    cells = bytearray(150)
    artwork = b""
    if placed:
        cells[14] = 1
        artwork = b"\x02" + b"role_1".ljust(33, b"\0") + SPRITE + SPRITE
    return data + terrain + cells + PLAYER + artwork


class WorldWebServerTest(unittest.TestCase):
    world_enabled = False

    def setUp(self):
        with patch("receive_photo.ENABLE_WEB_WORLD", self.world_enabled):
            self.server = self.enterContext(PhotoServer(("127.0.0.1", 0)))
        worker = Thread(target=self.server.serve_forever, daemon=True)
        worker.start()
        self.addCleanup(worker.join)
        self.addCleanup(self.server.shutdown)

    def request(self, method, path, data=None, headers=None):
        connection = HTTPConnection("127.0.0.1", self.server.server_port, timeout=5)
        try:
            connection.request(method, path, data, headers or {})
            response = connection.getresponse()
            return response.status, response.read()
        finally:
            connection.close()


class DisabledWorldWebTest(WorldWebServerTest):
    def test_rejects_sync_without_waiting_for_body(self):
        headers = HEADERS | {"Content-Length": str(len(packet(1, 95, layout=True)))}
        self.assertEqual(self.request("POST", "/world/sync", headers=headers), (410, b""))
        self.assertEqual(self.request("GET", "/world/")[0], 404)
        self.assertEqual(self.request("HEAD", "/photo")[0], 200)


class WorldWebTest(WorldWebServerTest):
    world_enabled = True

    def sync(self, data, headers=HEADERS):
        return self.request("POST", "/world/sync", data, headers)[0]

    def state(self, layout=""):
        status, body = self.request("GET", "/world/state?layout=" + layout)
        self.assertEqual(status, 200)
        return json.loads(body)

    def test_layout_and_pose_reconcile_after_disconnect(self):
        self.assertEqual(self.request("GET", "/world/")[0], 200)
        self.assertEqual(self.state(), {"online": False})
        self.assertEqual(self.sync(packet(3, 95)), 409)
        self.assertEqual(self.sync(packet(3, 95, layout=True, placed=True)), 204)

        initial = self.state()
        self.assertTrue(initial["online"])
        self.assertEqual(initial["pose"], {"cell": 95, "facing": 1})
        self.assertEqual(initial["map"]["cells"][14], 1)
        self.assertEqual(initial["map"]["assets"]["1"]["character"], "role_1")
        self.assertEqual(len(initial["map"]["assets"]["1"]["frames"]), 2)

        self.assertEqual(self.sync(packet(3, 94, 2)), 204)
        moved = self.state(initial["layout"])
        self.assertNotIn("map", moved)
        self.assertEqual(moved["pose"], {"cell": 94, "facing": 2})
        self.assertEqual(self.state()["map"], initial["map"])

        with patch("host.world_web.monotonic", return_value=float("inf")):
            self.assertFalse(self.state(initial["layout"])["online"])
        self.assertEqual(self.sync(packet(4, 94)), 409)
        self.assertEqual(self.sync(packet(4, 94, layout=True)), 204)
        deleted = self.state(initial["layout"])
        self.assertTrue(deleted["online"])
        self.assertEqual(deleted["map"]["cells"][14], 0)
        self.assertEqual(deleted["map"]["assets"], {})

    def test_invalid_or_browser_posts_keep_last_valid_snapshot(self):
        valid = packet(1, 95, layout=True, placed=True)
        self.assertEqual(self.sync(valid), 204)
        initial = self.state()
        self.assertEqual(self.sync(valid[:-1]), 400)
        self.assertEqual(self.sync(packet(1, 14)), 400)
        self.assertEqual(self.sync(valid, HEADERS | {"Origin": "https://example.com"}), 403)
        self.assertEqual(self.state(), initial)
        status, _ = self.request("GET", "/world/state", headers={"Host": "example.com"})
        self.assertEqual(status, 403)

    def test_placed_character_reuses_local_card_fields(self):
        root = Path(self.enterContext(TemporaryDirectory()))
        role = root / "role_1"
        role.mkdir()
        (role / "character.json").write_text(json.dumps({
            "name": "小树", "first_greeting": "你好", "personality": ["安静", "好奇"],
            "backstory": "在湖边出生", "system_prompt": "private",
        }), encoding="utf-8")
        with patch("host.world_web.CHARACTER_DIR", root):
            status, _ = self.request("GET", "/world/character/role_1")
            self.assertEqual(status, 404)
            self.assertEqual(self.sync(packet(1, 95, layout=True, placed=True)), 204)
            status, body = self.request("GET", "/world/character/role_1")
            self.assertEqual(status, 200)
            self.assertEqual(json.loads(body), {
                "name": "小树", "first_greeting": "你好", "personality": "安静 · 好奇",
                "backstory": "在湖边出生",
            })


if __name__ == "__main__":
    unittest.main()
