#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>

#include "llg/fix.hpp"

namespace {

using llg::fix::NewOrderSingle;

const NewOrderSingle kOrder{"LLG", "SIM", "BTC-USDT", "20261211-10:00:00.000",
                            7,     42,    true,       6'000'005, 1'500'000};

std::string encode(const NewOrderSingle& order) {
    std::array<char, llg::fix::kMaxMessage> buffer{};
    std::string text(buffer.data(), llg::fix::encode(order, buffer));
    std::replace(text.begin(), text.end(), llg::fix::kSoh, '|');
    return text;
}

// Expected body length and checksum were computed independently in Python.
TEST(Fix, EncodesExactMessage) {
    EXPECT_EQ(encode(kOrder),
              "8=FIX.4.4|9=131|35=D|34=7|49=LLG|52=20261211-10:00:00.000|56=SIM|11=42|"
              "55=BTC-USDT|54=1|60=20261211-10:00:00.000|38=1.500000|40=2|44=60000.05|59=1|"
              "10=079|");
}

TEST(Fix, RejectsInjectionAndEmptyValues) {
    auto order = kOrder;
    order.symbol = "BTC\x01" "54=2";
    EXPECT_EQ(encode(order), "");
    order.symbol = "";
    EXPECT_EQ(encode(order), "");
}

TEST(Fix, ReturnsZeroWhenBufferTooSmall) {
    const std::size_t full = encode(kOrder).size();
    std::array<char, llg::fix::kMaxMessage> buffer{};
    for (std::size_t n = 0; n < full; ++n) {
        EXPECT_EQ(llg::fix::encode(kOrder, std::span(buffer.data(), n)), 0u) << n;
    }
}

}  // namespace
