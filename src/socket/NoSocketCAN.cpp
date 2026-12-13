// Builds without SocketCAN (CANEO_HAS_SOCKETCAN=0, e.g. Windows): replaces SocketCAN.cpp,
// InterfaceSetup.cpp and CanDevices.cpp (XCP: xcp/NoXcpCanTransport.cpp). Local CAN channels cannot be
// opened; remote channels (gRPC SocketCAN blocks, --grpc_client) work as on Linux.

#include "socket/LocalCan.hpp"
#include "socket/SocketCAN.hpp"
#include "setup/CanDevices.hpp"
#include "setup/InterfaceSetup.hpp"

#include <cstdio>
#include <format>
#include <stdexcept>

namespace {
std::runtime_error unsupported(const std::string& what)
{
    return std::runtime_error(std::format("{}: SocketCAN is not available on this platform "
                                          "(use a gRPC SocketCAN channel of a caneo --grpc_server)", what));
}
}   // namespace

// --- SocketCAN -------------------------------------------------------------------------------------------

SocketCAN::SocketCAN(boost::asio::io_context& io, std::string interface)
    : io_(io), interface_(std::move(interface))
{
    throw unsupported(interface_);
}

SocketCAN::~SocketCAN() = default;
void SocketCAN::start() {}
void SocketCAN::stop() {}
const std::string& SocketCAN::interface() const { return interface_; }
void SocketCAN::send(uint64_t, const std::vector<uint8_t>&, bool, bool) {}
void SocketCAN::asyncRead() {}
bool SocketCAN::readFrame() { return false; }

std::ostream& operator<<(std::ostream& os, const SocketCAN& socket)
{
    return os << "SocketCAN [" << socket.interface_ << "] (unavailable)";
}

// --- Interface setup / device detection ------------------------------------------------------------------

std::vector<std::string> plan_setup(const Config& cfg, std::vector<std::string>* warnings)
{
    if (warnings)
        for (const auto& ic : cfg.interfaces)
            if (!ic.is_remote() && !uses_pcan(ic) && !uses_vector(ic)) warnings->push_back(std::format("{}: local SocketCAN channel not available", ic.name));
    return {};
}

std::string run_privileged(const std::vector<std::string>& commands, bool)
{
    return commands.empty() ? std::string{} : std::string("privileged interface setup is not available on this platform");
}

std::vector<std::string> plan_link(const InterfaceConfig& iface, std::vector<std::string>* warnings)
{
    if (warnings) warnings->push_back(std::format("{}: local SocketCAN channel not available", iface.name));
    return {};
}

std::string run_direct(const std::vector<std::string>& commands)
{
    return commands.empty() ? std::string{} : std::string("interface setup is not available on this platform");
}

void setup_interfaces(const Config& cfg)
{
    std::vector<std::string> warnings;
    plan_setup(cfg, &warnings);
    for (const auto& w : warnings) std::fputs((w + "\n").c_str(), stderr);
}

std::string reset_interfaces(const std::vector<std::string>& names, bool, bool)
{
    std::string out;
    for (const auto& n : names) out += (out.empty() ? "" : "; ") + n + ": local SocketCAN not available";
    return out;
}

std::vector<CanDevice>        detect_can_devices() { return {}; }
std::vector<CanInterfaceInfo> detect_can_interfaces() { return {}; }
