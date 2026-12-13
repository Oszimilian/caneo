#pragma once

#include <cstdint>
#include <expected>
#include <format>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

// One CAN channel of a caneo gRPC server (ListInterfaces RPC).
struct RemoteInterface {
    std::string name;
    uint32_t    bitrate      = 0;   // 0 = unknown / virtual
    uint32_t    data_bitrate = 0;   // CAN FD data phase
    bool        fd           = false;
    std::string state;              // "up", "down", "missing", ...
    std::string link;               // what the controller runs (summary of ip -details), empty = unknown / old server
    double      sample_point = 0.0, data_sample_point = 0.0;
    bool        fd_non_iso = false;
    std::string can_state;          // ERROR-ACTIVE, ERROR-PASSIVE, BUS-OFF, ...
    int         tx_errors = -1, rx_errors = -1;

    friend std::ostream& operator<<(std::ostream& os, const RemoteInterface& i);
};

struct RemoteInterfaceList {
    std::string                  host;
    std::vector<RemoteInterface> interfaces;

    friend std::ostream& operator<<(std::ostream& os, const RemoteInterfaceList& l);
};

// Asks the caneo gRPC server at `address` ("host:port") for its channels. Blocking (up to timeout_ms),
// call it from a worker thread. Error text on failure (unreachable, old server without ListInterfaces, ...).
std::expected<RemoteInterfaceList, std::string> list_remote_interfaces(const std::string& address, int timeout_ms = 2000);

// Reset HW on the server (ResetInterfaces RPC): its channels `names` (empty = all) down + up. Blocking.
std::expected<void, std::string> reset_remote_interfaces(const std::string& address, const std::vector<std::string>& names,
                                                         int timeout_ms = 5000);

struct InterfaceConfig;
// Result of configure_remote_interface(): changed = the server reconfigured the channel, link = what it runs now.
struct RemoteConfigureResult {
    bool        changed = false;
    std::string link;
};
// Gives the server channel `remote_name` the bit timing of `want` (bit rate, FD, data bit rate, sample points,
// non-ISO) - the client's Baudrate block. The server only touches the interface if it differs. Blocking.
std::expected<RemoteConfigureResult, std::string> configure_remote_interface(const std::string& address, const std::string& remote_name,
                                                                             const InterfaceConfig& want, int timeout_ms = 5000);
// configure_remote_interface() for every remote channel of `interfaces` with a bit rate (Start in GUI / TUI /
// headless). Returns one line per channel ("pi_can2: ISO CAN FD, 1 Mbit/s ... (reconfigured)"), errors in `errors`.
std::vector<std::string> configure_remote_channels(const std::vector<InterfaceConfig>& interfaces, std::vector<std::string>& errors);

template <>
struct std::formatter<RemoteInterface> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const RemoteInterface& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};

template <>
struct std::formatter<RemoteInterfaceList> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const RemoteInterfaceList& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
