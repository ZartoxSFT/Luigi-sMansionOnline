"""Two-player UDP relay for Luigi's Mansion Recompiled (LMP4)."""
import argparse
import socket
import time
import struct

PACKET = struct.Struct("!4sIIIfffII16sIIII")


GHOST = struct.Struct("!8I3f")
GHOST_UPDATE = int.from_bytes(b"LMG2", "big")
GHOST_REPLY = int.from_bytes(b"LMR2", "big")


def ghost_reply(ledger, address, data, peers):
    magic, seq, game_map, room, kind, row, hp, captured, x, y, z = GHOST.unpack(data)
    if (magic != GHOST_UPDATE or room > 255 or row >= 65536 or hp >= 100
            or captured > 1 or not all(abs(v) <= 1_000_000 for v in (x, y, z))):
        return
    placement = game_map, room, kind, row
    key = (peers[address][1][13] >> 8, *placement)
    if key not in ledger:
        if len(ledger) >= 4096:
            return
        ledger[key] = address, seq, hp, None, (x, y, z)
    owner, previous, life, captor, position = ledger[key]
    if captor is None:
        owner_state = peers.get(owner)
        if (owner_state is None or owner_state[1][2:4] != (game_map, room)
                or owner_state[1][13] & 0x80
                or time.monotonic() - owner_state[0] >= 0.5):
            owner, previous, position = address, seq, (x, y, z)
        if address == owner and 0 < (seq - previous) % (1 << 32) < (1 << 31):
            previous, position = seq, (x, y, z)
        if captured:
            captor, position = address, (x, y, z)
    life = 0 if captor is not None else min(hp, life)
    ledger[key] = owner, previous, life, captor, position
    flags = int(captor is not None) | (2 if address == owner else 0) | (4 if address == captor else 0)
    return GHOST.pack(GHOST_REPLY, seq, *placement, life, flags, *position)


def serve(server):
    peers = {}
    ledger = {}
    mismatch_reported = False
    while True:
        data, address = server.recvfrom(65535)
        now = time.monotonic()
        for peer, (arrival, _) in list(peers.items()):
            if now - arrival >= 5:
                del peers[peer]
                print(f"Joueur parti : {peer[0]}:{peer[1]}", flush=True)
        if len(peers) < 2:
            mismatch_reported = False
        if not peers:
            ledger.clear()
        if len(data) == GHOST.size:
            if address in peers and GHOST.unpack(data)[2:4] == peers[address][1][2:4]:
                response = ghost_reply(ledger, address, data, peers)
                if response:
                    server.sendto(response, address)
            continue
        if len(data) != PACKET.size:
            continue
        state = PACKET.unpack(data)
        if state[0] != b"LMP4" or not all(abs(v) <= 1_000_000 for v in state[4:7]):
            continue
        if state[13] >> 8 > 2:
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
        for other, (arrival, remote) in peers.items():
            if other == address or now - arrival >= 0.5:
                continue
            if state[13] >> 8 != remote[13] >> 8:
                if not mismatch_reported:
                    print("Multiplicateurs differents. Relancez les deux jeux avec la meme valeur.", flush=True)
                    mismatch_reported = True
                continue
            # The client acknowledges its own request and interpolates the peer's clock.
            server.sendto(PACKET.pack(remote[0], state[1], *remote[2:]), address)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="0.0.0.0")
    args = parser.parse_args()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            server.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        server.bind((args.bind, 27621))
        print(f"Luigi relay listening on {args.bind}:27621", flush=True)
        try:
            serve(server)
        except KeyboardInterrupt:
            pass
