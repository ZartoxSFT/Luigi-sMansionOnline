from pathlib import Path
from tempfile import TemporaryDirectory
import time
import unittest

from online_relay import (
    BEAM, BODY, BOSSES, CANDLE, CAPTURED, ARENA_ATTACK, Checkpoint, COOPERATIVE_PULL, DECOR, DORMANT, ELEMENT, GHOST, GHOST_UPDATE, GHOST_ROOM_QUERY,
    KEYS, MAJOR, MOTION, ORIENTED_MOTION, OWNER, REPLICA_REPORT, REWARD, ROOM, SUCTION, TREASURE, VOICE,
    action_reply, boss_reply, decor_reply, ghost_reply, key_reply, motion_replies, pause_fights, restored_captures, room_ghosts, room_reply, treasure_reply,
)


class TreasureSharingTest(unittest.TestCase):
    def test_loot_is_credited_once_across_rooms_and_rejoins(self):
        alice = ("127.0.0.1", 21000)
        bob = ("127.0.0.1", 21001)
        bob_rejoined = ("127.0.0.1", 21002)
        peers, accounts, identities = {}, {}, {}
        now, epoch = 20, (1, 200)

        def send(address, player, seq, coins, bills=0, settings=0, room=42, packet_seq=None):
            peers[address] = (now, (b"LMP7", seq, 2, room, *([0] * 9), settings))
            packet = TREASURE.pack(b"LMM1", packet_seq if packet_seq is not None else seq,
                                   0, player, coins, bills, *([0] * 10))
            reply = treasure_reply(accounts, identities, address, packet, peers, epoch, now)
            if reply:
                return TREASURE.unpack(reply)[4:6]

        self.assertEqual(send(alice, 1, 1, 50), (0, 0))
        self.assertEqual(send(bob, 2, 1, 0, room=41), (0, 0))
        self.assertEqual(send(alice, 1, 2, 51), (0, 0))
        self.assertEqual(send(alice, 1, 3, 51), (0, 0))
        self.assertIsNone(send(alice, 1, 4, 70, packet_seq=3))
        self.assertIsNone(send(alice, 1, 5, 50))
        self.assertEqual(send(bob, 2, 2, 0, 2, room=41), (1, 0))
        self.assertEqual(send(alice, 1, 6, 51), (0, 2))

        del peers[bob]
        self.assertEqual(send(bob_rejoined, 2, 1, 0, 2), (1, 0))
        self.assertEqual(send(alice, 1, 7, 52), (0, 2))
        self.assertEqual(send(bob_rejoined, 2, 2, 0, 2), (2, 0))
        self.assertEqual(send(bob_rejoined, 2, 3, 0, 2, settings=0x100), (2, 0))
        self.assertEqual(send(alice, 1, 8, 53), (0, 2))
        self.assertEqual(send(bob_rejoined, 2, 4, 0, 2), (2, 0))


class FurnitureSearchTest(unittest.TestCase):
    def test_simultaneous_search_and_retries_keep_one_loot_owner(self):
        ledger = {}
        epoch = 5

        def request(room, row=0, ticket=0, cursor=0, request_epoch=epoch, *,
                    pose_room=None, settings=0):
            pose = (b"LMP7", 9, 2, room if pose_room is None else pose_room, *([0] * 9), settings)
            data = DECOR.pack(b"LMD3", 9, 2, room, row, ticket, cursor, request_epoch, 0, 0)
            response = decor_reply(ledger, data, pose, epoch)
            return DECOR.unpack(response)[4:8] if response else None

        self.assertEqual(request(3, cursor=50, request_epoch=4), (0, 0, 0, epoch))
        request(3, row=210, ticket=111, request_epoch=4)
        request(3, row=210, ticket=222, pose_room=4)
        self.assertEqual(request(3), (0, 0, 0, epoch))

        request(3, row=210, ticket=111)
        request(3, row=210, ticket=222)
        request(3, row=210, ticket=111)
        request(3, row=197, ticket=333)
        self.assertEqual(request(3), (210, 111, 0, epoch))
        self.assertEqual(request(3), (210, 111, 0, epoch))
        self.assertEqual(request(3, cursor=1), (197, 333, 1, epoch))
        self.assertEqual(request(3, cursor=2), (0, 0, 2, epoch))
        self.assertEqual(request(4), (0, 0, 0, epoch))
        self.assertEqual(request(3, settings=0x100), (0, 0, 0, epoch))


    def test_vase_and_script_actions_replay_with_one_owner_per_action(self):
        ledger = {}
        pose = (b"LMP7", 9, 2, 6, *([0] * 10))

        def report(row, ticket, action, cursor=0):
            return decor_reply(
                ledger, DECOR.pack(b"LMD3", 9, 2, 6, row, ticket, cursor, 5, action, 0), pose, 5,
            )

        report(94, 101, 1)
        report(94, 102, 1)
        report(94, 103, 1)
        report(96, 201, 2)
        report(96, 202, 2)
        report(96, 301, 3)
        report(97, 401, 4)
        self.assertEqual(DECOR.unpack(report(0, 0, 0))[4:9], (94, 101, 0, 5, 1))
        self.assertEqual(DECOR.unpack(report(0, 0, 0, 1))[4:9], (96, 201, 1, 5, 2))
        self.assertEqual(DECOR.unpack(report(0, 0, 0, 2))[4:9], (96, 301, 2, 5, 3))
        self.assertEqual(DECOR.unpack(report(0, 0, 0, 3))[4:9], (0, 0, 3, 5, 0))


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


