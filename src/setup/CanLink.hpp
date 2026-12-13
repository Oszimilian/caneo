#pragma once

// What a SocketCAN interface is really set to (bit rates, sample points, ISO / non-ISO CAN FD, controller state,
// error counters), read with `ip -details -statistics link show <name>` - the same view as on the command line.
// Used to decide whether an interface must be reconfigured, by the gRPC server (ListInterfaces /
// ConfigureInterface) and for the XCP log. Linux only; elsewhere read_can_link() returns nullopt.

#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>

struct InterfaceConfig;

struct CanLinkInfo {
    std::string name;
    std::string state;                    // ERROR-ACTIVE, ERROR-WARNING, ERROR-PASSIVE, BUS-OFF, STOPPED, ...
    bool        up         = false;       // <...,UP,...> flag of the link
    bool        fd         = false;       // ctrlmode FD
    bool        fd_non_iso = false;       // ctrlmode FD-NON-ISO (Bosch CAN FD before ISO 11898-1:2015)
    uint32_t    bitrate = 0, data_bitrate = 0, clock = 0;
    double      sample_point = 0.0, data_sample_point = 0.0;   // 0.875 = 87.5 %
    int         tx_errors = -1, rx_errors = -1;                // berr-counter
    uint64_t    restarts = 0, bus_errors = 0, error_warning = 0, error_passive = 0, bus_off = 0;

    // "ISO CAN FD, 1000000 bit/s @ 85.0 %, data 1000000 bit/s @ 80.0 %, clock 80 MHz, ERROR-ACTIVE (TEC 0, REC 0), 2x bus off"
    std::string summary() const;
    friend std::ostream& operator<<(std::ostream& os, const CanLinkInfo& l);
};

// Parses the text of `ip -details -statistics link show` (one link).
CanLinkInfo parse_can_link(const std::string& ip_output);
// Runs ip for `name` (Linux, CAN links only). nullopt if it cannot be read (no ip, no such link, no CAN link).
std::optional<CanLinkInfo> read_can_link(const std::string& name);

// The arguments after "ip link set <name> " that give the interface the bit timing of `cfg` ("type can bitrate ...
// [sample-point S] [dbitrate D [dsample-point DS]] fd on|off [fd-non-iso on|off]"). Empty if cfg has no bit rate.
std::string can_link_args(const InterfaceConfig& cfg);
// Does the link already run with the bit timing of `cfg`? (bit rates, FD mode, ISO / non-ISO, the sample points
// that cfg sets - the kernel rounds them to the controller's time quanta, so +-0.6 % counts as equal)
bool can_link_matches(const CanLinkInfo& link, const InterfaceConfig& cfg);

template <>
struct std::formatter<CanLinkInfo> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const CanLinkInfo& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
