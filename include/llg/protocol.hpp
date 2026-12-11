#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace llg {

// A small binary market-data format carried in Ethernet / IPv4 / UDP.
// This is the project's own format, not any exchange's. Fields are
// little-endian; the network headers are big-endian as usual.
static_assert(std::endian::native == std::endian::little);

inline constexpr std::uint16_t kMagic = 0x4C47;
inline constexpr std::uint16_t kUdpPort = 9000;
inline constexpr std::size_t kHeadersSize = 14 + 20 + 8;  // Ethernet, IPv4, UDP
inline constexpr std::size_t kMaxUpdates = 32;            // fits a 1500-byte MTU

struct PacketHeader {
    std::uint16_t magic;
    std::uint16_t count;  // number of Update records that follow
    std::uint32_t reserved;
    std::uint64_t sequence;  // increases by one per packet
    std::uint64_t sent_tsc;  // sender's cycle counter
};

struct Update {
    std::uint8_t venue;
    std::uint8_t side;  // 0 bid, 1 ask
    std::uint16_t reserved;
    std::uint32_t symbol;
    std::uint64_t price;
    std::uint64_t qty;
};

static_assert(sizeof(PacketHeader) == 24 && sizeof(Update) == 24);

struct Packet {
    PacketHeader header;
    const std::uint8_t* updates;  // header.count records, possibly unaligned

    Update update(std::size_t i) const {
        Update u;
        std::memcpy(&u, updates + i * sizeof(Update), sizeof(Update));
        return u;
    }
};

enum class ParseResult : std::uint8_t { Ok, NotOurs, Truncated };

inline std::uint16_t read_be16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}

// Validates every length before reading. Never reads outside `frame`.
inline ParseResult parse(std::span<const std::uint8_t> frame, Packet& out) {
    if (frame.size() < kHeadersSize) return ParseResult::Truncated;
    const std::uint8_t* eth = frame.data();
    const std::uint8_t* ip = eth + 14;
    // IPv4 without options, UDP, not a fragment.
    if (read_be16(eth + 12) != 0x0800 || ip[0] != 0x45 || ip[9] != 17 ||
        (read_be16(ip + 6) & 0x3FFF) != 0) {
        return ParseResult::NotOurs;
    }
    const std::uint8_t* udp = ip + 20;
    if (read_be16(udp + 2) != kUdpPort) return ParseResult::NotOurs;

    const std::size_t udp_len = read_be16(udp + 4);
    if (udp_len < 8 + sizeof(PacketHeader) || 14 + 20 + udp_len > frame.size())
        return ParseResult::Truncated;

    std::memcpy(&out.header, udp + 8, sizeof(PacketHeader));
    if (out.header.magic != kMagic) return ParseResult::NotOurs;
    if (out.header.count > kMaxUpdates ||
        8 + sizeof(PacketHeader) + out.header.count * sizeof(Update) > udp_len) {
        return ParseResult::Truncated;
    }
    out.updates = udp + 8 + sizeof(PacketHeader);
    return ParseResult::Ok;
}

constexpr std::size_t frame_size(std::size_t updates) {
    return kHeadersSize + sizeof(PacketHeader) + updates * sizeof(Update);
}

// Writes a complete frame. Returns its size, or 0 if it does not fit.
// IP and UDP checksums are left at zero: this is for local testing only.
inline std::size_t build(std::span<std::uint8_t> frame, std::uint64_t sequence,
                         std::uint64_t sent_tsc, std::span<const Update> updates) {
    const std::size_t size = frame_size(updates.size());
    if (updates.size() > kMaxUpdates || frame.size() < size) return 0;
    std::memset(frame.data(), 0, kHeadersSize);
    const auto put_be16 = [&](std::size_t at, std::size_t value) {
        frame[at] = static_cast<std::uint8_t>(value >> 8);
        frame[at + 1] = static_cast<std::uint8_t>(value);
    };
    put_be16(12, 0x0800);
    frame[14] = 0x45;
    put_be16(16, size - 14);  // IPv4 total length
    frame[22] = 64;           // TTL
    frame[23] = 17;           // UDP
    put_be16(36, kUdpPort);
    put_be16(38, size - 34);  // UDP length

    const PacketHeader header{kMagic, static_cast<std::uint16_t>(updates.size()), 0, sequence,
                              sent_tsc};
    std::memcpy(frame.data() + kHeadersSize, &header, sizeof(header));
    if (!updates.empty()) {
        std::memcpy(frame.data() + kHeadersSize + sizeof(header), updates.data(),
                    updates.size_bytes());
    }
    return size;
}

// Counts packets lost or reordered, from the header sequence numbers.
struct SequenceTracker {
    std::uint64_t expected = 0;
    std::uint64_t lost = 0;
    std::uint64_t out_of_order = 0;

    void observe(std::uint64_t sequence) {
        if (sequence < expected) {
            ++out_of_order;
            return;
        }
        lost += sequence - expected;
        expected = sequence + 1;
    }
};

}  // namespace llg
