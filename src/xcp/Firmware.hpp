#pragma once

// Firmware images for the XCP firmware update (XcpMaster::flash): raw binary, Intel HEX or Motorola S-record.
// HEX / S-record files become one contiguous image from their lowest to their highest address, gaps filled with
// 0xFF (erased flash).

#include <cstdint>
#include <format>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

struct FirmwareImage {
    std::string          path;
    std::string          format;          // "binary", "Intel HEX", "S-record"
    uint64_t             base = 0;        // lowest address of a HEX / S-record file (binary: 0)
    std::vector<uint8_t> data;
    std::size_t          gap_bytes = 0;   // bytes filled with 0xFF between the records

    uint32_t crc32() const;               // of `data` (IEEE 802.3, like zlib / `crc32` tool)
    friend std::ostream& operator<<(std::ostream& os, const FirmwareImage& f);
};

// By extension: .hex / .ihex / .ihx = Intel HEX, .s19 / .s28 / .s37 / .srec / .mot = S-record, else binary.
// Throws std::runtime_error (file missing, bad record / checksum, empty, > 64 MiB).
FirmwareImage load_firmware(const std::string& path);
// The same for text in memory (tests); format "hex", "srec" or "bin".
FirmwareImage parse_firmware(const std::string& content, const std::string& format);

template <>
struct std::formatter<FirmwareImage> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const FirmwareImage& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
