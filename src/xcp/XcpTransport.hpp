#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Transport of XCP on CAN / CAN FD: one XCP packet per CAN frame, no transport header. Blocking, used by the
// XcpMaster worker thread only. Implementations: XcpCanTransport (local raw socket), XcpGrpcTransport (channel
// of a caneo gRPC server).
class XcpTransport {
public:
    virtual ~XcpTransport() = default;

    // Throws std::runtime_error on an error (bus off, interface down, server unreachable, ...).
    virtual void send(std::span<const uint8_t> packet) = 0;
    // Next packet of the slave, nullopt after `timeout`. Throws on an error.
    virtual std::optional<std::vector<uint8_t>> receive(std::chrono::microseconds timeout) = 0;

    std::size_t max_packet() const { return fd_ ? 64 : 8; }

    // How a packet of n bytes goes on the bus, e.g. "8 bytes -> classic CAN frame, DLC 8" (for the log).
    std::string frame_info(std::size_t n) const
    {
        if (!fd_) return std::format("{} bytes -> classic CAN frame, DLC {}", n, pad_ ? 8 : n);
        std::size_t len = pad_ ? std::max<std::size_t>(n, 8) : n;
        if (len > 8) len = len <= 12 ? 12 : len <= 16 ? 16 : len <= 20 ? 20 : len <= 24 ? 24 : len <= 32 ? 32 : len <= 48 ? 48 : 64;
        return std::format("{} bytes -> CAN FD frame {} BRS, length {}", n, brs_ ? "with" : "without", len);
    }
    // Channel, frame type, IDs (for the log).
    std::string describe() const
    {
        return std::format("{}, {}, master -> slave 0x{:X}, slave -> master 0x{:X}, padding {}", interface_,
                           fd_ ? (brs_ ? "CAN FD (BRS)" : "CAN FD (no BRS)") : "classic CAN", tx_id_, rx_id_,
                           pad_ ? "on" : "off");
    }
    // What the CAN controller of the channel really runs (bit rates, sample points, ISO FD, state, error counters),
    // e.g. from ip -details or the gRPC server. Empty = unknown. May block briefly (runs ip / asks the server).
    virtual std::string link_report() const { return {}; }
    // Did the CAN controller really transmit what was sent (TX confirmation)? Empty = unknown for this transport.
    virtual std::string tx_report() const { return {}; }
    bool        fd() const { return fd_; }
    bool        pad() const { return pad_; }
    void        set_pad(bool pad) { pad_ = pad; }
    bool        brs() const { return brs_; }
    void        set_brs(bool brs) { brs_ = brs; }   // CAN FD: bit rate switch (default on)
    const std::string& interface() const { return interface_; }

protected:
    XcpTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad)
        : interface_(std::move(interface)), tx_id_(tx_id), rx_id_(rx_id), fd_(fd), pad_(pad) {}

    std::string interface_;
    uint32_t    tx_id_, rx_id_;
    bool        fd_, pad_;
    bool        brs_ = true;
};
