#include <gtest/gtest.h>

#include <array>
#include <random>
#include <vector>

#include "llg/protocol.hpp"

namespace {

using llg::ParseResult;

std::vector<std::uint8_t> sample() {
    const std::array<llg::Update, 2> updates{{{1, 0, 0, 7, 6'000'000, 5},
                                              {2, 1, 0, 7, 6'000'100, 9}}};
    std::vector<std::uint8_t> frame(llg::frame_size(updates.size()));
    llg::build(frame, 42, 1234, updates);
    return frame;
}

TEST(Protocol, RoundTrip) {
    const auto frame = sample();
    llg::Packet packet{};
    ASSERT_EQ(llg::parse(frame, packet), ParseResult::Ok);
    EXPECT_EQ(packet.header.sequence, 42u);
    EXPECT_EQ(packet.header.sent_tsc, 1234u);
    ASSERT_EQ(packet.header.count, 2);
    EXPECT_EQ(packet.update(1).price, 6'000'100u);
    EXPECT_EQ(packet.update(1).venue, 2);
}

TEST(Protocol, AcceptsEthernetPadding) {
    auto frame = sample();
    frame.resize(frame.size() + 18);
    llg::Packet packet{};
    EXPECT_EQ(llg::parse(frame, packet), ParseResult::Ok);
}

TEST(Protocol, EveryTruncationIsRejected) {
    const auto frame = sample();
    llg::Packet packet{};
    for (std::size_t n = 0; n < frame.size(); ++n) {
        const std::vector<std::uint8_t> cut(frame.begin(), frame.begin() + static_cast<long>(n));
        EXPECT_EQ(llg::parse(cut, packet), ParseResult::Truncated) << n;
    }
}

TEST(Protocol, IgnoresOtherTraffic) {
    llg::Packet packet{};
    for (const std::size_t offset : {12U, 23U, 37U, 42U}) {  // type, protocol, port, magic
        auto frame = sample();
        frame[offset] ^= 0xFF;
        EXPECT_EQ(llg::parse(frame, packet), ParseResult::NotOurs) << offset;
    }
}

TEST(Protocol, RejectsCountBeyondPayload) {
    auto frame = sample();
    frame[llg::kHeadersSize + 2] = 30;
    llg::Packet packet{};
    EXPECT_EQ(llg::parse(frame, packet), ParseResult::Truncated);
}

// Random corruption must never crash; run under AddressSanitizer in CI.
TEST(Protocol, SurvivesRandomCorruption) {
    std::mt19937 rng(3);
    llg::Packet packet{};
    for (int i = 0; i < 100'000; ++i) {
        auto frame = sample();
        for (int j = 0; j < 4; ++j) frame[rng() % frame.size()] = static_cast<std::uint8_t>(rng());
        frame.resize(rng() % (frame.size() + 1));
        if (llg::parse(frame, packet) == ParseResult::Ok) {
            for (std::size_t u = 0; u < packet.header.count; ++u) (void)packet.update(u);
        }
    }
}

TEST(SequenceTracker, CountsGapsAndReordering) {
    llg::SequenceTracker tracker;
    for (const std::uint64_t s : {0U, 1U, 4U, 3U, 5U}) tracker.observe(s);
    EXPECT_EQ(tracker.lost, 2u);
    EXPECT_EQ(tracker.out_of_order, 1u);
}

}  // namespace
