// Platform independent part of pcan::: channel names and bit timing.

#include "PcanChannel.hpp"
#include "setup/BitTiming.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <string_view>

namespace pcan {

namespace {

// PCAN-Basic handles: bus 1..8 = low + n, bus 9..16 = high + n
struct Bus { std::string_view prefix; uint16_t low; uint16_t high; };
constexpr std::array<Bus, 3> BUSES = {{
    {"pcan_usb", 0x50, 0x500},    // 0x51..0x58, 0x509..0x510
    {"pcan_pci", 0x40, 0x400},    // 0x41..0x48, 0x409..0x410
    {"pcan_lan", 0x800, 0x800},   // 0x801..0x810
}};

uint16_t handle_of(const Bus& bus, unsigned n) { return static_cast<uint16_t>((n <= 8 ? bus.low : bus.high) + n); }

}   // namespace

std::optional<uint16_t> parse_channel(const std::string& name)
{
    for (const auto& bus : BUSES) {
        if (!name.starts_with(bus.prefix)) continue;
        const char* first = name.data() + bus.prefix.size();
        const char* last  = name.data() + name.size();
        unsigned n = 0;
        const auto [ptr, ec] = std::from_chars(first, last, n);
        if (ec != std::errc{} || ptr != last || n < 1 || n > 16) return std::nullopt;
        return handle_of(bus, n);
    }
    return std::nullopt;
}

std::string channel_name(uint16_t handle)
{
    for (const auto& bus : BUSES)
        for (unsigned n = 1; n <= 16; ++n)
            if (handle == handle_of(bus, n)) return std::format("{}{}", bus.prefix, n);
    return {};
}

std::optional<std::string> fd_bitrate_string(uint32_t nominal, uint32_t data)
{
    const auto n = bit_timing(nominal, 256, 128);
    const auto d = bit_timing(data, 32, 16);
    if (!n || !d) return std::nullopt;
    return std::format("f_clock=80000000,nom_brp={},nom_tseg1={},nom_tseg2={},nom_sjw={},"
                       "data_brp={},data_tseg1={},data_tseg2={},data_sjw={}",
                       n->brp, n->tseg1, n->tseg2, n->sjw, d->brp, d->tseg1, d->tseg2, d->sjw);
}

std::optional<uint16_t> classic_btr(uint32_t baudrate)
{
    switch (baudrate) {
        case 1'000'000: return uint16_t{0x0014};
        case 800'000:   return uint16_t{0x0016};
        case 500'000:   return uint16_t{0x001C};
        case 250'000:   return uint16_t{0x011C};
        case 125'000:   return uint16_t{0x031C};
        case 100'000:   return uint16_t{0x432F};
        case 50'000:    return uint16_t{0x472F};
        case 20'000:    return uint16_t{0x532F};
        case 10'000:    return uint16_t{0x672F};
        default:        return std::nullopt;
    }
}

}   // namespace pcan
