#include "RemoteInterfaces.hpp"

#include "can_stream.grpc.pb.h"
#include "config/Config.hpp"

#include <chrono>
#include <grpcpp/grpcpp.h>

namespace {

std::string status_text(const grpc::Status& status)
{
    switch (status.error_code()) {
    case grpc::StatusCode::DEADLINE_EXCEEDED:
    case grpc::StatusCode::UNAVAILABLE:
        return "not reachable (is caneo --grpc_server running there?)";
    case grpc::StatusCode::UNIMPLEMENTED:
        return "server is too old - update caneo there";
    default:
        return status.error_message();
    }
}

}   // namespace

std::expected<void, std::string> reset_remote_interfaces(const std::string& address, const std::vector<std::string>& names,
                                                         int timeout_ms)
{
    if (address.empty()) return std::unexpected("no address");
    auto stub = caneo::CanStream::NewStub(grpc::CreateChannel(address, grpc::InsecureChannelCredentials()));
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(timeout_ms));
    caneo::ResetRequest req;
    for (const auto& n : names) req.add_interfaces(n);
    caneo::ResetResult resp;
    if (const grpc::Status status = stub->ResetInterfaces(&ctx, req, &resp); !status.ok())
        return std::unexpected(status_text(status));
    if (!resp.ok()) return std::unexpected(resp.error());
    return {};
}

std::expected<RemoteInterfaceList, std::string> list_remote_interfaces(const std::string& address, int timeout_ms)
{
    if (address.empty()) return std::unexpected("no address");
    auto channel = grpc::CreateChannel(address, grpc::InsecureChannelCredentials());
    auto stub    = caneo::CanStream::NewStub(channel);
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(timeout_ms));
    caneo::ListInterfacesRequest req;
    caneo::InterfaceList         resp;
    const grpc::Status status = stub->ListInterfaces(&ctx, req, &resp);
    if (!status.ok()) return std::unexpected(status_text(status));
    RemoteInterfaceList out;
    out.host = resp.host();
    for (const auto& i : resp.interfaces())
        out.interfaces.push_back({.name = i.name(), .bitrate = i.bitrate(), .data_bitrate = i.data_bitrate(), .fd = i.fd(),
                                  .state = i.state(), .link = i.link(), .sample_point = i.sample_point(),
                                  .data_sample_point = i.data_sample_point(), .fd_non_iso = i.fd_non_iso(),
                                  .can_state = i.can_state(),
                                  .tx_errors = i.link().empty() ? -1 : i.tx_errors(),
                                  .rx_errors = i.link().empty() ? -1 : i.rx_errors()});
    return out;
}

std::expected<RemoteConfigureResult, std::string> configure_remote_interface(const std::string& address, const std::string& remote_name,
                                                                             const InterfaceConfig& want, int timeout_ms)
{
    if (address.empty()) return std::unexpected("no address");
    auto stub = caneo::CanStream::NewStub(grpc::CreateChannel(address, grpc::InsecureChannelCredentials()));
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(timeout_ms));
    caneo::ConfigureRequest req;
    req.set_interface(remote_name);
    req.set_bitrate(want.baudrate);
    req.set_fd(want.fd);
    req.set_data_bitrate(want.data_baudrate);
    req.set_sample_point(want.sample_point);
    req.set_data_sample_point(want.data_sample_point);
    req.set_fd_non_iso(want.fd_non_iso);
    caneo::ConfigureResult resp;
    if (const grpc::Status status = stub->ConfigureInterface(&ctx, req, &resp); !status.ok())
        return std::unexpected(status_text(status));
    if (!resp.ok()) return std::unexpected(resp.error() + (resp.link().empty() ? "" : " - now: " + resp.link()));
    return RemoteConfigureResult{resp.changed(), resp.link()};
}

std::vector<std::string> configure_remote_channels(const std::vector<InterfaceConfig>& interfaces, std::vector<std::string>& errors)
{
    std::vector<std::string> lines;
    for (const auto& ic : interfaces) {
        if (!ic.is_remote() || ic.baudrate == 0) continue;   // no Baudrate block: the server keeps its setting
        const auto r = configure_remote_interface(ic.grpc, ic.remote_name(), ic);
        if (!r) {
            errors.push_back(std::format("{} ({} on {}): {}", ic.name, ic.remote_name(), ic.grpc, r.error()));
            continue;
        }
        lines.push_back(std::format("{}: {}{}", ic.name, r->link.empty() ? "configured" : r->link,
                                    r->changed ? " (reconfigured)" : ""));
    }
    return lines;
}

std::ostream& operator<<(std::ostream& os, const RemoteInterface& i)
{
    os << i.name << " (" << i.state;
    if (i.bitrate) os << ", " << i.bitrate / 1000 << " kbit/s";
    if (i.fd) os << ", FD" << (i.data_bitrate ? " " + std::to_string(i.data_bitrate / 1000) + " kbit/s" : "");
    if (!i.link.empty()) os << "; " << i.link;
    return os << ")";
}

std::ostream& operator<<(std::ostream& os, const RemoteInterfaceList& l)
{
    os << "RemoteInterfaceList(" << l.host << ": ";
    for (std::size_t i = 0; i < l.interfaces.size(); ++i) os << (i ? ", " : "") << l.interfaces[i];
    return os << ")";
}
