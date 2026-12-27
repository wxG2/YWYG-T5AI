"""File-backed P0a tests for the transaction and replay boundary."""

from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
import unittest

from world_runtime.journal import initialize, resume, submit, verify
from world_runtime.layout import demo_layout
from world_runtime.scenarios import demo


class RuntimeJournalTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / "world.sqlite"
        self.db = sqlite3.connect(self.path)
        self.addCleanup(self.db.close)
        layout = demo_layout()
        initialize(self.db, layout, seed=7)
        self.plan = demo(layout)
        for at, commands in self.plan[:3]:  # Stop after acceptance, before the contested draw.
            submit(self.db, at, commands)

    def reopen(self):
        self.db.close()
        self.db = sqlite3.connect(self.path)
        self.addCleanup(self.db.close)

    def test_retries_preserve_success_and_rejection_after_restart(self):
        at, commands = self.plan[3]
        original = submit(self.db, at, commands)
        self.assertEqual([e["kind"] for e in original], ["collect", "rejected"])
        self.reopen()
        before = verify(self.db)
        for i in range(100):
            self.assertEqual(submit(self.db, at + i, commands), original)
        self.assertEqual(verify(self.db), before)
        self.assertEqual(before[0]["drops"], {"d1": "cup"})
        for cmd in commands:
            row = self.db.execute("SELECT COUNT(*) FROM receipt WHERE id=?", (cmd["id"],)).fetchone()
            self.assertEqual(row, (1,))

    def test_mixed_batch_with_conflicting_id_cannot_advance(self):
        before = verify(self.db)
        fresh = dict(id="fresh", actor="bear", kind="wait")
        for i in range(100):
            conflict = dict(id="agree", actor="cup", kind="move_to", cell=i)
            with self.assertRaises(ValueError):
                submit(self.db, 42 + i, [fresh, conflict])
        with self.assertRaises(ValueError):
            submit(self.db, 41, [fresh])
        self.assertEqual(verify(self.db), before)
        self.assertEqual(submit(self.db, 42, [fresh])[0]["kind"], "wait")

    def test_abort_second_receipt_rolls_back_entire_minute(self):
        before = verify(self.db)
        self.db.execute("""CREATE TEMP TRIGGER interrupt BEFORE INSERT ON receipt
                           WHEN NEW.id='draw2' BEGIN SELECT RAISE(ABORT,'interrupt'); END""")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "interrupt"):
            submit(self.db, *self.plan[3])
        self.assertFalse(self.db.in_transaction)
        self.reopen()
        self.assertEqual(verify(self.db), before)
        submit(self.db, *self.plan[3])
        self.assertEqual(verify(self.db)[0]["drops"], {"d1": "cup"})

    def test_resume_during_travel_and_accepted_request(self):
        self.reopen()
        self.assertEqual(verify(self.db)[0]["promises"]["help"]["status"], "accepted")
        for at, commands in self.plan[3:]:
            submit(self.db, at, commands)
        final, _ = verify(self.db)
        self.assertEqual(final["promises"]["help"]["evidence"], "deliver")
        self.assertEqual(final["drops"]["d1"], "@used")
        self.assertEqual(final["leaves"], 1)
        for seq in (1, 3):
            self.assertEqual(resume(self.db, seq), final)

    def test_verify_detects_independent_tampering(self):
        for update in ("UPDATE receipt SET result='{}' WHERE id='agree'",
                       "UPDATE batch SET events='[]' WHERE seq=2",
                       "UPDATE batch SET checkpoint='{}' WHERE seq=1"):
            with self.subTest(update=update):
                self.assertEqual(self.db.execute(update).rowcount, 1)
                with self.assertRaises(ValueError):
                    verify(self.db)
                self.db.rollback()
