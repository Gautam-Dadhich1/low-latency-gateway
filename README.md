# Low-Latency Trading Gateway

A DPDK market-data receive path with a FIX order encoder, written in C++20.

**Status:** first stage. It receives and parses packets on DPDK virtual ports,
using this project's own binary format, and encodes a FIX 4.4 order for each one.
It does not connect to any exchange. There is no FIX session and no order is sent.

## What is here

- Bounds-checked Ethernet / IPv4 / UDP parser and message decoder, with no DPDK dependency
- Sequence tracking for lost and reordered packets
- Allocation-free FIX 4.4 NewOrderSingle encoder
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

Ubuntu 24.04 VM (4 vCPUs, 3 GB) on an Apple M1, DPDK 23.11, `net_ring` virtual
port, four updates per packet.

At 10,000 updates/s (2,500 packets/s), three 60 s runs, no packets lost. Times
run from the sender's timestamp, with the FIX encoder in the loop:

| Measure | p50 | p99 | p99.9 | max |
| --- | --- | --- | --- | --- |
| Send to parsed | 0.38-0.42 µs | 0.26-0.84 ms | 9-55 ms | 20-93 ms |
| Send to order encoded | 0.63-0.71 µs | 0.31-0.87 ms | 9-55 ms | 20-93 ms |

So latency was under 1 ms at p99, but not at p99.9 or max. At 100,000 and
1,000,000 packets/s (measured before the encoder was added) p99 was 4-7 ms and
1.7% to 16% of packets could not be sent.

`net_ring` passes packets through memory: no NIC, wire or exchange is involved.
The millisecond tails are probably the hypervisor pausing vCPUs; confirming that
needs bare-metal Linux with dedicated cores and a physical NIC.

## Not built

- Any exchange connectivity (TCP, TLS, WebSocket)
- FIX session: logon, heartbeats, sequence recovery, execution reports
- Trading logic: the order sent per packet is a timing placeholder
