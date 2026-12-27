import json
from pathlib import Path
import re
from tempfile import TemporaryDirectory
import unittest

from world_runtime.layout import demo_layout, import_layout, neighbors, path
from host.world_web import FRAME_BYTES, HEADER, ID_BYTES, WorldMirror


def walkable(layout):
    return {i for i, t in enumerate(layout["terrain"]) if t in ".p"} - set(layout["blocked"])


class LayoutTests(unittest.TestCase):
    def setUp(self):
        self.directory = Path(self.enterContext(TemporaryDirectory()))
        self.demo = demo_layout()
        self.ids = ["test_a", "test_b", "test_c"]
        for identifier in self.ids:
            folder = self.directory / identifier
            folder.mkdir()
            (folder / "character.json").write_text(json.dumps({"name": "茶杯", "system_prompt": "private"}))

    def snapshot(self):
        # Real YWG1 decoding, including a non-character asset placed twice.
        cells = bytearray(150)
        cells[108], cells[82], cells[115] = 1, 2, 3
        cells[0] = cells[1] = 4
        packet = HEADER.pack(b"YWG1", 1, 15, 10, 32, 95, 0)
        packet += self.demo["terrain"].encode() + cells + bytes(FRAME_BYTES * 4)
        for identifier in [*self.ids, ""]:
            packet += b"\x01" + identifier.encode().ljust(ID_BYTES, b"\0") + bytes(FRAME_BYTES)
        mirror = WorldMirror()
        self.assertEqual(mirror.receive(packet), 204)
        return mirror.state(None)

    def test_demo_matches_firmware_and_connectivity_example(self):
        source = Path(__file__).resolve().parents[1] / "src"
        header = (source / "world_art.h").read_text()
        offset = int(re.search(r"#define WORLD_ART_OFFSET_COL (\d+)", header)[1])
        farm = (source / "world_art.c").read_text().split("s_farm", 1)[1].split("};", 1)[0]
        tiles = "".join(("." * offset + row).ljust(15, ".") for row in re.findall('"([.pHFTW]+)"', farm))
        self.assertEqual(self.demo["terrain"], tiles.ljust(150, "."))
        self.assertEqual(self.demo["spawns"], {"lamp": 93, "bear": 67, "cup": 100})
        self.assertEqual(self.demo["blocked"], [79, 82, 85, 108, 115])
        free = walkable(self.demo)
        self.assertEqual(len(free), 118)
        self.assertTrue(all(path(0, i, free) is not None for i in free))
        self.assertEqual(min(len(path(s, p, free)) for s in neighbors(79) for p in neighbors(85)
                             if s in free and p in free), 6)

    def test_no_wrapping_and_deterministic_shortest_route(self):
        self.assertEqual(neighbors(0), (1, 15))
        self.assertEqual(neighbors(14), (13, 29))
        self.assertEqual(neighbors(149), (134, 148))
        self.assertEqual(path(1, 17, {2, 16, 17}), [2, 17])
        self.assertEqual(path(1, 1, set()), [])
        self.assertIsNone(path(14, 15, {14, 15}))

    def test_names_only_and_same_name_different_identities(self):
        demo = demo_layout(self.ids, self.directory)
        self.assertEqual(demo["names"], dict.fromkeys(self.ids, "茶杯"))
        snapshot = self.snapshot()
        snapshot["online"] = False
        loaded = import_layout(snapshot, self.ids, self.directory)
        self.assertEqual(loaded, demo | {"blocked": [0, 1, *demo["blocked"]]})
        self.assertEqual(loaded, import_layout(json.loads(json.dumps(snapshot)), character_dir=self.directory))
        self.assertNotIn("private", json.dumps(loaded))

    def test_moving_facilities_avoids_isolated_door_and_preserves_homes(self):
        original = walkable(self.demo)
        self.assertIsNone(path(0, 78, original - {93} | {108}))
        snapshot = self.snapshot()
        cells = snapshot["map"]["cells"]
        cells[108], cells[93] = 0, 1
        layout = import_layout(snapshot, self.ids, self.directory)
        self.assertEqual(layout["homes"]["test_a"], 93)
        self.assertNotEqual(layout["source"], 79)
        self.assertEqual(cells[79], 0)
        free = walkable(layout)
        self.assertTrue(all(path(2, i, free) is not None for i in free))

    def test_extra_resident_stays_an_obstacle_without_reading_its_card(self):
        snapshot = self.snapshot()
        layout = snapshot["map"]
        layout["assets"][5] = {"character": "extra"}
        layout["cells"][79] = 5
        with self.assertRaisesRegex(ValueError, "4 个"):
            import_layout(snapshot, character_dir=self.directory)
        loaded = import_layout(snapshot, self.ids, self.directory)
        self.assertNotIn("extra", loaded["names"])
        self.assertIn(79, loaded["blocked"])
        self.assertNotEqual(loaded["source"], 79)

    def test_reject_duplicate_ids_or_unknown_selected_character(self):
        snapshot = self.snapshot()
        snapshot["map"]["assets"][3]["character"] = "test_b"
        with self.assertRaisesRegex(ValueError, "重复"):
            import_layout(snapshot, self.ids, self.directory)
        with self.assertRaisesRegex(ValueError, "未在地图"):
            import_layout(self.snapshot(), ["test_a", "test_b", "alien"], self.directory)
        with self.assertRaises(ValueError):
            demo_layout(["test_a", "test_b", "test_b"], self.directory)

    def test_reject_broken_map_or_unreachable_homes(self):
        snapshot = self.snapshot()
        layout = snapshot["map"]
        terrain = list(layout["terrain"])
        for i in neighbors(108):
            terrain[i] = "T"
        for bad in ({"cols": 10}, {"cells": [True] * 150}, {"assets": {}}, {"terrain": "p" * 150},
                    {"terrain": "".join(terrain)}, {"terrain": "X" * 150}):
            with self.subTest(fields=list(bad)), self.assertRaises(ValueError):
                import_layout({"map": layout | bad}, self.ids, self.directory)
        with self.assertRaises(ValueError):
            import_layout({"online": True}, self.ids, self.directory)

    def test_reject_missing_oversized_or_redirected_bundle(self):
        file = self.directory / "test_a" / "character.json"
        file.write_text(json.dumps({"name": "a" * 12000}))
        with self.assertRaises(ValueError):
            demo_layout(self.ids, self.directory)
        file.unlink()
        with self.assertRaises(ValueError):
            demo_layout(self.ids, self.directory)
        file.symlink_to(self.directory / "test_b" / "character.json")
        with self.assertRaises(ValueError):
            demo_layout(self.ids, self.directory)


if __name__ == "__main__":
    unittest.main()
