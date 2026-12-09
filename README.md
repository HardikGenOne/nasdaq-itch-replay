# Nasdaq ITCH Replay

[![Build and test](https://github.com/HardikGenOne/nasdaq-itch-replay/actions/workflows/test.yml/badge.svg)](https://github.com/HardikGenOne/nasdaq-itch-replay/actions/workflows/test.yml)

A single-threaded C++20 market data replay engine. It reads Nasdaq TotalView-ITCH 5.0 binary recordings, reconstructs the displayed order book for one symbol, and emits best bid and offer changes as CSV.

```text
Length-prefixed ITCH frames → symbol-filtered decoder → order index + price levels → quote
```

## Run the demo

Requires a C++20 compiler, Make, and Python 3 for generated fixtures and tests. The replay binary uses the C++ standard library.

```sh
make demo
make test
make sanitize
```

`make demo` creates a tiny ITCH recording, checks both book implementations after each update, and prints quote changes. Prices are integer units of $0.0001. Timestamps are exchange nanoseconds since midnight. An empty bid or ask is emitted as empty CSV fields.

## Replay Nasdaq data

Download `S101819-v50.txt.gz` from the [Nasdaq sample directory](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/). It is approximately 4 GB compressed. Run from the beginning of the recording so the decoder sees the stock directory and the book sees the original adds.

```sh
make
set -o pipefail
gzip -dc S101819-v50.txt.gz | build/itch-replay verify - AAPL
gzip -dc S101819-v50.txt.gz | build/itch-replay replay - AAPL > build/aapl-quotes.csv
```

`verify` compares best quotes, active order counts, touched orders, and touched price levels after each selected update. Both books share price-level logic, so independent fixture tests assert the expected quote sequence. The CLI accepts optional positional arguments for maximum active orders (default 131,072) and input frame limit. For a complete recording, look for `stop=eof end_of_messages=yes` in the summary.

On the complete October 18, 2019 recording, the verifier read **302,347,067 feed frames** and both books agreed after all **1,658,958 AAPL order updates**. The active book peaked at 27,814 orders and finished empty. The gzip integrity check and the ITCH end-of-messages check both passed.

## Design

- **Decode.** Read the two-byte network-order frame length and expose the payload through `std::span`. Resolve the selected symbol from the stock directory. Decode displayed-order adds, executions, cancellations, deletes, and replacements per the [Nasdaq protocol specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification_5.0.pdf). Trade-only and administrative messages leave the book unchanged.
- **Apply.** Keep individual orders by ID and aggregate remaining quantities at ordered bid and ask price levels. The order book owns those indexes and updates them together. Replacements inherit the prior side. The engine stops on invalid transitions such as unknown order IDs or reductions above the remaining quantity.
- **Compare.** The reference order index uses a reserved `std::unordered_map`. The flat index uses a preallocated array, linear probing, and backward-shift deletion. Both use the same hash and price-level code. The flat index trades fixed upfront memory and a capacity limit for contiguous storage and allocation-free order index operations. Price levels still allocate when a new price appears.

The replay operates on one exchange's displayed book and publishes quote changes. It accepts uncompressed ITCH streams or files, so gzip decompression can run upstream.

## Benchmark

```sh
make bench
python3 benchmarks/run.py > build/benchmark-runs.csv
```

See [methodology and results](benchmarks/README.md) for the latency and throughput measurements, including where the flat index made little difference.
