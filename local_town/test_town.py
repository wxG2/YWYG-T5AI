import json
import unittest
from unittest.mock import patch

from town import SAMPLE, Courtyard, decide, parse_choice
from ywyg_cards import load_cards


class TownTests(unittest.TestCase):
    def setUp(self):
        self.town = Courtyard(SAMPLE)

    def test_direct_message_is_local_and_does_not_change_ownership(self):
        self.town.queue.clear()
        self.town.apply("C", {"action": "tell_A", "text": "我把水给你了。"})
        self.assertEqual(self.town.owner, "C")
        self.assertEqual(list(self.town.queue), ["A"])
        self.assertNotIn("我把水", str(self.town.view("B")))
        self.assertNotIn("泡茶", str(self.town.view("A")))
        self.assertIn("我把水", str(self.town.view("A")))

    def test_water_needs_current_owner_and_cannot_repeat(self):
        water = {"action": "water", "text": ""}
        self.town.apply("C", {"action": "give_A", "text": ""})
        with self.assertRaises(ValueError):
            self.town.apply("C", water)
        self.town.apply("A", water)
        self.assertIsNone(self.town.owner)
        with self.assertRaises(ValueError):
            self.town.apply("A", water)
        self.assertIn("已消耗", str(self.town.view("B")))

    def test_wait_and_illegal_proposals_do_not_wake_anyone(self):
        self.town.queue.clear()
        self.town.apply("C", {"action": "wait", "text": ""})
        for bad in ({"action": "give_C", "text": ""}, {"action": "tell_B", "text": "\x1b"},
                    {"action": "tell_D", "text": "?"}, {"action": "water", "text": "", "actor": "A"}):
            with self.assertRaises(ValueError):
                self.town.apply("C", bad)
        self.assertFalse(self.town.queue)
        self.assertEqual(self.town.owner, "C")

    def test_message_budget_and_no_duplicate_wakeups(self):
        for index, (sender, target) in enumerate(("AB", "BA", "AB")):
            self.town.apply(sender, {"action": "tell_" + target, "text": f"问好{index}"})
        self.assertEqual(len(self.town.queue), 3)
        self.assertNotIn("小灯", self.town.view("B")["收件人"])
        self.assertIn("杯杯", self.town.view("B")["收件人"])

    def test_repeated_message_does_not_bounce(self):
        self.town.apply("A", {"action": "tell_B", "text": "好啊"})
        self.town.queue.clear()
        self.town.apply("B", {"action": "tell_A", "text": "好啊"})
        self.assertFalse(self.town.queue)

    def test_address_and_invalid_format(self):
        view = self.town.view("A")
        self.assertEqual(parse_choice("杯杯：你好", view), {"action": "tell_C", "text": "你好"})
        for text in ["浇花", "交水给棉熊", "棉熊：好\n杯杯：你好", "小灯：自己", "陌生人：早"]:
            with self.assertRaises(ValueError):
                self.town.apply("A", parse_choice(text, view))

    def test_duplicate_names_still_route_to_separate_recipients(self):
        town = Courtyard([{"name": "猫"}] * 3)
        view = town.view("A")
        self.assertEqual(set(view["收件人"]), {"B·猫", "C·猫"})
        town.apply("A", parse_choice("C·猫：你好", view))
        self.assertNotIn("你好", str(town.view("B")))

    @patch("town.ask", side_effect=["0", "浇花", "9", "2"])
    def test_talk_cannot_override_keep_and_selector_requires_valid_index(self, ask):
        for _ in range(2):
            with self.assertRaises(ValueError):
                decide("mock", self.town.view("C"), [])
        choice = decide("mock", self.town.view("C"), [])
        self.assertEqual(self.town.owner, "C")
        self.town.apply("C", choice)
        self.assertEqual(self.town.owner, "A")
        self.assertEqual(ask.call_count, 4)

    @patch("town.ollama")
    def test_no_foreign_memory_in_request_and_reject_truncated_output(self, api):
        self.town.apply("A", {"action": "tell_C", "text": "保密标记"})
        api.return_value = {"message": {"content": "小灯：你还好吗？"}, "done_reason": "length"}
        with self.assertRaises(ValueError):
            decide("mock", self.town.view("B"), [])
        self.assertNotIn("保密标记", str(api.call_args))
        self.assertNotIn("泡茶", str(api.call_args))

    @patch("ywyg_cards.HTTPConnection")
    def test_card_identity_and_allowlist(self, conn):
        for ids in (["a", "b", "../c"], ["a", "a", "b"]):
            with self.assertRaises(ValueError):
                load_cards(ids)
        conn.assert_not_called()
        response = conn.return_value.getresponse.return_value
        response.status = 200
        response.read.return_value = json.dumps({"name": "同名", "history": "私聊",
                                                 "system_prompt": "隐私", "dream": "旅行"}).encode()
        self.assertEqual(load_cards(["a", "b", "c"]), [{"name": "同名", "dream": "旅行"}] * 3)
        response.status = 302
        with self.assertRaises(ConnectionError):
            load_cards(["a", "b", "c"])