class CombatReplicationTest(unittest.TestCase):
    def setUp(self):
        self.a, self.b = ("127.0.0.1", 20100), ("127.0.0.1", 20101)
        now = time.monotonic()
        pose = (b"LMP7", 1, 2, 42, *([0] * 10))
        self.peers = {self.a: (now, pose), self.b: (now, pose)}
        self.ledger = {}

    def send(self, player, seq, hp, flags, x=0, row=0x9381):
        report = GHOST.pack(GHOST_UPDATE, seq, 2, 42, 11, row, hp, flags, x, 0, 0)
        return GHOST.unpack(ghost_reply(self.ledger, player, report, self.peers))

    def test_suction_keeps_one_owner_and_beam_goes_to_its_partner(self):
        self.assertTrue(self.send(self.a, 1, 15, BODY | BEAM)[7] & OWNER)
        reply = self.send(self.b, 1, 14, BODY | SUCTION, 18)
        self.assertEqual(reply[6:9], (14, BODY | BEAM | OWNER | SUCTION, 18))
        reply = self.send(self.a, 2, 12, BODY | SUCTION, 42)
        self.assertEqual(reply[6:9], (12, BODY | SUCTION, 18))
        self.assertEqual(self.send(self.b, 2, 13, BODY | SUCTION, 23)[6:9], (12, BODY | SUCTION | OWNER | COOPERATIVE_PULL, 23))

    def test_ordinary_ghost_moves_to_nearest_owner_and_lookup_does_not_vote(self):
        for address, x in ((self.a, 0), (self.b, 500)):
            now, pose = self.peers[address]
            self.peers[address] = now, (*pose[:4], x, 0, 0, *pose[7:])
        self.assertEqual(self.send(self.a, 1, 20, BODY, 460)[7] & OWNER, OWNER)
        self.assertEqual(self.send(self.b, 1, 20, BODY, 462)[7] & OWNER, OWNER)
        lookup = self.send(self.a, 2, 0, OWNER)
        self.assertEqual(lookup[6:9], (20, BODY, 462))
        self.assertEqual(self.send(self.a, 2, 18, BODY | SUCTION, 410)[7] & OWNER, OWNER)
        self.assertEqual(self.send(self.b, 2, 18, BODY, 470)[6:9], (18, BODY | SUCTION, 410))
        self.send(self.a, 3, 0, CAPTURED, 410)
        self.assertEqual(self.send(self.b, 3, 0, OWNER)[7], CAPTURED)

    def test_dormant_ghost_keeps_its_identity_health_and_position(self):
        self.assertIsNone(ghost_reply(
            self.ledger, self.a,
            GHOST.pack(GHOST_UPDATE, 1, 2, 42, 11, 0x9381, 0, DORMANT, 0, 0, 0),
            self.peers,
        ))
        self.assertEqual(self.send(self.a, 2, 13, BODY, 420)[6:9], (13, BODY | OWNER, 420))
        self.assertEqual(self.send(self.a, 3, 0, DORMANT)[6:9], (13, DORMANT | OWNER, 420))
        self.assertEqual(self.send(self.b, 3, 0, OWNER)[6:9], (13, DORMANT, 420))
        self.assertEqual(self.send(self.a, 2, 13, BODY, 40)[6:9], (13, DORMANT | OWNER, 420))
        self.assertEqual(self.send(self.a, 4, 13, BODY | (100 << 8), 426)[6:9],
                         (13, BODY | (100 << 8) | OWNER, 426))
        self.assertEqual(self.send(self.b, 4, 0, OWNER)[6:9], (13, BODY | (100 << 8), 426))

    def test_short_reconnect_retains_health_and_position_without_old_suction(self):
        self.send(self.a, 1, 13, BODY | SUCTION, 420)
        self.send(self.a, 1, 100, MAJOR, 100, row=0x9382)
        self.send(self.a, 1, 0, CAPTURED, 105, row=0x9383)
        pause_fights(self.ledger)
        self.assertNotIn((0, 2, 42, 11, 0x9382), self.ledger)
        self.assertEqual(self.send(self.b, 2, 0, OWNER, row=0x9383)[7], CAPTURED)
        self.assertEqual(self.send(self.b, 2, 20, BODY, 600)[6:9], (13, BODY, 420))
        self.assertEqual(self.send(self.b, 3, 13, BODY, 420)[6:9],
                         (13, BODY | OWNER, 420))

    def test_late_peer_can_pull_room_ghosts_without_claiming_ownership(self):
        self.send(self.a, 1, 13, BODY | SUCTION, 420, row=0x4000)
        self.send(self.a, 1, 12, BODY, 750, row=0x4001)
        self.send(self.a, 2, 0, CAPTURED, 750, row=0x4001)
        self.send(self.a, 1, 100, MAJOR, 900, row=0x7fff)
        query = GHOST.pack(GHOST_ROOM_QUERY, 2, 2, 42, 0, 0, 0, 0, 0, 0, 0)
        states = [GHOST.unpack(packet) for packet in room_ghosts(self.ledger, self.b, query, self.peers)]
        self.assertEqual([(state[5], state[6], state[7], state[8]) for state in states],
                         [(0x4000, 13, BODY | SUCTION, 420), (0x4001, 0, CAPTURED, 750)])
        self.assertEqual(self.send(self.a, 2, 12, BODY | SUCTION, 421, row=0x4000)[7] & OWNER, OWNER)

    def test_late_replica_cannot_replace_visible_owner_with_hidden_state(self):
        for address, x in ((self.a, 0), (self.b, 500)):
            now, pose = self.peers[address]
            self.peers[address] = now, (*pose[:4], x, 0, 0, *pose[7:])
        row = 0x4000
        self.assertIsNone(ghost_reply(
            self.ledger, self.b,
            GHOST.pack(GHOST_UPDATE, 1, 2, 42, 11, row, 10, BODY | REPLICA_REPORT, 500, 0, 0),
            self.peers,
        ))
        self.assertEqual(self.send(self.a, 1, 10, BODY, 500, row=row)[7], BODY | OWNER)
        self.assertEqual(self.send(self.b, 2, 1, REPLICA_REPORT, 499, row=row)[6:9], (10, BODY, 500))
        self.assertEqual(self.send(self.b, 3, 0, DORMANT | REPLICA_REPORT, 0, row=row)[6:9], (10, BODY, 500))
        self.assertEqual(self.send(self.b, 4, 0, CAPTURED | REPLICA_REPORT, 499, row=row)[6:9], (10, BODY, 500))
        self.assertEqual(self.send(self.a, 2, 10, BODY, 510, row=row)[6:9], (10, BODY | OWNER, 510))
        self.assertEqual(self.send(self.b, 5, 9, BODY | SUCTION | REPLICA_REPORT, 510, row=row)[7],
                         BODY | SUCTION | OWNER)

    def test_only_ghost_owner_can_send_actor_angles_and_motion(self):
        self.send(self.a, 1, 13, BODY, 420, row=0x4000)
        identity = (11 << 16) | 0x4000
        now = time.monotonic()
        rotation = (0x1234, 0xabcd, 0xfffe)
        report = ORIENTED_MOTION.pack(b"LMA3", 1, 2, 42, identity, 4, 12.5, *rotation)
        self.assertEqual(list(motion_replies(self.ledger, self.a, report, self.peers, now)),
                         [(ORIENTED_MOTION.pack(b"LMA4", 1, 2, 42, identity, 4, 12.5, *rotation), self.b)])
        self.assertEqual(list(motion_replies(self.ledger, self.b, report, self.peers, now)), [])

        no_key = ORIENTED_MOTION.pack(b"LMA3", 1, 2, 42, identity, 0xffffffff, 0, *rotation)
        self.assertEqual(len(list(motion_replies(self.ledger, self.a, no_key, self.peers, now))), 1)
        invalid = ORIENTED_MOTION.pack(b"LMA3", 1, 2, 42, identity, 4, 12.5, 0, 0x10000, 0)
        self.assertEqual(list(motion_replies(self.ledger, self.a, invalid, self.peers, now)), [])

        legacy = MOTION.pack(b"LMA1", 1, 2, 42, identity, 4, 12.5)
        self.assertEqual(list(motion_replies(self.ledger, self.a, legacy, self.peers, now)),
                         [(MOTION.pack(b"LMA2", 1, 2, 42, identity, 4, 12.5), self.b)])
        arrival, pose = self.peers[self.b]
        self.peers[self.b] = arrival, (*pose[:3], 41, *pose[4:])
        self.assertEqual(list(motion_replies(self.ledger, self.a, report, self.peers, now)), [])

    def test_major_hp_is_shared_only_in_matching_phase(self):
        phase_one, phase_two = 1 << 16, 2 << 16
        self.send(self.a, 1, 100, MAJOR | phase_one)
        self.assertEqual(self.send(self.b, 1, 10, MAJOR | phase_two)[6], 100)
        self.assertEqual(self.send(self.b, 2, 64, MAJOR | phase_one)[6], 64)
        self.assertEqual(self.send(self.a, 2, 120, MAJOR | phase_two)[6], 120)

    def test_only_chauncey_authority_controls_volley_snapshot(self):
        for address, (arrival, pose) in self.peers.items():
            self.peers[address] = arrival, (*pose[:2], 10, 0, *pose[4:])

        def send(player, sequence, flags, kind=64):
            data = GHOST.pack(GHOST_UPDATE, sequence, 10, 0, kind, 0x7fff, 100, flags, 0, 0, 0)
            response = ghost_reply(self.ledger, player, data, self.peers)
            return GHOST.unpack(response)[7] if response else None

        def volley(remaining, phase=8, previous=7):
            return MAJOR | ARENA_ATTACK | (previous << 25) | (phase << 16) | (3 << 11) | (remaining << 8)

        self.assertEqual(send(self.a, 1, volley(5)), OWNER | volley(5))
        self.assertEqual(send(self.b, 1, volley(3)), volley(5))
        self.assertEqual(send(self.a, 2, volley(4)), OWNER | volley(4))
        end = volley(0, phase=10, previous=8)
        self.assertEqual(send(self.a, 3, end), OWNER | end)
        self.assertEqual(send(self.b, 2, volley(4)), end)
        self.assertIsNone(send(self.b, 3, volley(7)))
        self.assertIsNone(send(self.b, 3, volley(1, phase=10)))
        early_recovery = volley(2, phase=9, previous=8)
        self.assertEqual(send(self.a, 4, early_recovery), OWNER | early_recovery)
        self.assertEqual(send(self.b, 3, volley(4)), early_recovery)
        self.assertIsNone(send(self.b, 3, volley(3), kind=213))

    def test_arena_phase_metadata_stays_with_its_boss_and_map(self):
        for arena, enemy, current, previous, remaining in (
            (13, 213, 3, 2, 0), (11, 220, 8, 7, 0),
            (9, 221, 1, 2, 0), (9, 230, 19, 18, 2),
        ):
            with self.subTest(arena=arena, enemy=enemy):
                flags = ARENA_ATTACK | MAJOR | (previous << 25) | (current << 16) | (remaining << 8)
                packet = GHOST.pack(GHOST_UPDATE, 1, arena, 0, enemy, 0x7fff, 100, flags, 0, 0, 0)
                response = ghost_reply(self.ledger, self.a, packet, self.peers)
                self.assertEqual(GHOST.unpack(response)[7], OWNER | flags)
                bad_phase = (flags & ~(255 << 16)) | (30 << 16)
                self.assertIsNone(ghost_reply(
                    self.ledger, self.a,
                    GHOST.pack(GHOST_UPDATE, 2, arena, 0, enemy, 0x7fff, 100, bad_phase, 0, 0, 0),
                    self.peers,
                ))

    def test_checkpoint_round_trip_never_awards_a_restored_capture(self):
        key = (0, 2, 42, 11, 0x9381)
        with TemporaryDirectory() as folder:
            path = Path(folder) / "mansion.sqlite3"
            db = Checkpoint(path)
            db.write("capture", key, [MAJOR, 10, 0, 5])
            db.write("room", (0, 42), 3)
            db.write("keys", (0, 1), [1, 0, 0, 0, 0, 0, 0, 0])
            db.write("boss", 0, 2)
            db.close()
            db = Checkpoint(path)
            self.assertEqual(db.restore("room"), {(0, 42): 3})
            self.assertEqual(db.restore("keys")[(0, 1)][0], 1)
            self.assertEqual(db.restore("boss"), {0: 2})
            self.ledger = restored_captures(db)
            db.close()
        response = self.send(self.b, 1, 100, MAJOR)
        self.assertEqual(response[6:], (0, CAPTURED | MAJOR, 10, 0, 5))
        self.assertEqual(self.send(self.b, 2, 0, CAPTURED | MAJOR)[7] & REWARD, 0)


class SharedProgressTest(unittest.TestCase):
    @staticmethod
    def pose(seq, game_map=2, room=41, flags=0x80000000):
        return (b"LMP7", seq, game_map, room, *([0] * 9), flags)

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
