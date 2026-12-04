#pragma once

// CAN bit timing on a fixed controller clock (80 MHz: PEAK FD adapters, Vector VN16xx), shared by the PCAN and
// Vector channels. Sample point as the Linux default (CiA): above 800 kbit/s 75 %, above 500 kbit/s 80 %,
// else 87.5 %, so both ends of a bus agree.

#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <sstream>

struct BitTiming {
    uint32_t brp   = 1;   // prescaler
    uint32_t tseg1 = 0;   // prop + phase 1 segment, in time quanta
    uint32_t tseg2 = 0;   // phase 2 segment
    uint32_t sjw   = 0;   // jump width (= tseg2)

    uint32_t quanta() const { return 1 + tseg1 + tseg2; }

    bool operator==(const BitTiming&) const = default;

    friend std::ostream& operator<<(std::ostream& os, const BitTiming& t)
    {
        return os << "BitTiming(brp " << t.brp << ", tseg1 " << t.tseg1 << ", tseg2 " << t.tseg2 << ", sjw " << t.sjw << ")";
    }
};

// Smallest prescaler whose segments fit max_tseg1 / max_tseg2; nullopt if the rate cannot be made from the clock.
std::optional<BitTiming> bit_timing(uint32_t rate, uint32_t max_tseg1, uint32_t max_tseg2, uint64_t clock = 80'000'000);

template <>
struct std::formatter<BitTiming> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const BitTiming& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
