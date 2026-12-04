// Platform independent part of vxl::: channel names.

#include "VectorChannel.hpp"

#include <cctype>
#include <charconv>
#include <string_view>

namespace vxl {

namespace {

struct HwName { int type; std::string_view name; };
// XL_HWTYPE_* of vxlapi.h
constexpr HwName HW_NAMES[] = {
    {1, "vector_virtual"}, {21, "cancasexl"}, {25, "canboardxl"},
    {55, "vn1610"}, {57, "vn1630"}, {59, "vn1640"}, {63, "vn1611"}, {79, "vn1630"},   // 79 = VN1630 log
    {41, "vn7600"}, {45, "vn8900"}, {61, "vn8970"}, {67, "vn7570"}, {81, "vn7610"}, {83, "vn7572"},
    {102, "vn7640"}, {112, "vn1530"}, {113, "vn1531"},
};

}   // namespace

std::string device_prefix(int hw_type)
{
    for (const auto& h : HW_NAMES)
        if (h.type == hw_type) return std::string(h.name);
    return std::format("vector{}", hw_type);
}

std::string channel_name(int hw_type, uint32_t serial, int hw_channel)
{
    if (hw_type == 1) return std::format("vector_virtual_ch{}", hw_channel + 1);   // virtual: no serial number
    return std::format("{}_{}_ch{}", device_prefix(hw_type), serial, hw_channel + 1);
}

bool is_channel_name(const std::string& name)
{
    // <prefix>_ch<n> with prefix "vector_virtual", "vector<type>_<serial>" or "<vn/cancase...>_<serial>"
    const auto ch = name.rfind("_ch");
    if (ch == std::string::npos || ch == 0) return false;
    unsigned n = 0;
    const char* last = name.data() + name.size();
    if (auto [p, ec] = std::from_chars(name.data() + ch + 3, last, n); ec != std::errc{} || p != last || n < 1) return false;
    const std::string_view head(name.data(), ch);
    if (head == "vector_virtual") return true;
    const auto us = head.rfind('_');
    if (us == std::string_view::npos || us + 1 == head.size()) return false;
    for (const char c : head.substr(us + 1))
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    const auto dev = head.substr(0, us);
    return dev.starts_with("vn") || dev.starts_with("vector") || dev.starts_with("cancase");
}

}   // namespace vxl
