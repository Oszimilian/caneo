#include "LocalCan.hpp"

#include "SocketCAN.hpp"
#include "SocketPcan.hpp"
#include "SocketVector.hpp"
#include "compat/platform.hpp"

bool uses_pcan(const InterfaceConfig& cfg)
{
    return !cfg.is_remote() && (cfg.pcan || (!platform::has_socketcan && pcan::parse_channel(cfg.name)));
}

bool uses_vector(const InterfaceConfig& cfg)
{
    return !cfg.is_remote() && (cfg.vector || (!platform::has_socketcan && vxl::is_channel_name(cfg.name)));
}

std::unique_ptr<LocalCanSocket> open_local_can(boost::asio::io_context& io, const InterfaceConfig& cfg)
{
    if (uses_vector(cfg)) {
        vxl::Settings s;
        if (cfg.baudrate > 0) s.baudrate = cfg.baudrate;
        s.fd = cfg.fd;
        if (cfg.data_baudrate > 0) s.data_baudrate = cfg.data_baudrate;
        return std::make_unique<SocketVector>(io, cfg.name, s);
    }
    if (!uses_pcan(cfg)) return std::make_unique<SocketCAN>(io, cfg.name);
    pcan::Settings s;
    if (cfg.baudrate > 0) s.baudrate = cfg.baudrate;
    s.fd = cfg.fd;
    if (cfg.data_baudrate > 0) s.data_baudrate = cfg.data_baudrate;
    return std::make_unique<SocketPcan>(io, cfg.name, s);
}
