// DPDK receive path. One core sends market-data packets at a fixed rate into
// port 0; the main core busy-polls the port, parses them and records latency.
// With the net_ring virtual device, transmitted packets come straight back.
//
// Usage: llg_rx <EAL args> -- [packets_per_second] [seconds]
#include <rte_cycles.h>
#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_launch.h>
#include <rte_lcore.h>
#include <rte_mbuf.h>
#include <rte_pause.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "llg/fix.hpp"
#include "llg/protocol.hpp"

namespace {

constexpr std::uint16_t kPort = 0;
constexpr std::uint16_t kBurst = 32;
constexpr std::uint16_t kRingSize = 1024;
constexpr std::size_t kUpdatesPerPacket = 4;

struct Sender {
    rte_mempool* pool;
    std::uint64_t rate;
    std::uint64_t total;
    std::uint64_t sent = 0;
    std::uint64_t failed = 0;
    std::atomic<bool> done{false};
};

int send_loop(void* arg) {
    auto& s = *static_cast<Sender*>(arg);
    std::array<llg::Update, kUpdatesPerPacket> updates{};
    for (std::size_t i = 0; i < updates.size(); ++i) {
        updates[i] = {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i % 2), 0, 1,
                      6'000'000 + i, 100};
    }
    const std::uint64_t gap = rte_get_tsc_hz() / s.rate;
    std::uint64_t next = rte_rdtsc();
    for (std::uint64_t seq = 0; seq < s.total; ++seq, next += gap) {
        while (rte_rdtsc() < next) rte_pause();
        rte_mbuf* mbuf = rte_pktmbuf_alloc(s.pool);
        if (!mbuf) {
            ++s.failed;
            continue;
        }
        constexpr auto size = static_cast<std::uint16_t>(llg::frame_size(kUpdatesPerPacket));
        auto* data = reinterpret_cast<std::uint8_t*>(rte_pktmbuf_append(mbuf, size));
        llg::build({data, size}, seq, rte_rdtsc(), updates);
        if (rte_eth_tx_burst(kPort, 0, &mbuf, 1) == 1) {
            ++s.sent;
        } else {
            rte_pktmbuf_free(mbuf);
            ++s.failed;
        }
    }
    s.done.store(true, std::memory_order_release);
    return 0;
}

bool init_port(rte_mempool* pool) {
    const rte_eth_conf conf{};
    const int socket = static_cast<int>(rte_socket_id());
    return rte_eth_dev_configure(kPort, 1, 1, &conf) == 0 &&
           rte_eth_rx_queue_setup(kPort, 0, kRingSize, static_cast<unsigned>(socket), nullptr,
                                  pool) == 0 &&
           rte_eth_tx_queue_setup(kPort, 0, kRingSize, static_cast<unsigned>(socket), nullptr) ==
               0 &&
           rte_eth_dev_start(kPort) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    const int used = rte_eal_init(argc, argv);
    if (used < 0) {
        std::fprintf(stderr, "EAL initialisation failed\n");
        return 1;
    }
    argc -= used;
    argv += used;
    const long long rate = argc > 1 ? std::atoll(argv[1]) : 100'000;
    const long long seconds = argc > 2 ? std::atoll(argv[2]) : 10;

    const unsigned sender_core = rte_get_next_lcore(rte_lcore_id(), 1, 0);
    if (rate <= 0 || seconds <= 0 || rte_eth_dev_count_avail() == 0 ||
        sender_core >= RTE_MAX_LCORE) {
        std::fprintf(stderr, "need a port (--vdev=net_ring0), two cores and positive values\n");
        rte_eal_cleanup();
        return 2;
    }

    rte_mempool* pool = rte_pktmbuf_pool_create("mbufs", 8191, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE,
                                                static_cast<int>(rte_socket_id()));
    if (!pool || !init_port(pool)) {
        std::fprintf(stderr, "port setup failed\n");
        rte_eal_cleanup();
        return 1;
    }

    Sender sender{pool, static_cast<std::uint64_t>(rate),
                  static_cast<std::uint64_t>(rate * seconds)};
    std::vector<std::uint64_t> latency;
    latency.reserve(sender.total);
    llg::SequenceTracker tracker;
    std::vector<std::uint64_t> to_order;
    to_order.reserve(sender.total);
    std::array<char, llg::fix::kMaxMessage> order{};
    std::uint64_t updates = 0, ignored = 0, order_bytes = 0;
    rte_eal_remote_launch(send_loop, &sender, sender_core);

    std::array<rte_mbuf*, kBurst> burst{};
    for (;;) {
        const bool done = sender.done.load(std::memory_order_acquire);
        const std::uint16_t n = rte_eth_rx_burst(kPort, 0, burst.data(), kBurst);
        if (n == 0 && done) break;
        for (std::uint16_t i = 0; i < n; ++i) {
            rte_mbuf* mbuf = burst[i];
            llg::Packet packet{};
            const auto* data = rte_pktmbuf_mtod(mbuf, const std::uint8_t*);
            if (llg::parse({data, rte_pktmbuf_data_len(mbuf)}, packet) == llg::ParseResult::Ok) {
                tracker.observe(packet.header.sequence);
                for (std::size_t u = 0; u < packet.header.count; ++u)
                    updates += packet.update(u).qty > 0;
                latency.push_back(rte_rdtsc() - packet.header.sent_tsc);
                if (packet.header.count > 0) {
                    // Placeholder trigger, not a strategy: one order per packet,
                    // encoded and then discarded.
                    const llg::Update first = packet.update(0);
                    order_bytes += llg::fix::encode(
                        {"LLG", "SIM", "BTC-USDT", "20261211-00:00:00.000",
                         packet.header.sequence + 1, packet.header.sequence + 1,
                         first.side != 0, first.price, first.qty},
                        order);
                    to_order.push_back(rte_rdtsc() - packet.header.sent_tsc);
                }
            } else {
                ++ignored;
            }
            rte_pktmbuf_free(mbuf);
        }
    }
    rte_eal_wait_lcore(sender_core);

    std::printf("sent %lu, send failures %lu, received %zu, ignored %lu\n", sender.sent,
                sender.failed, latency.size(), ignored);
    std::printf("updates %lu, lost %lu, out of order %lu\n", updates, tracker.lost,
                tracker.out_of_order);
    const double ns_per_tick = 1e9 / static_cast<double>(rte_get_tsc_hz());
    const auto report = [&](const char* label, std::vector<std::uint64_t>& ticks) {
        if (ticks.empty()) return;
        std::sort(ticks.begin(), ticks.end());
        const auto at = [&](double q) {
            const auto i = static_cast<std::size_t>(q * static_cast<double>(ticks.size() - 1));
            return static_cast<double>(ticks[i]) * ns_per_tick;
        };
        std::printf("%s ns: p50 %.0f, p99 %.0f, p99.9 %.0f, max %.0f (tick %.0f ns)\n", label,
                    at(0.5), at(0.99), at(0.999), at(1.0), ns_per_tick);
    };
    report("send-to-parsed", latency);
    report("send-to-order-encoded", to_order);
    std::printf("order bytes encoded %lu\n", order_bytes);

    rte_eth_dev_stop(kPort);
    rte_eth_dev_close(kPort);
    rte_eal_cleanup();
    return latency.size() == sender.sent && sender.sent > 0 ? 0 : 1;
}
