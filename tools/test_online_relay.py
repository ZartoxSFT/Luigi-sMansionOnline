import time
import unittest

from online_relay import (
    BOSSES, CANDLE, ELEMENT, GHOST, GHOST_UPDATE, KEYS, ROOM, VOICE,
    action_reply, boss_reply, ghost_reply, key_reply, room_reply,
)


class CaptureRewardTest(unittest.TestCase):
    def test_only_first_captor_receives_reward(self):
        ledger = {}
        a, b = ("127.0.0.1", 20100), ("127.0.0.1", 20101)
        now = time.monotonic()
        pose = (None, None, 2, 41, *([0] * 10))
        peers = {a: (now, pose), b: (now, pose)}

        def report(player, sequence, row, hp, captured, x=0):
            data = GHOST.pack(GHOST_UPDATE, sequence, 2, 41, 11, row, hp, captured, x, 0, 0)
            return GHOST.unpack(ghost_reply(ledger, player, data, peers))[6:9]

        self.assertEqual(report(a, 1, 93, 10, 0), (10, 2, 0))
        self.assertEqual(report(b, 1, 93, 0, 1, 200), (0, 5, 200))
        self.assertEqual(report(a, 2, 93, 0, 1), (0, 3, 200))
        self.assertEqual(report(b, 2, 93, 0, 1), (0, 5, 200))
        self.assertEqual(report(a, 3, 94, 0, 1), (0, 7, 0))


class SharedProgressTest(unittest.TestCase):
    @staticmethod
    def pose(seq, game_map=2, room=41, flags=0x80000000):
        return (b"LMP4", seq, game_map, room, *([0] * 9), flags)

    def test_room_light_waits_for_matching_pose_and_survives_rejoin(self):
        ledger = {}
        self.assertIsNone(room_reply(ledger, ROOM.pack(b"LMS1", 1, 2, 41, 1), self.pose(2)))
        self.assertIsNone(room_reply(ledger, ROOM.pack(b"LMS1", 2, 2, 40, 1), self.pose(2)))
        self.assertEqual(ROOM.unpack(room_reply(ledger, ROOM.pack(b"LMS1", 2, 2, 41, 1), self.pose(2)))[-1], 1)
        self.assertEqual(ROOM.unpack(room_reply(ledger, ROOM.pack(b"LMS1", 1, 2, 41, 0), self.pose(1)))[-1], 1)
        self.assertEqual(ROOM.unpack(room_reply(ledger, ROOM.pack(b"LMS1", 2, 2, 41, 2), self.pose(2)))[-1], 3)

    def test_consumed_key_cannot_be_restored_by_an_old_inventory(self):
        ledger = {}
        held = [0x01000000, 0, 0, 0]
        empty = [0] * 4
        grant = KEYS.pack(b"LMK1", 1, 2, 0, *held, *empty)
        spend = KEYS.pack(b"LMK1", 2, 2, 0, *empty, *held)
        self.assertEqual(KEYS.unpack(key_reply(ledger, grant, self.pose(1)))[4:8], tuple(held))
        self.assertEqual(KEYS.unpack(key_reply(ledger, spend, self.pose(2)))[4:8], tuple(empty))
        self.assertEqual(KEYS.unpack(key_reply(ledger, grant, self.pose(1)))[4:], tuple(empty + held))
        self.assertEqual(KEYS.unpack(key_reply(ledger, grant, self.pose(1, flags=0x100)))[4:8], tuple(held))

    def test_boss_results_merge_separately_and_reject_invalid_masks(self):
        ledger = {}
        self.assertIsNone(boss_reply(ledger, BOSSES.pack(b"LMB1", 1, 10, 16), self.pose(1, 10)))
        boss_reply(ledger, BOSSES.pack(b"LMB1", 1, 10, 1), self.pose(1, 10))
        response = boss_reply(ledger, BOSSES.pack(b"LMB1", 2, 13, 2), self.pose(2, 13))
        self.assertEqual(BOSSES.unpack(response), (b"LMV1", 2, 13, 3))

    def test_puppet_actions_route_only_to_the_same_room(self):
        sender, peer = self.pose(2), self.pose(5)
        voice = VOICE.pack(b"LMVO", 2, 2, 41, 12, 0x2810)
        fire = ELEMENT.pack(b"LME1", 2, 2, 41, 13, 11, 93, 13)
        candle = CANDLE.pack(b"LMF1", 2, 2, 41, 14, 4, 20, 10, 30)
        self.assertEqual(VOICE.unpack(action_reply(voice, sender, peer))[:2], (b"LMVP", 5))
        self.assertEqual(ELEMENT.unpack(action_reply(fire, sender, peer)), (b"LME2", 5, 2, 41, 13, 11, 93, 13))
        self.assertEqual(CANDLE.unpack(action_reply(candle, sender, peer)), (b"LMF2", 5, 2, 41, 14, 4, 20, 10, 30))
        self.assertIsNone(action_reply(voice, sender, self.pose(5, room=42)))
        self.assertIsNone(action_reply(fire, sender, self.pose(5, flags=0x80)))
        self.assertIsNone(action_reply(ELEMENT.pack(b"LME1", 2, 2, 41, 13, 11, 93, 19), sender, peer))
        self.assertIsNone(action_reply(CANDLE.pack(b"LMF1", 2, 2, 41, 14, 1, float("nan"), 10, 30), sender, peer))


if __name__ == "__main__":
    unittest.main()
