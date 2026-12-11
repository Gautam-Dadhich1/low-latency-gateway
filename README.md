# Low-Latency Trading Gateway

A DPDK receive path for market data, written in C++20.

**Status:** first stage. It receives and parses packets on DPDK virtual ports,
using this project's own binary format. It does not connect to any exchange, and
order entry (FIX) is not built yet.

## What is here

- Bounds-checked Ethernet / IPv4 / UDP parser and message decoder, with no DPDK dependency
- Sequence tracking for lost and reordered packets
- `llg_rx`: one core sends at a fixed rate, one busy-polls, parses and times each packet

## Build and run (Linux)

Needs CMake 3.20+, a C++20 compiler, GoogleTest and DPDK (`dpdk`, `dpdk-dev`).
Without DPDK, only the parser tests are built.

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
sudo ./build/llg_rx -l 0-1 --no-pci --vdev=net_ring0 -- 100000 10
```

## Measurements

Ubuntu 24.04 VM (4 vCPUs, 3 GB) on an Apple M1, DPDK 23.11, `net_ring`, four
updates per packet, 10 s per run.

| Offered rate (packets/s) | p50 | p99 | p99.9 | Not sent |
| --- | --- | --- | --- | --- |
| 100,000 | 0.67 µs | 6.6 ms | 25.6 ms | 1.7% |
| 1,000,000 | 0.42 µs | 4.2 ms | 10.8 ms | 16% |

`net_ring` passes packets through memory, so no NIC or wire is involved. The
millisecond tails and send failures are probably the hypervisor pausing vCPUs;
this setup cannot support a tail-latency claim. That needs dedicated cores on
bare-metal Linux with a physical NIC.
