#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace llg::fix {

// Encodes a FIX 4.4 NewOrderSingle (limit, good-till-cancel) without heap
// allocation. This builds the message only: there is no FIX session (logon,
// heartbeats, resend) and nothing is sent to a counterparty.
struct NewOrderSingle {
    std::string_view sender;
    std::string_view target;
    std::string_view symbol;
    std::string_view sending_time;  // YYYYMMDD-HH:MM:SS.sss, supplied by the caller
    std::uint64_t msg_seq_num;
    std::uint64_t cl_ord_id;
    bool buy;
    std::uint64_t price_ticks;  // 2 decimals
    std::uint64_t qty_lots;     // 6 decimals
};

inline constexpr char kSoh = '\x01';
inline constexpr std::size_t kMaxMessage = 512;

namespace detail {

class Writer {
public:
    explicit Writer(std::span<char> out) : out_(out) {}

    void raw(std::string_view s) {
        if (!ok_ || s.size() > out_.size() - size_) {
            ok_ = false;
            return;
        }
        std::memcpy(out_.data() + size_, s.data(), s.size());
        size_ += s.size();
    }

    void number(std::uint64_t value) {
        char digits[20] = {};
        const auto end = std::to_chars(digits, digits + sizeof(digits), value).ptr;
        raw({digits, static_cast<std::size_t>(end - digits)});
    }

    void decimal(std::uint64_t value, int places) {
        std::uint64_t scale = 1;
        for (int i = 0; i < places; ++i) scale *= 10;
        number(value / scale);
        raw(".");
        for (std::uint64_t d = scale / 10; d > 0; d /= 10) {
            const char c = static_cast<char>('0' + value / d % 10);
            raw({&c, 1});
        }
    }

    void field(std::string_view tag, std::string_view value) {
        // A separator inside a value would let it inject extra fields.
        if (value.empty() || value.find(kSoh) != std::string_view::npos) ok_ = false;
        raw(tag);
        raw(value);
        raw({&kSoh, 1});
    }

    void end_field() { raw({&kSoh, 1}); }

    bool ok() const { return ok_; }
    std::size_t size() const { return size_; }

private:
    std::span<char> out_;
    std::size_t size_ = 0;
    bool ok_ = true;
};

}  // namespace detail

inline unsigned checksum(std::string_view bytes) {
    unsigned sum = 0;
    for (const char c : bytes) sum += static_cast<unsigned char>(c);
    return sum % 256;
}

// Returns the message length, or 0 if a value is invalid or it does not fit.
inline std::size_t encode(const NewOrderSingle& o, std::span<char> out) {
    char body_buffer[kMaxMessage];
    detail::Writer body{body_buffer};
    body.field("35=", "D");
    body.raw("34="), body.number(o.msg_seq_num), body.end_field();
    body.field("49=", o.sender);
    body.field("52=", o.sending_time);
    body.field("56=", o.target);
    body.raw("11="), body.number(o.cl_ord_id), body.end_field();
    body.field("55=", o.symbol);
    body.field("54=", o.buy ? "1" : "2");
    body.field("60=", o.sending_time);
    body.raw("38="), body.decimal(o.qty_lots, 6), body.end_field();
    body.field("40=", "2");
    body.raw("44="), body.decimal(o.price_ticks, 2), body.end_field();
    body.field("59=", "1");
    if (!body.ok()) return 0;

    detail::Writer message{out};
    message.field("8=", "FIX.4.4");
    message.raw("9="), message.number(body.size()), message.end_field();
    message.raw({body_buffer, body.size()});
    if (!message.ok()) return 0;

    const unsigned sum = checksum({out.data(), message.size()});
    const char digits[3] = {static_cast<char>('0' + sum / 100),
                            static_cast<char>('0' + sum / 10 % 10),
                            static_cast<char>('0' + sum % 10)};
    message.field("10=", {digits, 3});
    return message.ok() ? message.size() : 0;
}

}  // namespace llg::fix
