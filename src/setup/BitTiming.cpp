#include "BitTiming.hpp"

#include <algorithm>

std::optional<BitTiming> bit_timing(uint32_t rate, uint32_t max_tseg1, uint32_t max_tseg2, uint64_t clock)
{
    if (rate == 0) return std::nullopt;
    const uint32_t sample_permille = rate > 800'000 ? 750 : rate > 500'000 ? 800 : 875;
    for (uint32_t brp = 1; brp <= 1024; ++brp) {
        if (clock % (static_cast<uint64_t>(brp) * rate) != 0) continue;
        const auto tq = static_cast<uint32_t>(clock / (static_cast<uint64_t>(brp) * rate));   // 1 (sync) + tseg1 + tseg2
        if (tq < 5) break;
        const uint32_t tseg2 = std::max(1u, (tq * (1000 - sample_permille) + 500) / 1000);
        const uint32_t tseg1 = tq - 1 - tseg2;
        if (tseg1 >= 1 && tseg1 <= max_tseg1 && tseg2 <= max_tseg2) return BitTiming{brp, tseg1, tseg2, tseg2};
    }
    return std::nullopt;
}
