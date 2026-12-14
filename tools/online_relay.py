"""Two-player UDP relay for Luigi's Mansion Recompiled (LMP7)."""
from __future__ import annotations
import argparse
from dataclasses import dataclass, field
import json
from pathlib import Path
import socket
import sqlite3
import time
import struct

PACKET = struct.Struct("!4sIIIfffII16sIIII")


GHOST = struct.Struct("!8I3f")
GHOST_UPDATE = int.from_bytes(b"LMG5", "big")
GHOST_REPLY = int.from_bytes(b"LMR5", "big")
GHOST_ROOM_QUERY = int.from_bytes(b"LMGQ", "big")
ROOM = struct.Struct("!4sIIII")
KEYS = struct.Struct("!4sIII8I")
BOSSES = struct.Struct("!4sIII")
MOTION = struct.Struct("!4sIIIIIf")
ORIENTED_MOTION = struct.Struct("!4sIIIIIf3I")
TREASURE = struct.Struct("!4sIII12I")
VOICE = struct.Struct("!4sIIIII")
ELEMENT = struct.Struct("!4sIIIIIII")
DECOR = struct.Struct("!4sIIIIIIIII")
CANDLE = struct.Struct("!4sIIIIIfff")


class Checkpoint:
    def __init__(self, path):
        self.db = None
        self.saved = {}
        if path is not None:
            path.parent.mkdir(parents=True, exist_ok=True)
            self.db = sqlite3.connect(path)
            self.db.execute(
                "CREATE TABLE IF NOT EXISTS progress ("
                "kind TEXT, identity TEXT, value TEXT, PRIMARY KEY (kind, identity))"
            )
            for kind, identity, value in self.db.execute("SELECT kind, identity, value FROM progress"):
                key = json.loads(identity)
                self.saved[kind, tuple(key) if isinstance(key, list) else key] = json.loads(value)

    def restore(self, kind):
        return {key: value for (category, key), value in self.saved.items() if category == kind}

    def write(self, kind, key, value):
        if self.db is None or self.saved.get((kind, key)) == value:
            return
        with self.db:
            self.db.execute(
                "INSERT OR REPLACE INTO progress VALUES (?, ?, ?)",
                (kind, json.dumps(key), json.dumps(value)),
            )
        self.saved[kind, key] = value

    def close(self):
        if self.db is not None:
            self.db.close()


def room_reply(ledger, data, pose):
    magic, seq, game_map, room, flags = ROOM.unpack(data)
    if (magic != b"LMS1" or game_map != 2 or room >= 128 or flags > 3
            or seq != pose[1] or (game_map, room) != pose[2:4]):
        return
    key = (pose[13] >> 8) & 3, room
    ledger[key] = ledger.get(key, 0) | flags
    return ROOM.pack(b"LMT1", seq, game_map, room, ledger[key])


def key_reply(ledger, data, pose):
    magic, seq, game_map, chunk, *words = KEYS.unpack(data)
    if (magic != b"LMK1" or seq != pose[1] or game_map != 2 or game_map != pose[2] or chunk > 1):
        return
    key = (pose[13] >> 8) & 3, chunk
    previous = ledger.get(key, [0] * 8)
    merged = [old | new for old, new in zip(previous, words)]
    for i in range(4):
        merged[i] &= ~merged[i + 4]
    ledger[key] = merged
    return KEYS.pack(b"LMU1", seq, game_map, chunk, *merged)


def boss_reply(ledger, data, pose):
    magic, seq, game_map, defeated = BOSSES.unpack(data)
    if magic != b"LMB1" or seq != pose[1] or game_map != pose[2] or defeated > 15:
        return
    settings = (pose[13] >> 8) & 3
    ledger[settings] = ledger.get(settings, 0) | defeated
    return BOSSES.pack(b"LMV1", seq, game_map, ledger[settings])


