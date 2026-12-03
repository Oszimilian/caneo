// PCAN channel names and bit timing (no hardware, no PCANBasic.dll).

#include "pcan/PcanChannel.hpp"

#include <cstdio>
#include <map>
#include <string>

static int failures = 0;

static void check(bool ok, const char* what)
{
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    ++failures;
}

// "f_clock=80000000,nom_brp=1,..." -> values
static std::map<std::string, long> parse(const std::string& s)
{
    std::map<std::string, long> out;
    std::size_t pos = 0;
    while (pos < s.size()) {
        const auto eq = s.find('=', pos);
        auto end = s.find(',', pos);
        if (end == std::string::npos) end = s.size();
        out[s.substr(pos, eq - pos)] = std::stol(s.substr(eq + 1, end - eq - 1));
        pos = end + 1;
    }
    return out;
}

int main()
{
    check(pcan::parse_channel("pcan_usb1") == 0x51, "pcan_usb1");
    check(pcan::parse_channel("pcan_usb16") == 0x510, "pcan_usb16");
    check(pcan::parse_channel("pcan_pci2") == 0x42, "pcan_pci2");
    check(pcan::parse_channel("pcan_lan1") == 0x801, "pcan_lan1");
    check(!pcan::parse_channel("pcan_usb0"), "no channel 0");
    check(!pcan::parse_channel("pcan_usb17"), "no channel 17");
    check(!pcan::parse_channel("can0"), "can0 is not PCAN");
    check(pcan::channel_name(0x52) == "pcan_usb2", "name of 0x52");
    check(pcan::channel_name(0x509) == "pcan_usb9", "name of 0x509");

    check(pcan::classic_btr(500'000) == 0x001C, "500k");
    check(!pcan::classic_btr(123'456), "odd rate");

    for (const long nominal : {125'000, 250'000, 500'000, 1'000'000})
        for (const long data : {1'000'000, 2'000'000, 4'000'000, 5'000'000, 8'000'000}) {
            const auto s = pcan::fd_bitrate_string(static_cast<uint32_t>(nominal), static_cast<uint32_t>(data));
            check(s.has_value(), "FD timing exists");
            if (!s) continue;
            auto v = parse(*s);
            check(80'000'000 == v["nom_brp"] * (1 + v["nom_tseg1"] + v["nom_tseg2"]) * nominal, "nominal rate");
            check(80'000'000 == v["data_brp"] * (1 + v["data_tseg1"] + v["data_tseg2"]) * data, "data rate");
            check(v["nom_tseg1"] <= 256 && v["nom_tseg2"] <= 128, "nominal limits");
            check(v["data_tseg1"] <= 32 && v["data_tseg2"] <= 16, "data limits");
        }
    check(!pcan::fd_bitrate_string(500'000, 3'000'000), "3M cannot be made from 80 MHz");

    std::printf("%s\n", failures ? "pcan test failed" : "pcan test ok");
    return failures ? 1 : 0;
}
