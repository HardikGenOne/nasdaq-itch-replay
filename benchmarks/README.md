# Benchmark results

Five runs on a MacBook Pro with an Apple M3 Pro (11 cores), macOS 27.2, and Apple Clang 21.0.0 with `-O3 -std=c++20`. The table reports the median of the five reported values in each column. Raw measurements are in [apple-m3-pro.csv](apple-m3-pro.csv).

![Book update throughput and p99 latency for the two order indexes at both book depths](book-update.svg)

| Active orders | Stage | Order index | Million ops/s | p50 ns | p99 ns | p99.9 ns |
|---:|---|---|---:|---:|---:|---:|
| 128 | Book update | Reference | 18.63 | 42 | 84 | 125 |
| 128 | Book update | Flat | 22.86 | 42 | 84 | 125 |
| 128 | Decode to quote | Reference | 17.21 | 42 | 125 | 167 |
| 128 | Decode to quote | Flat | 19.47 | 42 | 84 | 167 |
| 8,192 | Book update | Reference | 20.49 | 42 | 166 | 209 |
| 8,192 | Book update | Flat | 22.71 | 42 | 125 | 208 |
| 8,192 | Decode to quote | Reference | 17.65 | 42 | 167 | 209 |
| 8,192 | Decode to quote | Flat | 20.13 | 42 | 166 | 208 |

The flat index improved median throughput in both workloads. At 8,192 active orders, book-update p99 fell from 166 ns to 125 ns, while decode-to-quote p99 moved from 167 ns to 166 ns. The p99.9 results were similar for both indexes. These are process-local measurements with observable clock quantization and normal scheduler noise.

## Method

- Both fixtures contain 250,000 deterministic churn cycles. Each cycle replaces an order or deletes it and adds a new one. Some cycles include a partial cancellation. The generator alternates 512-cycle blocks of concentrated and broad order access. There are 500,128 selected updates in the 128-order workload and 508,192 in the 8,192-order workload.
- The comparison holds the hash function, price-level structure, and operation sequence constant. The reference index reserves for 8,192 active orders. The flat index allocates 16,384 slots and permits up to 8,192 active orders.
- **Book update** measures one normalized event plus retrieval of best bid and offer. **Decode to quote** measures one in-memory message payload, including symbol filtering and book update and quote retrieval for matching events. This includes ignored frames in the denominator. File I/O, decompression, framing, and CSV output are outside the measurements.
- Each case runs an untimed warmup, a throughput pass timed as one batch, and a separate per-event latency pass, each with a fresh book. Both timed passes check the output checksum. Latency includes clock-reading overhead and reports nearest-rank percentiles. The stream runs back-to-back.

```sh
mkdir -p build
python3 benchmarks/run.py > build/benchmark-runs.csv
```
