#include "Firmware.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>

namespace {

constexpr std::size_t MAX_IMAGE = 64u << 20;

int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Hex byte pairs of a record line (after the start character) -> bytes.
std::vector<uint8_t> hex_bytes(std::string_view s, std::size_t line)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    if (s.size() % 2) throw std::runtime_error(std::format("line {}: odd number of hex digits", line));
    std::vector<uint8_t> out;
    out.reserve(s.size() / 2);
    for (std::size_t i = 0; i < s.size(); i += 2) {
        const int hi = hex_digit(s[i]), lo = hex_digit(s[i + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error(std::format("line {}: not a hex digit", line));
        out.push_back(static_cast<uint8_t>(hi << 4 | lo));
    }
    return out;
}

// address -> bytes (sorted), checked for overlaps; then one contiguous image.
struct Chunks {
    std::map<uint64_t, std::vector<uint8_t>> m;

    void add(uint64_t addr, const uint8_t* p, std::size_t n, std::size_t line)
    {
        if (!n) return;
        auto& v = m[addr];
        if (!v.empty()) throw std::runtime_error(std::format("line {}: address 0x{:X} is written twice", line, addr));
        v.assign(p, p + n);
    }

    void finish(FirmwareImage& img) const
    {
        if (m.empty()) throw std::runtime_error("no data records");
        img.base = m.begin()->first;
        uint64_t end = img.base;
        for (const auto& [a, v] : m) end = std::max(end, a + v.size());
        if (end - img.base > MAX_IMAGE)
            throw std::runtime_error(std::format("data spans 0x{:X}..0x{:X} - more than 64 MiB", img.base, end));
        img.data.assign(static_cast<std::size_t>(end - img.base), 0xFF);
        std::size_t written = 0;
        uint64_t    last    = img.base;
        for (const auto& [a, v] : m) {
            if (a < last) throw std::runtime_error(std::format("records overlap at 0x{:X}", a));
            std::ranges::copy(v, img.data.begin() + static_cast<std::ptrdiff_t>(a - img.base));
            written += v.size();
            last = a + v.size();
        }
        img.gap_bytes = img.data.size() - written;
    }
};

void parse_ihex(const std::string& text, FirmwareImage& img)
{
    Chunks      chunks;
    uint64_t    upper = 0;   // extended segment (<< 4) / linear (<< 16) address
    std::size_t line_no = 0;
    bool        eof = false;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        ++line_no;
        const auto start = line.find(':');
        if (start == std::string::npos) {
            if (std::ranges::all_of(line, [](unsigned char c) { return std::isspace(c); })) continue;
            throw std::runtime_error(std::format("line {}: no ':' record", line_no));
        }
        if (eof) continue;
        const auto r = hex_bytes(std::string_view(line).substr(start + 1), line_no);
        if (r.size() < 5 || r.size() != 5u + r[0]) throw std::runtime_error(std::format("line {}: bad record length", line_no));
        uint8_t sum = 0;
        for (const uint8_t b : r) sum = static_cast<uint8_t>(sum + b);
        if (sum != 0) throw std::runtime_error(std::format("line {}: checksum error", line_no));
        const uint16_t addr = static_cast<uint16_t>(r[1] << 8 | r[2]);
        const uint8_t* d    = r.data() + 4;
        switch (r[3]) {
            case 0x00: chunks.add(upper + addr, d, r[0], line_no); break;
            case 0x01: eof = true; break;
            case 0x02: upper = static_cast<uint64_t>(d[0] << 8 | d[1]) << 4; break;
            case 0x04: upper = static_cast<uint64_t>(d[0] << 8 | d[1]) << 16; break;
            case 0x03: case 0x05: break;   // start address: not needed
            default: throw std::runtime_error(std::format("line {}: unknown record type {:02X}", line_no, r[3]));
        }
    }
    img.format = "Intel HEX";
    chunks.finish(img);
}

void parse_srec(const std::string& text, FirmwareImage& img)
{
    Chunks      chunks;
    std::size_t line_no = 0;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        ++line_no;
        const auto start = line.find_first_not_of(" \t\r");
        if (start == std::string::npos) continue;
        if (line[start] != 'S' && line[start] != 's' || start + 1 >= line.size())
            throw std::runtime_error(std::format("line {}: no S record", line_no));
        const char type = line[start + 1];
        const auto r = hex_bytes(std::string_view(line).substr(start + 2), line_no);
        if (r.empty() || r.size() != 1u + r[0]) throw std::runtime_error(std::format("line {}: bad record length", line_no));
        uint8_t sum = 0;
        for (const uint8_t b : r) sum = static_cast<uint8_t>(sum + b);
        if (sum != 0xFF) throw std::runtime_error(std::format("line {}: checksum error", line_no));
        std::size_t alen = 0;
        switch (type) {
            case '1': alen = 2; break;
            case '2': alen = 3; break;
            case '3': alen = 4; break;
            case '0': case '5': case '6': case '7': case '8': case '9': continue;   // header, count, start address
            default: throw std::runtime_error(std::format("line {}: unknown record S{}", line_no, type));
        }
        if (r.size() < 2 + alen) throw std::runtime_error(std::format("line {}: record too short", line_no));
        uint64_t addr = 0;
        for (std::size_t i = 0; i < alen; ++i) addr = addr << 8 | r[1 + i];
        chunks.add(addr, r.data() + 1 + alen, r.size() - 2 - alen, line_no);
    }
    img.format = "S-record";
    chunks.finish(img);
}

std::string lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

}   // namespace

uint32_t FirmwareImage::crc32() const
{
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (const uint8_t b : data) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::ostream& operator<<(std::ostream& os, const FirmwareImage& f)
{
    os << std::format("{} ({}, {} bytes", std::filesystem::path(f.path).filename().string(), f.format, f.data.size());
    if (f.format != "binary") os << std::format(" at 0x{:X}..0x{:X}", f.base, f.base + f.data.size());
    if (f.gap_bytes) os << std::format(", {} gap bytes filled with 0xFF", f.gap_bytes);
    return os << std::format(", CRC32 {:08X})", f.crc32());
}

FirmwareImage parse_firmware(const std::string& content, const std::string& format)
{
    FirmwareImage img;
    if (format == "hex") parse_ihex(content, img);
    else if (format == "srec") parse_srec(content, img);
    else {
        img.format = "binary";
        img.data.assign(content.begin(), content.end());
        if (img.data.size() > MAX_IMAGE) throw std::runtime_error("image larger than 64 MiB");
    }
    if (img.data.empty()) throw std::runtime_error("the image is empty");
    return img;
}

FirmwareImage load_firmware(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    const std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const std::string ext = lower(std::filesystem::path(path).extension().string());
    std::string format = "bin";
    if (ext == ".hex" || ext == ".ihex" || ext == ".ihx") format = "hex";
    else if (ext == ".s19" || ext == ".s28" || ext == ".s37" || ext == ".srec" || ext == ".mot") format = "srec";
    try {
        FirmwareImage img = parse_firmware(content, format);
        img.path = path;
        return img;
    } catch (const std::exception& e) {
        throw std::runtime_error(std::format("{}: {}", std::filesystem::path(path).filename().string(), e.what()));
    }
}
