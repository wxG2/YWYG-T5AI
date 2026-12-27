"""Exercise the public offline commands with no installed Python packages."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


class RuntimeCliTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.db = self.root / "小镇 #1.sqlite3"

    def cli(self, *args, ok=True):
        result = subprocess.run(
            [sys.executable, "-B", "-S", "-m", "world_runtime", *args],
            cwd=Path(__file__).resolve().parents[1], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0 if ok else 1, result.stderr)
        return result.stdout if ok else result.stderr

    def test_disk_replay_and_resident_views(self):
        run = self.cli("demo", "--db", self.db)
        self.assertIn("OUT_OF_STOCK", run)
        self.assertIn("水滴 4 = 水源 2 + 随身 0 + 已用 2", run)
        original = self.db.read_bytes()
        self.cli("demo", "--db", self.db, ok=False)
        replay = self.cli("replay", self.db)
        self.assertEqual(run.splitlines()[1:], replay.splitlines()[1:])
        # The first line names a random temporary file, outside the resident view.
        bear = self.cli("replay", self.db, "--as", "bear", "--events").split("\n", 1)[1]
        self.assertIn("OUT_OF_STOCK", bear)
        for secret in ("help", "deliver", "care1", "水源", "叶片"):
            self.assertNotIn(secret, bear)
        lamp = self.cli("replay", self.db, "--as", "lamp").split("\n", 1)[1]
        self.assertIn("接受请求 help", lamp)
        self.assertIn("凭据 deliver", lamp)
        self.assertNotIn("OUT_OF_STOCK", lamp)
        self.assertNotIn("d2", lamp)
        self.cli("replay", self.db, "--as", "stranger", ok=False)
        self.assertEqual(original, self.db.read_bytes())

    def test_user_batches_do_not_run_the_demo(self):
        script = self.root / "commands.json"
        script.write_text('[{"at":0,"commands":[{"id":"w","kind":"water","actor":"bear"}]}]')
        custom = self.cli("demo", "--db", self.db, "--input", script)
        self.assertIn("EMPTY", custom)
        self.assertNotIn("deliver", custom)
        self.assertIn("水源 1 + 随身 0 + 已用 0", custom)
