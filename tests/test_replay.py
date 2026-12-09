"""Integration coverage for the public replay CLI."""

import csv
import io
import struct
import subprocess
import sys
import unittest

from fixture import add, demo, directory, frame, workload

BINARY = sys.argv.pop(1)


def run(command, data, symbol="DEMO", *args):
    return subprocess.run([BINARY, command, "-", symbol, *args], input=data,
                          capture_output=True, check=False)


class ReplayTest(unittest.TestCase):
    def test_expected_quotes(self):
        result = run("replay", demo())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.decode().splitlines(), [
            "timestamp_ns,bid_price_1e4,bid_shares,ask_price_1e4,ask_shares",
            "2,1000000,10,,",
            "3,1000000,10,1010000,12",
            "4,1000000,17,1010000,12",
            "7,1000000,13,1010000,12",
            "8,1000000,11,1010000,12",
            "9,1000000,11,1020000,8",
            "10,1000000,5,1020000,8",
            "11,990000,9,1020000,8",
            "12,,,1020000,8",
            "13,,,,",
        ])
        self.assertEqual(result.stdout, run("replay", demo()).stdout)

    def test_verify_and_limit(self):
        result = run("verify", demo())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"frames=15 updates=11 peak_active_orders=4 final_active_orders=0", result.stderr)
        limited = run("verify", demo(), "DEMO", "4", "5")
        self.assertEqual(limited.returncode, 0, limited.stderr)
        self.assertIn(b"stop=frame_limit end_of_messages=no", limited.stderr)
        complete = run("verify", demo() + frame("S", b"C", locate=0, timestamp=14))
        self.assertEqual(complete.returncode, 0, complete.stderr)
        self.assertIn(b"stop=eof end_of_messages=yes", complete.stderr)

    def test_churn_at_capacity(self):
        data = io.BytesIO()
        workload(data, cycles=12000, depth=127)
        result = run("verify", data.getvalue(), "DEMO", "127")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"peak_active_orders=127 final_active_orders=127", result.stderr)

    def test_large_level_and_same_price_replace(self):
        maximum = (1 << 32) - 1
        data = b"".join([
            directory(),
            add(0, b"B", maximum, 10_000, timestamp=2),
            add(2, b"B", maximum, 10_000, timestamp=3),
            frame("U", struct.pack(">QQII", 0, 3, maximum, 10_000), timestamp=4),
            frame("D", struct.pack(">Q", 2), timestamp=5),
        ])
        result = run("replay", data, "DEMO", "2")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.decode().splitlines()[1:], [
            "2,10000,4294967295,,",
            "3,10000,8589934590,,",
            "5,10000,4294967295,,",
        ])
        verified = run("verify", data, "DEMO", "2")
        self.assertEqual(verified.returncode, 0, verified.stderr)

    def test_benchmark_checksums_agree(self):
        result = run("bench", demo(), "DEMO", "4")
        self.assertEqual(result.returncode, 0, result.stderr)
        rows = list(csv.DictReader(io.StringIO(result.stdout.decode())))
        self.assertEqual(len(rows), 4)
        self.assertEqual(len({row["checksum"] for row in rows}), 1)
        self.assertEqual([int(row["operations"]) for row in rows], [11, 11, 15, 15])

    def test_invalid_input(self):
        valid = directory() + add(1, b"B", 10, 1_000_000)
        cases = [
            (valid + b"\x00", "DEMO", "4", b"truncated or unreadable ITCH frame header"),
            (valid + b"\x00\x01", "DEMO", "4", b"truncated or unreadable ITCH frame payload"),
            (valid + b"\x00\x00", "DEMO", "4", b"zero-length ITCH frame"),
            (valid + frame("U"), "DEMO", "4", b"invalid length"),
            (valid + add(1, b"B", 1, 1_000_000), "DEMO", "4", b"duplicate order"),
            (valid + add(2, b"B", 1, 1_000_000), "DEMO", "1", b"capacity exceeded"),
            (valid + frame("D", struct.pack(">Q", 2)), "DEMO", "4", b"unknown order"),
            (valid + frame("X", struct.pack(">QI", 1, 11)), "DEMO", "4", b"invalid reduction"),
            (valid + frame("U", struct.pack(">QQII", 1, 1, 1, 1)), "DEMO", "4", b"duplicate replacement"),
            (directory(), "DEMO", "4", b"no order updates"),
            (valid, "MISSING", "4", b"symbol not found"),
        ]
        for data, symbol, capacity, error in cases:
            with self.subTest(error=error):
                result = run("verify", data, symbol, capacity)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn(error, result.stderr)


if __name__ == "__main__":
    unittest.main()
