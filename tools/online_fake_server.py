"""Loopback server that returns the pose of a scripted Luigi near player one."""

from collections import deque
import argparse
import math
import socket
import struct
import time

PACKET = struct.Struct("!4sIIIfffII")
ENDPOINT = ("127.0.0.1", 27621)


def run(ghost=False):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            server.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        server.bind(ENDPOINT)
        print(f"Fake Luigi server on UDP {ENDPOINT[0]}:{ENDPOINT[1]}", flush=True)
        anchors = {}
        histories = {}
        while True:
            data, peer = server.recvfrom(1024)
            if len(data) != PACKET.size:
                continue
            magic, sequence, game_map, room, x, y, z, yaw, sent_ms = PACKET.unpack(data)
            if magic != b"LMP2" or not all(abs(v) < 1_000_000 for v in (x, y, z)):
                continue
            now = time.monotonic()
            anchors = {key: value for key, value in anchors.items() if now - value[-1] < 2}
            histories = {key: queue for key, queue in histories.items() if key in anchors}
            previous = anchors.get(peer)
            if previous is None or previous[:2] != (game_map, room):
                print(f"Puppet for {peer[1]} in map {game_map}, room {room}", flush=True)
                histories[peer] = deque(maxlen=256)
                previous = (game_map, room, x, y, z, now, now)
            if ghost:
                history = histories[peer]
                history.append((now, x, y, z, yaw, sent_ms))
                anchors[peer] = (*previous[:-1], now)
                cutoff = now - 2
                while len(history) > 1 and history[1][0] <= cutoff:
                    history.popleft()
                if history[0][0] <= cutoff:
                    server.sendto(PACKET.pack(magic, sequence, game_map, room, *history[0][1:]), peer)
                continue
            _, _, x, y, z, start, _ = previous
            anchors[peer] = (game_map, room, x, y, z, start, now)
            t = now - start
            server.sendto(PACKET.pack(magic, sequence, game_map, room,
                                      x + 70 + 45 * math.sin(t * 2), y,
                                      z + 45 * math.cos(t * 2), yaw, int(now * 1000) & 0xFFFFFFFF), peer)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ghost", action="store_true", help="Replay your movements two seconds later")
    args = parser.parse_args()
    try:
        run(args.ghost)
    except KeyboardInterrupt:
        pass
