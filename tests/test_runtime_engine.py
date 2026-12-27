"""Offline P0a rules, including contention on the actual demo terrain."""

import unittest

from world_runtime import audit
from world_runtime.engine import advance, apply_event, initial_state
from world_runtime.layout import demo_layout


def cmd(key, actor, kind, **args):
    return dict(id=key, actor=actor, kind=kind, **args)


class RuntimeEngineTests(unittest.TestCase):
    def play(self, *batches, seed=0, lamp=95, cup=94):
        layout = demo_layout()
        # Cells 80 and 94 adjoin source 79. Cell 95 adjoins both residents.
        layout["spawns"] = {"lamp": lamp, "bear": 80, "cup": cup}
        state = initial_state(layout, seed)
        events = []
        for at, *commands in batches:
            events.extend(advance(state, at, commands))
        audit.check(state, events)
        replay = initial_state(layout, seed)
        for event in events:
            apply_event(replay, event)
        self.assertEqual(replay, state)
        return state, events

    def test_last_drop_goes_to_one_collector(self):
        for seed in range(100):
            with self.subTest(seed=seed):
                first, second = ("bear", "cup") if seed % 2 else ("cup", "bear")
                state, events = self.play((0, cmd("a", first, "collect"), cmd("b", second, "collect")),
                                          seed=seed)
                self.assertEqual(state["drops"], {"d1": first})
                self.assertEqual([e["kind"] for e in events], ["collect", "rejected"])
                self.assertEqual(events[-1]["reason"], "OUT_OF_STOCK")
                self.assertEqual(state["residents"][second]["energy"], 8)

    def test_full_recipient_does_not_consume_or_fulfill(self):
        for seed in range(100):
            with self.subTest(seed=seed):
                state, events = self.play(
                    (0, cmd("a", "bear", "collect")),
                    (480, cmd("b", "lamp", "collect")),
                    (481, cmd("walk", "lamp", "move_to", cell=95)),
                    (486, cmd("p", "lamp", "ask", to="bear", task="give")),
                    (487, cmd("yes", "bear", "accept", promise="p")),
                    (488, cmd("offer", "bear", "give", to="lamp")),
                    seed=seed, lamp=94, cup=78)
                self.assertEqual(events[-1]["reason"], "FULL")
                self.assertEqual(state["drops"], {"d1": "bear", "d2": "lamp"})
                self.assertEqual(state["promises"]["p"]["status"], "accepted")
                self.assertIsNone(state["promises"]["p"]["evidence"])

    def test_swap_cannot_cross_and_stops_on_third_attempt(self):
        for seed in range(100):
            with self.subTest(seed=seed):
                state, events = self.play(
                    (0, cmd("a", "bear", "move_to", cell=95), cmd("b", "lamp", "move_to", cell=80)),
                    (20,), seed=seed)
                for actor, cell in (("lamp", 95), ("bear", 80)):
                    moves = [(e["at"], e["kind"]) for e in events if e.get("actor") == actor]
                    self.assertEqual(moves, [(0, "move_to"), (5, "blocked"), (10, "blocked"), (15, "stopped")])
                    resident = state["residents"][actor]
                    self.assertEqual((resident["cell"], resident["due"], resident["route"]), (cell, None, []))

    def test_delivery_at_deadline_wins_but_one_minute_later_expires(self):
        for seed in range(100):
            for at in (181, 182):
                with self.subTest(seed=seed, at=at):
                    state, events = self.play(
                        (0, cmd("a", "bear", "collect")),
                        (1, cmd("p", "lamp", "ask", to="bear", task="give")),
                        (2, cmd("yes", "bear", "accept", promise="p")),
                        (at, cmd("offer", "bear", "give", to="lamp")),
                        seed=seed)
                    promise = state["promises"]["p"]
                    if at == 181:
                        self.assertEqual((promise["status"], promise["evidence"]), ("fulfilled", "offer"))
                        self.assertEqual(state["drops"], {"d1": "lamp"})
                    else:
                        self.assertEqual((promise["status"], promise["evidence"]), ("expired", None))
                        self.assertEqual(events[-1]["reason"], "NO_CONSENT")
                        self.assertEqual(state["drops"], {"d1": "bear"})

    def test_decline_and_third_party_watering_give_no_credit(self):
        state, events = self.play(
            (0, cmd("a", "cup", "collect"), cmd("p", "lamp", "ask", to="bear", task="give")),
            (1, cmd("walk", "cup", "move_to", cell=100), cmd("no", "bear", "decline", promise="p")),
            (2, cmd("q", "lamp", "ask", to="bear", task="water")),
            (3, cmd("yes", "bear", "accept", promise="q")),
            (31, cmd("care", "cup", "water")), lamp=81)
        self.assertEqual(state["promises"]["p"]["status"], "declined")
        q = state["promises"]["q"]
        self.assertEqual((q["status"], q["evidence"]), ("superseded", "care"))
        self.assertFalse(any(e["kind"] == "fulfilled" for e in events))

    def test_rest_blocks_until_complete_and_caps_energy(self):
        state, events = self.play((0, cmd("r", "bear", "rest")), (59, cmd("early", "bear", "collect")),
                                  (60, cmd("ready", "bear", "collect")))
        self.assertEqual([e["reason"] for e in events if e["kind"] == "rejected"], ["BUSY"])
        self.assertEqual(state["residents"]["bear"]["energy"], 9)
        self.assertEqual(state["drops"], {"d1": "bear"})

    def test_fourth_sample_precedes_decay_and_day_precedes_commands(self):
        # Wet at 360, 720 and 1440 only. The last sample decides whether a leaf grows.
        state, events = self.play(
            (0, cmd("a", "cup", "collect")),
            (1, cmd("out", "cup", "move_to", cell=100)),
            (31, cmd("w1", "cup", "water")),
            (721, cmd("back", "cup", "move_to", cell=94)),
            (751, cmd("b", "cup", "collect")),
            (752, cmd("out2", "cup", "move_to", cell=100)),
            (1081, cmd("w2", "cup", "water")),
            (1440, cmd("c", "bear", "collect")), (1441,), lamp=81)
        self.assertEqual([e["kind"] for e in events if e["at"] == 1440], ["refill", "decay", "day", "collect"])
        self.assertEqual((state["leaves"], state["samples"], state["wet"]), (1, 0, 0))
        self.assertEqual(state["drops"], {"d1": "@used", "d2": "@used", "d3": "bear", "d4": "@source"})

    def test_audit_rejects_forged_ownership_and_unearned_fulfillment(self):
        state, events = self.play((0, cmd("a", "bear", "collect")),
                                  (1, cmd("p", "lamp", "ask", to="bear", task="give")),
                                  (2, cmd("yes", "bear", "accept", promise="p")))
        with self.assertRaises(ValueError):
            audit.check(state | {"drops": {"d1": "lamp"}}, events)
        forged = dict(kind="fulfilled", at=3, promise="p", evidence="a")
        apply_event(state, forged)
        with self.assertRaises(ValueError):
            audit.check(state, events + [forged])
