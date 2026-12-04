// Vector XL channel names and bit timing (no hardware, no vxlapi64.dll).

#include "setup/BitTiming.hpp"
#include "vector/VectorChannel.hpp"

#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    ++failures;
}

int main()
{
    check(vxl::channel_name(57, 571234, 0) == "vn1630_571234_ch1", "VN1630 channel 1");
    check(vxl::channel_name(79, 571234, 3) == "vn1630_571234_ch4", "VN1630 log channel 4");
    check(vxl::channel_name(55, 12, 1) == "vn1610_12_ch2", "VN1610 channel 2");
    check(vxl::channel_name(1, 0, 0) == "vector_virtual_ch1", "virtual channel");
    check(vxl::channel_name(118, 7, 0) == "vector118_7_ch1", "unknown type");

    check(vxl::is_channel_name("vn1630_571234_ch1"), "vn1630 name");
    check(vxl::is_channel_name("vn1610_12_ch2"), "vn1610 name");
    check(vxl::is_channel_name("vector_virtual_ch2"), "virtual name");
    check(vxl::is_channel_name("vector118_7_ch1"), "unknown type name");
    check(!vxl::is_channel_name("can0"), "can0");
    check(!vxl::is_channel_name("pcan_usb1"), "pcan");
    check(!vxl::is_channel_name("vn1630_ch1"), "no serial");
    check(!vxl::is_channel_name("vn1630_57a_ch1"), "bad serial");
    check(!vxl::is_channel_name("vn1630_571234_ch0"), "channel 0");
    check(!vxl::is_channel_name("vn1630_571234_chx"), "channel x");
    check(!vxl::is_channel_name("vcan_1_ch1"), "vcan");

    // the timings the Vector channel sets: nominal tseg1 <= 254 / tseg2 <= 128, data 32 / 16, on 80 MHz
    for (const uint32_t nominal : {125'000u, 250'000u, 500'000u, 1'000'000u}) {
        const auto n = bit_timing(nominal, 254, 128);
        check(n && 80'000'000ull == uint64_t{n->brp} * n->quanta() * nominal, "nominal timing");
        for (const uint32_t data : {1'000'000u, 2'000'000u, 4'000'000u, 5'000'000u, 8'000'000u}) {
            const auto d = bit_timing(data, 32, 16);
            check(d && 80'000'000ull == uint64_t{d->brp} * d->quanta() * data, "data timing");
        }
    }
    const auto t500 = bit_timing(500'000, 254, 128);
    check(t500 && t500->tseg2 * 1000 / t500->quanta() == 125, "500k: 87.5 % sample point");

    std::printf("%s\n", failures ? "vector test failed" : "vector test ok");
    return failures ? 1 : 0;
}
