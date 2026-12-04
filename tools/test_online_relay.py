import time
import unittest

from online_relay import GHOST, GHOST_UPDATE, ghost_reply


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


if __name__ == "__main__":
    unittest.main()
