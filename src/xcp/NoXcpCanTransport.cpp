// Builds without SocketCAN (CANEO_HAS_SOCKETCAN=0, e.g. Windows): replaces XcpCanTransport.cpp.
// XCP on a local CAN channel is not possible; XCP over a gRPC SocketCAN channel (XcpGrpcTransport) works.

#include "XcpCanTransport.hpp"

#include <stdexcept>

XcpCanTransport::XcpCanTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad)
    : XcpTransport(std::move(interface), tx_id, rx_id, fd, pad)
{
    throw std::runtime_error("XCP on " + interface_ + ": SocketCAN is not available on this platform "
                             "(use a gRPC SocketCAN channel of a caneo --grpc_server)");
}

XcpCanTransport::~XcpCanTransport() = default;
void XcpCanTransport::send(std::span<const uint8_t>) {}
std::optional<std::vector<uint8_t>> XcpCanTransport::receive(std::chrono::microseconds) { return std::nullopt; }
std::string XcpCanTransport::tx_report() const { return {}; }
std::string XcpCanTransport::link_report() const { return {}; }

std::ostream& operator<<(std::ostream& os, const XcpCanTransport& t)
{
    return os << "XcpCanTransport(" << t.interface_ << ", unavailable)";
}
