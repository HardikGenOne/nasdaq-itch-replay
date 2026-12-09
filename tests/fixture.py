"""Generate small deterministic ITCH 5.0 files for tests and benchmarks."""

import argparse
import random
import struct


def frame(kind, payload=b"", *, locate=7, timestamp=1):
    header = kind.encode("ascii") + struct.pack(">HH", locate, 0)
    message = header + timestamp.to_bytes(6, "big") + payload
    return struct.pack(">H", len(message)) + message


def directory(symbol=b"DEMO", locate=7):
    fields = struct.pack(">8sccIcc2scccccIc", symbol.ljust(8), b"Q", b"N", 100,
                         b"N", b"C", b"  ", b"P", b"N", b"N", b"N", b"N", 0, b"N")
    return frame("R", fields, locate=locate)


def add(order, side, shares, price, *, attributed=False, locate=7, timestamp=1):
    stock = b"OTHER   " if locate == 8 else b"DEMO    "
    payload = struct.pack(">QcI8sI", order, side, shares, stock, price)
    if attributed:
        payload += b"MMID"
    return frame("F" if attributed else "A", payload, locate=locate, timestamp=timestamp)


def demo():
    return b"".join([
        directory(), directory(b"OTHER", 8),
        add(99, b"B", 1, 5_000_000, locate=8),
        add(1, b"B", 10, 1_000_000, timestamp=2),
        add(2, b"S", 12, 1_010_000, attributed=True, timestamp=3),
        add(3, b"B", 7, 1_000_000, timestamp=4),
        add(4, b"B", 9, 990_000, timestamp=5),
        frame("P", bytes(33), timestamp=6),
        frame("E", struct.pack(">QIQ", 1, 4, 15), timestamp=7),
        frame("X", struct.pack(">QI", 3, 2), timestamp=8),
        frame("U", struct.pack(">QQII", 2, 5, 8, 1_020_000), timestamp=9),
        frame("C", struct.pack(">QIQcI", 1, 6, 16, b"N", 1_001_000), timestamp=10),
        frame("D", struct.pack(">Q", 3), timestamp=11),
        frame("D", struct.pack(">Q", 4), timestamp=12),
        frame("D", struct.pack(">Q", 5), timestamp=13),
    ])


def workload(output, cycles, depth):
    randomizer = random.Random(42)
    active = []
    output.write(directory())
    output.write(directory(b"OTHER", 8))
    for slot in range(depth):
        side = b"B" if slot % 2 == 0 else b"S"
        price = 1_000_000 - slot % 127 if side == b"B" else 1_010_000 + slot % 127
        order = (slot + 1) * 1024
        active.append((order, side, price))
        output.write(add(order, side, 100, price))
    for step in range(cycles):
        # Alternate between updates concentrated in a small set of orders
        # and updates spread across the whole active book.
        window = min(32, depth) if (step // 512) % 2 == 0 else depth
        slot = randomizer.randrange(window)
        old, side, price = active[slot]
        order = (depth + step + 1) * 1024
        timestamp = step + 2
        if step % 4 == 0:
            output.write(frame("U", struct.pack(">QQII", old, order, 100, price),
                               timestamp=timestamp))
        else:
            if step % 4 == 1:
                output.write(frame("X", struct.pack(">QI", old, 25), timestamp=timestamp))
            output.write(frame("D", struct.pack(">Q", old), timestamp=timestamp))
            output.write(add(order, side, 100, price, timestamp=timestamp))
        if step % 16 == 0:
            output.write(frame("P", bytes(33), locate=8, timestamp=timestamp))
        active[slot] = (order, side, price)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("output")
    parser.add_argument("--cycles", type=int, default=0)
    parser.add_argument("--depth", type=int, default=128)
    args = parser.parse_args()
    if args.cycles < 0 or args.depth < 1:
        parser.error("cycles must be non-negative and depth positive")
    with open(args.output, "wb") as file:
        if args.cycles:
            workload(file, args.cycles, args.depth)
        else:
            file.write(demo())
