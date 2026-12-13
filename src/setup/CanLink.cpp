#include "CanLink.hpp"
#include "config/Config.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <regex>

namespace {

constexpr uint32_t DEFAULT_DATA_BITRATE = 2'000'000;   // when an FD channel has no data bit rate set

std::string fmt_rate(uint32_t r)
{
    if (r >= 1'000'000 && r % 1'000'000 == 0) return std::format("{} Mbit/s", r / 1'000'000);
    if (r >= 1'000 && r % 1'000 == 0) return std::format("{} kbit/s", r / 1'000);
    return std::format("{} bit/s", r);
}

bool safe_name(const std::string& n)
{
    return !n.empty() && n.size() < 16 &&
           std::ranges::all_of(n, [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c == '.'; });
}

}   // namespace

std::string CanLinkInfo::summary() const
{
    std::string s = fd ? (fd_non_iso ? "non-ISO CAN FD" : "ISO CAN FD") : "classic CAN";
    if (bitrate) s += std::format(", {}", fmt_rate(bitrate));
    if (sample_point > 0) s += std::format(" @ {:.1f} %", sample_point * 100);
    if (fd && data_bitrate) {
        s += std::format(", data {}", fmt_rate(data_bitrate));
        if (data_sample_point > 0) s += std::format(" @ {:.1f} %", data_sample_point * 100);
    }
    if (clock) s += std::format(", clock {} MHz", clock / 1'000'000.0);
    if (!state.empty()) s += ", " + state;
    if (tx_errors >= 0) s += std::format(" (TEC {}, REC {})", tx_errors, rx_errors);
    if (!up) s += ", link down";
    if (bus_off) s += std::format(", {}x bus off", bus_off);
    if (bus_errors) s += std::format(", {} bus errors", bus_errors);
    return s;
}

std::ostream& operator<<(std::ostream& os, const CanLinkInfo& l)
{
    return os << l.name << ": " << l.summary();
}

CanLinkInfo parse_can_link(const std::string& text)
{
    CanLinkInfo l;
    std::smatch m;
    if (std::regex_search(text, m, std::regex(R"(^\d+:\s*([^:@\s]+)[@:]?.*<([^>]*)>)"))) {
        l.name = m[1];
        const std::string flags = "," + m[2].str() + ",";
        l.up = flags.find(",UP,") != std::string::npos;
    }
    if (std::regex_search(text, m, std::regex(R"(\bcan\s*(?:<([^>]*)>)?\s*state\s+([A-Z-]+)(?:\s*\(berr-counter tx (\d+) rx (\d+)\))?)"))) {
        const std::string mode = "," + m[1].str() + ",";
        l.fd         = mode.find(",FD,") != std::string::npos;
        l.fd_non_iso = mode.find(",FD-NON-ISO,") != std::string::npos;
        l.state      = m[2];
        if (m[3].matched) {
            l.tx_errors = std::stoi(m[3]);
            l.rx_errors = std::stoi(m[4]);
        }
    }
    if (std::regex_search(text, m, std::regex(R"((?:^|\s)bitrate (\d+)(?: sample-point ([0-9.]+))?)"))) {
        l.bitrate = static_cast<uint32_t>(std::stoul(m[1]));
        if (m[2].matched) l.sample_point = std::stod(m[2]);
    }
    if (std::regex_search(text, m, std::regex(R"(\bdbitrate (\d+)(?: dsample-point ([0-9.]+))?)"))) {
        l.data_bitrate = static_cast<uint32_t>(std::stoul(m[1]));
        if (m[2].matched) l.data_sample_point = std::stod(m[2]);
    }
    if (std::regex_search(text, m, std::regex(R"(\bclock (\d+))"))) l.clock = static_cast<uint32_t>(std::stoul(m[1]));
    if (std::regex_search(text, m, std::regex(R"(re-started\s+bus-errors\s+arbit-lost\s+error-warn\s+error-pass\s+bus-off\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+))"))) {
        l.restarts      = std::stoull(m[1]);
        l.bus_errors    = std::stoull(m[2]);
        l.error_warning = std::stoull(m[4]);
        l.error_passive = std::stoull(m[5]);
        l.bus_off       = std::stoull(m[6]);
    }
    return l;
}

std::optional<CanLinkInfo> read_can_link(const std::string& name)
{
#if defined(CANEO_HAS_SOCKETCAN) && CANEO_HAS_SOCKETCAN
    if (!safe_name(name)) return std::nullopt;
    FILE* p = ::popen(std::format("ip -details -statistics link show dev {} 2>/dev/null", name).c_str(), "r");
    if (!p) return std::nullopt;
    std::string text;
    std::array<char, 1024> buf{};
    while (std::fgets(buf.data(), static_cast<int>(buf.size()), p)) text += buf.data();
    if (::pclose(p) != 0 || text.find("link/can") == std::string::npos) return std::nullopt;
    CanLinkInfo l = parse_can_link(text);
    if (l.name.empty()) l.name = name;
    return l;
#else
    (void)name;
    return std::nullopt;
#endif
}

std::string can_link_args(const InterfaceConfig& cfg)
{
    if (cfg.baudrate == 0) return {};
    std::string a = std::format("type can bitrate {}", cfg.baudrate);
    if (cfg.sample_point > 0) a += std::format(" sample-point {:.4g}", cfg.sample_point);
    if (cfg.fd) {
        a += std::format(" dbitrate {}", cfg.data_baudrate > 0 ? cfg.data_baudrate : DEFAULT_DATA_BITRATE);
        if (cfg.data_sample_point > 0) a += std::format(" dsample-point {:.4g}", cfg.data_sample_point);
        a += std::format(" fd on fd-non-iso {}", cfg.fd_non_iso ? "on" : "off");
    } else {
        a += " fd off";
    }
    return a;
}

bool can_link_matches(const CanLinkInfo& link, const InterfaceConfig& cfg)
{
    const auto near = [](double a, double b) { return std::abs(a - b) < 0.006; };
    if (link.fd != cfg.fd) return false;
    if (cfg.baudrate == 0) return true;   // nothing configured beyond the FD mode
    if (link.bitrate != cfg.baudrate) return false;
    if (cfg.sample_point > 0 && !near(link.sample_point, cfg.sample_point)) return false;
    if (!cfg.fd) return true;
    if (link.fd_non_iso != cfg.fd_non_iso) return false;
    if (link.data_bitrate != (cfg.data_baudrate > 0 ? cfg.data_baudrate : DEFAULT_DATA_BITRATE)) return false;
    if (cfg.data_sample_point > 0 && !near(link.data_sample_point, cfg.data_sample_point)) return false;
    return true;
}