def decor_reply(ledger, data, pose, epoch):
    magic, seq, game_map, room, row, ticket, cursor, client_epoch, action, _ = DECOR.unpack(data)
    if (magic != b"LMD3" or seq != pose[1] or game_map != 2 or room >= 128
            or (game_map, room) != pose[2:4] or pose[13] & 0x80):
        return
    entries = ledger.setdefault(((pose[13] >> 8) & 3, room), {})
    if ticket:
        if client_epoch != epoch or ticket == 0xffffffff or row >= 65536 or action > 3:
            return
        entries.setdefault((row, action), ticket)
        return
    if row or action:
        return
    if client_epoch != epoch or cursor > len(entries):
        return DECOR.pack(b"LMD4", seq, game_map, room, 0, 0, 0, epoch, 0, 0)
    # Insertion order is the replay cursor. Retrying a claim never advances it.
    if cursor == len(entries):
        return DECOR.pack(b"LMD4", seq, game_map, room, 0, 0, cursor, epoch, 0, 0)
    (placement, kind), owner = list(entries.items())[cursor]
    return DECOR.pack(b"LMD4", seq, game_map, room, placement, owner, cursor, epoch, kind, 0)


def action_reply(data, sender, peer):
    if (sender[2:4] != peer[2:4] or (sender[13] | peer[13]) & 0x80
            or (sender[13] ^ peer[13]) & 0x300):
        return
    if len(data) == VOICE.size:
        magic, seq, game_map, room, ticket, sound = VOICE.unpack(data)
        if (magic == b"LMVO" and seq == sender[1] and (game_map, room) == sender[2:4]
                and ticket and 0x2800 <= sound <= 0x28ff):
            return VOICE.pack(b"LMVP", peer[1], game_map, room, ticket, sound)
    elif len(data) == ELEMENT.size:
        magic, seq, game_map, room, ticket, kind, row, message = ELEMENT.unpack(data)
        if (magic == b"LME1" and seq == sender[1] and (game_map, room) == sender[2:4]
                and ticket and 1 < kind < 0x29c8 // 0x1c and row < 65536 and 13 <= message <= 18):
            return ELEMENT.pack(b"LME2", peer[1], game_map, room, ticket, kind, row, message)
    elif len(data) == CANDLE.size:
        magic, seq, game_map, room, ticket, state, x, y, z = CANDLE.unpack(data)
        if (magic == b"LMF1" and seq == sender[1] and (game_map, room) == sender[2:4]
                and ticket and state in (1, 4) and all(abs(v) <= 1_000_000 for v in (x, y, z))):
            return CANDLE.pack(b"LMF2", peer[1], game_map, room, ticket, state, x, y, z)


CAPTURED, OWNER, REWARD = 1, 2, 4
SUCTION, BEAM, BODY, MAJOR, TARGET_PARTNER = 8, 16, 32, 64, 128
COOPERATIVE_PULL = 1 << 24
REPLICA_REPORT = 1 << 24  # Client-to-relay only.
DORMANT = 1 << 25  # The same bit is a previous-phase field for arena bosses.
ARENA_PHASES = {(10, 64): 22, (13, 213): 8, (11, 220): 13, (9, 221): 5, (9, 230): 27}
ARENA_ATTACK, ARENA_PREVIOUS_MASK = 1 << 31, 31 << 25
BOSS_ATTACK_BITS = ARENA_ATTACK | ARENA_PREVIOUS_MASK
COMBAT_BITS = SUCTION | BEAM | BODY | MAJOR | TARGET_PARTNER | 0x00FFFF00


@dataclass
class GhostState:
    hp: int
    position: tuple
    owner: tuple | None = None
    combat: int = 0
    captured: bool = False
    captor: tuple | None = None
    reports: dict = field(default_factory=dict)
    suction_until: float = 0.0
    resume_snapshot: bool = False


def ghost_reply(ledger, address, data, peers):
    magic, seq, game_map, room, kind, row, hp, combat, x, y, z = GHOST.unpack(data)
    pose = peers[address][1]
    lookup = combat == OWNER
    if lookup:
        combat = 0
    major = bool(combat & MAJOR)
    captured = bool(combat & CAPTURED)
    if (magic != GHOST_UPDATE or not 1 < kind < 0x29c8 // 0x1c or room > 255 or row >= 65536
            or not 0 <= hp <= (32767 if major else 99) or (captured and (game_map, kind) in ARENA_PHASES)
            or combat & ~(COMBAT_BITS | CAPTURED | BOSS_ATTACK_BITS | REPLICA_REPORT)
            or not all(abs(v) <= 1_000_000 for v in (x, y, z))):
        return
    replica = bool(combat & REPLICA_REPORT)
    if replica and (major or (game_map, room, kind) != (2, 42, 11) or not 0x4000 <= row < 0x4010):
        return
    dormant = not major and combat & ~REPLICA_REPORT == DORMANT
    if combat & BOSS_ATTACK_BITS and not dormant:
        phase = (combat >> 16) & 255
        previous = (combat >> 25) & 31
        remaining = (combat >> 8) & 7
        max_phase = ARENA_PHASES.get((game_map, kind), -1)
        volley_limit = 0
        if kind == 64 and (phase == 8 or (previous == 8 and phase in (9, 10))):
            volley_limit = 5
        elif kind == 230 and (phase == 19 or previous == 19):
            volley_limit = 3
        if (not combat & ARENA_ATTACK or not major or row != 0x7fff or phase > max_phase
                or (previous > max_phase and previous != 31) or remaining > volley_limit):
            return
    placement = game_map, room, kind, row
    key = ((pose[13] >> 8) & 3, *placement)
    if lookup:
        ghost = ledger.get(key)
        if ghost is None:
            return
        flags = CAPTURED | (ghost.combat & MAJOR) if ghost.captured else ghost.combat & ~BEAM
        if address == ghost.owner:
            flags |= OWNER
        if address == ghost.captor:
            flags |= REWARD
        return GHOST.pack(GHOST_REPLY, seq, *placement, ghost.hp, flags, *ghost.position)
    if key not in ledger:
        if dormant or replica:
            return
        if len(ledger) >= 4096:
            return
        ledger[key] = GhostState(hp, (x, y, z), address, combat)
    ghost = ledger[key]
    if bool(ghost.combat & MAJOR) != major:
        return
    now = time.monotonic()
    if ghost.resume_snapshot and not captured and not dormant:
        # Seed the first returning actor with the retained position and HP.
        # Its next native frame can take ownership from that position.
        ghost.resume_snapshot = False
        return GHOST.pack(GHOST_REPLY, seq, *placement, ghost.hp, ghost.combat, *ghost.position)
    if dormant and not ghost.captured:
        if address == ghost.owner:
            previous = ghost.reports.get(address)
            if previous is None or 0 < (seq - previous[0]) % (1 << 32) < (1 << 31):
                ghost.reports[address] = (seq, now, combat)
                ghost.combat = DORMANT
        flags = ghost.combat & ~BEAM
        if address == ghost.owner:
            flags |= OWNER
        return GHOST.pack(GHOST_REPLY, seq, *placement, ghost.hp, flags, *ghost.position)
    if not ghost.captured:
        previous = ghost.reports.get(address)
        fresh = previous is None or 0 < (seq - previous[0]) % (1 << 32) < (1 << 31)
        if fresh:
            ghost.reports[address] = (seq, now, combat)
            # Addresses change after a reconnect. Only fresh same-room reports can
            # retain ownership or influence the other player's flashlight state.
            for other, (_, time_seen, _) in list(ghost.reports.items()):
                peer = peers.get(other)
                if (peer is None or peer[1][2:4] != (game_map, room)
                        or (peer[1][13] & 0x380) != (pose[13] & 0x300)
                        or now - time_seen >= (0.8 if 0x4000 <= row < 0x7fff and not major else 0.24)):
                    del ghost.reports[other]
            owner_record = ghost.reports.get(ghost.owner)
            wants_suction = bool(combat & SUCTION) and not major
            if wants_suction and (owner_record is None or not owner_record[2] & SUCTION):
                ghost.owner = address
            elif owner_record is None:
                if not replica:
                    ghost.owner = address
            elif not replica and owner_record[2] & REPLICA_REPORT and not owner_record[2] & SUCTION and now >= ghost.suction_until:
                ghost.owner = address
            elif not major and now >= ghost.suction_until and not owner_record[2] & SUCTION:
                def distance_sq(player):
                    x_pos, _, z_pos = peers[player][1][4:7]
                    return (x_pos - ghost.position[0]) ** 2 + (z_pos - ghost.position[2]) ** 2

                eligible = [player for player, report in ghost.reports.items()
                            if not report[2] & (REPLICA_REPORT | DORMANT)]
                if eligible:
                    nearest = min(eligible, key=distance_sq)
                    if distance_sq(nearest) + 2500 < distance_sq(ghost.owner):
                        ghost.owner = nearest
            if wants_suction and address == ghost.owner:
                ghost.suction_until = now + 0.5
            if not major:
                if not replica or (address == ghost.owner and (wants_suction or captured)):
                    ghost.hp = min(hp, ghost.hp)
            elif ((combat ^ ghost.combat) & 0xFF0000) == 0:
                ghost.hp = min(hp, ghost.hp)
            if address == ghost.owner:
                if major and (combat ^ ghost.combat) & 0xFF0000:
                    ghost.hp = hp
                ghost.position, ghost.combat = (x, y, z), combat
            if captured and (not replica or address == ghost.owner):
                ghost.captured, ghost.captor, ghost.position, ghost.hp = True, address, (x, y, z), 0
                ghost.reports.clear()
    flags = (ghost.combat & ((COMBAT_BITS & ~BEAM) | BOSS_ATTACK_BITS))
    if any(other != address and report[2] & BEAM for other, report in ghost.reports.items()):
        flags |= BEAM
    if (not ghost.captured and address == ghost.owner and
            sum(bool(report[2] & SUCTION) for report in ghost.reports.values()) == 2):
        flags |= COOPERATIVE_PULL
    if ghost.captured:
        flags = CAPTURED | (ghost.combat & MAJOR)
    flags |= (OWNER if address == ghost.owner else 0) | (REWARD if address == ghost.captor else 0)
    return GHOST.pack(GHOST_REPLY, seq, *placement, ghost.hp, flags, *ghost.position)


def motion_replies(ledger, address, data, peers, now):
    oriented = data[:4] == b"LMA3"
    layout = ORIENTED_MOTION if oriented else MOTION
    magic, seq, game_map, room, identity, motion, frame, *rotation = layout.unpack(data)
    pose = peers[address][1]
    if (magic not in (b"LMA1", b"LMA3") or (seq, game_map, room) != pose[1:4] or
            not (motion < 160 or oriented and motion == 0xffffffff) or not 0 <= frame <= 2048 or
            any(angle > 0xffff for angle in rotation)):
        return
    if identity:
        key = ((pose[13] >> 8) & 3, game_map, room, identity >> 16, identity & 0xffff)
        ghost = ledger.get(key)
        if ghost is None or ghost.owner != address or ghost.captured:
            return
    reply_magic = b"LMA4" if oriented else b"LMA2"
    for other, (arrival, remote) in peers.items():
        if (other != address and now - arrival < 0.5 and remote[2:4] == pose[2:4] and
                not (remote[13] ^ pose[13]) & 0x300):
            yield layout.pack(reply_magic, remote[1], game_map, room, identity, motion, frame, *rotation), other


def room_ghosts(ledger, address, data, peers):
    _, seq, game_map, room, offset, *_ = GHOST.unpack(data)
    if game_map != 2 or offset > 64:
        return
    settings = (peers[address][1][13] >> 8) & 3
    entries = sorted(
        (key, ghost) for key, ghost in ledger.items()
        if key[:3] == (settings, game_map, room) and not ghost.combat & MAJOR
    )
    for key, ghost in entries[offset:offset + 8]:
        flags = CAPTURED if ghost.captured else ghost.combat & ~BEAM
        # A query only observes. In particular it cannot take ownership or
        # claim drops from a ghost the game has already caught.
        if ghost.owner == address:
            flags |= OWNER
        if ghost.captor == address:
            flags |= REWARD
        yield GHOST.pack(GHOST_REPLY, seq, *key[1:], ghost.hp, flags, *ghost.position)


@dataclass
class TreasureAccount:
    address: tuple
    reported: tuple
    received: list = field(default_factory=lambda: [0] * 12)


def treasure_reply(accounts, identities, address, data, peers, epoch, now):
    magic, seq, session_hi, session_lo, *counters = TREASURE.unpack(data)
    pose = peers[address][1]
    if (magic != b"LMM1" or seq != pose[1] or pose[2] != 2 or not (session_hi or session_lo)
            or any(counter > 0x7fffffff for counter in counters)):
        return
    identity = session_hi, session_lo
    account = accounts.get(identity)
    if account is None:
        if len(accounts) >= 128:
            inactive = next((key for key, entry in accounts.items() if entry.address not in peers), None)
            if inactive is None:
                return
            del accounts[inactive]
        account = accounts[identity] = TreasureAccount(address, tuple(counters))
    elif account.address != address:
        if account.address in peers:
            return
        account.address = address
    if any(value < previous for value, previous in zip(counters, account.reported)):
        return
    identities[address] = identity
    collected = [value - previous for value, previous in zip(counters, account.reported)]
    account.reported = tuple(counters)
    if any(collected):
        for other, (arrival, remote) in peers.items():
            remote_identity = identities.get(other)
            if (other == address or now - arrival >= 5 or remote[2] != 2
                    or (pose[13] ^ remote[13]) & 0x300 or remote_identity not in accounts):
                continue
            partner = accounts[remote_identity]
            if partner.address == other:
                partner.received = [min(total + delta, 0x7fffffff)
                                    for total, delta in zip(partner.received, collected)]
    return TREASURE.pack(b"LMM2", seq, *epoch, *account.received)


def restored_captures(checkpoint):
    # Captures restored from disk keep their class and don't pay another reward.
    captures = {}
    for key, value in checkpoint.restore("capture").items():
        combat, *position = value
        captures[key] = GhostState(0, tuple(position), combat=combat, captured=True)
    return captures


def pause_fights(ledger):
    for key, ghost in list(ledger.items()):
        if ghost.captured:
            continue
        if not ghost.hp or ghost.combat & (MAJOR | DORMANT):
            del ledger[key]
            continue
        ghost.owner = None
        ghost.reports.clear()
        ghost.suction_until = 0.0
        ghost.combat &= BODY | 0xff00
        ghost.resume_snapshot = True


def restored_decor(checkpoint):
    return {key: {(row, kind): 0xffffffff for row, kind in entries}
            for key, entries in checkpoint.restore("decor").items()}


def serve(server, checkpoint, ghost_count=1):
    peers = {}
    ledger = restored_captures(checkpoint)
    rooms = checkpoint.restore("room")
    keys = checkpoint.restore("keys")
    bosses = checkpoint.restore("boss")
    decor = restored_decor(checkpoint)
    decor_epoch = time.monotonic_ns() & 0xffffffff or 1
    mismatch_reported = False
    empty_since = None
    treasure_accounts = {}
    treasure_identities = {}
    treasure_epoch = divmod(time.time_ns(), 1 << 32)
    while True:
        data, address = server.recvfrom(65535)
        if len(data) == 12 and data[:4] == b"LMQ1":
            server.sendto(b"LMC1" + data[4:] + bytes([ghost_count]), address)
            continue
        now = time.monotonic()
        last_arrival = max((arrival for arrival, _ in peers.values()), default=None)
        for peer, (arrival, _) in list(peers.items()):
            if now - arrival >= 5:
                del peers[peer]
                treasure_identities.pop(peer, None)
                print(f"Joueur parti : {peer[0]}:{peer[1]}", flush=True)
        if len(peers) < 2:
            mismatch_reported = False
        if last_arrival is not None and not peers:
            empty_since = last_arrival + 5
            pause_fights(ledger)
        if empty_since is not None and now - empty_since >= 60:
            empty_since = None
            decor = restored_decor(checkpoint)
            decor_epoch = (decor_epoch + 1) & 0xffffffff or 1
            ledger.clear()
            ledger.update(restored_captures(checkpoint))
            if checkpoint.db is None:
                rooms.clear()
                keys.clear()
                bosses.clear()
        if (len(data) == MOTION.size and data[:4] == b"LMA1" or
                len(data) == ORIENTED_MOTION.size and data[:4] == b"LMA3"):
            if address in peers:
                for response, other in motion_replies(ledger, address, data, peers, now):
                    server.sendto(response, other)
            continue
        if len(data) == DECOR.size:
            if address in peers:
                pose = peers[address][1]
                response = decor_reply(decor, data, pose, decor_epoch)
                if response is None and DECOR.unpack(data)[5]:
                    key = (pose[13] >> 8) & 3, pose[3]
                    if key in decor:
                        checkpoint.write("decor", key, [list(entry) for entry in decor[key]])
                if response:
                    server.sendto(response, address)
            continue
        if len(data) == TREASURE.size:
            if address in peers:
                response = treasure_reply(treasure_accounts, treasure_identities, address, data,
                                          peers, treasure_epoch, now)
                if response:
                    server.sendto(response, address)
            continue
        if len(data) in (VOICE.size, ELEMENT.size, CANDLE.size):
            if address in peers:
                for other, (arrival, remote) in peers.items():
                    if other != address and now - arrival < 0.5:
                        response = action_reply(data, peers[address][1], remote)
                        if response:
                            server.sendto(response, other)
            continue
        if len(data) == BOSSES.size:
            if address in peers:
                response = boss_reply(bosses, data, peers[address][1])
                if response:
                    settings = (peers[address][1][13] >> 8) & 3
                    checkpoint.write("boss", settings, bosses[settings])
                    server.sendto(response, address)
            continue
        if len(data) == KEYS.size:
            if address in peers:
                response = key_reply(keys, data, peers[address][1])
                if response:
                    key = (peers[address][1][13] >> 8) & 3, KEYS.unpack(data)[3]
                    checkpoint.write("keys", key, keys[key])
                    server.sendto(response, address)
            continue
        if len(data) == ROOM.size:
            if address in peers:
                response = room_reply(rooms, data, peers[address][1])
                if response:
                    key = (peers[address][1][13] >> 8) & 3, ROOM.unpack(data)[3]
                    checkpoint.write("room", key, rooms[key])
                    server.sendto(response, address)
            continue
        if len(data) == GHOST.size:
            if address in peers and GHOST.unpack(data)[1:4] == peers[address][1][1:4]:
                if int.from_bytes(data[:4], "big") == GHOST_ROOM_QUERY:
                    for response in room_ghosts(ledger, address, data, peers):
                        server.sendto(response, address)
                    continue
                response = ghost_reply(ledger, address, data, peers)
                if response:
                    state = GHOST.unpack(response)
                    if state[7] & 1:
                        key = ((peers[address][1][13] >> 8) & 3, *state[2:6])
                        checkpoint.write("capture", key, [state[7] & MAJOR, *state[8:11]])
                    server.sendto(response, address)
            continue
        if len(data) != PACKET.size:
            continue
        state = PACKET.unpack(data)
        if state[0] != b"LMP7" or not all(abs(v) <= 1_000_000 for v in state[4:7]):
            continue
        if address not in peers and len(peers) >= 2:
            continue
        previous = peers.get(address)
        if previous and not 0 < (state[1] - previous[1][1]) % (1 << 32) < (1 << 31):
            continue
        if not previous or previous[1][2:4] != state[2:4]:
            name = state[9].split(b"\0", 1)[0].decode("ascii", "replace")
            name = "".join(ch for ch in name if ch.isprintable()) or "Luigi"
            print(f"{name} ({address[0]}:{address[1]}) : carte {state[2]}, piece {state[3]}", flush=True)
        peers[address] = now, state
        empty_since = None
        for other, (arrival, remote) in peers.items():
            if other == address or now - arrival >= 0.5:
                continue
            if (state[13] ^ remote[13]) & 0x300:
                if not mismatch_reported:
                    print("Multiplicateurs differents. Relancez les deux jeux avec la meme valeur.", flush=True)
                    mismatch_reported = True
                continue
            # The client acknowledges its own request and interpolates the peer's clock.
            server.sendto(PACKET.pack(remote[0], state[1], *remote[2:]), address)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--ghost-count", type=int, choices=range(1, 5), default=1)
    parser.add_argument("--checkpoint", type=Path, help="SQLite file for shared mansion progress")
    args = parser.parse_args()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            server.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        server.bind((args.bind, 27621))
        checkpoint = Checkpoint(args.checkpoint)
        print(f"Luigi relay listening on {args.bind}:27621", flush=True)
        try:
            serve(server, checkpoint, args.ghost_count)
        except KeyboardInterrupt:
            pass
        finally:
            checkpoint.close()
