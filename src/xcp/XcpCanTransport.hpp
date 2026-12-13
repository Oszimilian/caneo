#pragma once

#include "XcpTransport.hpp"

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <vector>

// XCP on CAN / CAN FD over a local SocketCAN interface. Uses its own raw socket that only receives the slave's ID,
// so it does not depend on the Live sockets. IDs with bit 31 set (or > 0x7FF) are 29-bit IDs.
class XcpCanTransport : public XcpTransport {
public:
    XcpCanTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad);   // throws
    ~XcpCanTransport() override;
    XcpCanTransport(const XcpCanTransport&) = delete;
    XcpCanTransport& operator=(const XcpCanTransport&) = delete;

    void send(std::span<const uint8_t> packet) override;
    std::optional<std::vector<uint8_t>> receive(std::chrono::microseconds timeout) override;
    std::string tx_report() const override;
    std::string link_report() const override;

    friend std::ostream& operator<<(std::ostream& os, const XcpCanTransport& t);

private:
    int  sock_ = -1;
    bool echo_ = false;   // the driver confirms frames after the transmission (IFF_ECHO), not when queued
    // own frames come back (CAN_RAW_RECV_OWN_MSGS, MSG_CONFIRM) once the controller sent them = ACKed on the bus
    uint64_t sent_ = 0, confirmed_ = 0;
    std::chrono::steady_clock::time_point last_sent_{}, last_confirmed_{};
};

template <>
struct std::formatter<XcpCanTransport> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const XcpCanTransport& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
