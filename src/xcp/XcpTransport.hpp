#pragma once

#include <chrono>
#include <cstdint>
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
    bool        fd() const { return fd_; }
    bool        pad() const { return pad_; }
    void        set_pad(bool pad) { pad_ = pad; }
    const std::string& interface() const { return interface_; }

protected:
    XcpTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad)
        : interface_(std::move(interface)), tx_id_(tx_id), rx_id_(rx_id), fd_(fd), pad_(pad) {}

    std::string interface_;
    uint32_t    tx_id_, rx_id_;
    bool        fd_, pad_;
};
