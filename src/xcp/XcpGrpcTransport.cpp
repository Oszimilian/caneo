#include "XcpGrpcTransport.hpp"

#include "can_stream.grpc.pb.h"
#include "grpc/RemoteInterfaces.hpp"

#include <algorithm>
#include <grpcpp/grpcpp.h>
#include <stdexcept>

namespace {

constexpr uint32_t XCP_EXT_FLAG = 0x80000000u;   // XCP convention for 29-bit IDs
constexpr uint32_t EFF_MASK     = 0x1FFFFFFFu;

std::size_t fd_len(std::size_t n)
{
    constexpr std::size_t LENS[] = {12, 16, 20, 24, 32, 48, 64};
    if (n <= 8) return n;
    for (auto l : LENS)
        if (n <= l) return l;
    return 64;
}

}   // namespace

XcpGrpcTransport::XcpGrpcTransport(std::string interface, std::string address, std::string remote, uint32_t tx_id,
                                   uint32_t rx_id, bool fd, bool pad)
    : XcpTransport(std::move(interface), tx_id, rx_id, fd, pad), address_(std::move(address)), remote_(std::move(remote))
{
    // The channel must exist and be up on the server; its CAN FD mode decides the frame size.
    auto list = list_remote_interfaces(address_, 2000);
    if (!list) throw std::runtime_error("XCP: gRPC server " + address_ + ": " + list.error());
    const auto it = std::ranges::find(list->interfaces, remote_, &RemoteInterface::name);
    if (it == list->interfaces.end())
        throw std::runtime_error(std::format("XCP: {} has no channel {}", address_, remote_));
    if (it->state != "up" && it->state != "unknown")
        throw std::runtime_error(std::format("XCP: channel {} on {} is {}", remote_, address_, it->state));
    fd_   = fd_ || it->fd;
    link_ = it->link;

    channel_    = grpc::CreateChannel(address_, grpc::InsecureChannelCredentials());
    stub_       = caneo::CanStream::NewStub(channel_);
    stream_ctx_ = std::make_unique<grpc::ClientContext>();
    reader_     = std::thread([this] { read_loop(); });

    // Wait until the server has registered the subscription, else the first response could be missed. Servers
    // that do not send initial metadata on subscribe: give the stream a moment.
    std::unique_lock lock(mutex_);
    if (!cv_.wait_for(lock, std::chrono::milliseconds(500), [&] { return subscribed_ || !error_.empty(); })) {
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        lock.lock();
    }
    if (!error_.empty()) {
        const auto e = error_;
        lock.unlock();
        running_ = false;
        stream_ctx_->TryCancel();
        reader_.join();
        throw std::runtime_error(e);
    }
}

XcpGrpcTransport::~XcpGrpcTransport()
{
    running_ = false;
    if (stream_ctx_) stream_ctx_->TryCancel();
    if (reader_.joinable()) reader_.join();
}

void XcpGrpcTransport::read_loop()
{
    caneo::SubscribeRequest req;
    req.set_interface(remote_);
    auto reader = stub_->Subscribe(stream_ctx_.get(), req);
    reader->WaitForInitialMetadata();
    {
        std::lock_guard lock(mutex_);
        subscribed_ = true;
    }
    cv_.notify_all();

    const uint32_t rx = rx_id_ & ~XCP_EXT_FLAG & EFF_MASK;
    caneo::RawCanFrame f;
    while (reader->Read(&f)) {
        if ((f.can_id() & EFF_MASK) != rx || f.data().empty()) continue;
        {
            std::lock_guard lock(mutex_);
            rx_.emplace_back(f.data().begin(), f.data().end());
        }
        cv_.notify_all();
    }
    const auto status = reader->Finish();
    {
        std::lock_guard lock(mutex_);
        error_ = running_ ? std::format("XCP: gRPC stream of {} on {} ended ({})", remote_, address_,
                                        status.ok() ? "server closed it" : status.error_message())
                          : "XCP: transport closed";
    }
    cv_.notify_all();
}

void XcpGrpcTransport::send(std::span<const uint8_t> packet)
{
    if (packet.size() > max_packet())
        throw std::runtime_error(std::format("XCP: packet of {} bytes does not fit into a CAN{} frame", packet.size(),
                                             fd_ ? " FD" : ""));
    std::size_t len = packet.size();
    if (pad_) len = std::max<std::size_t>(len, 8);
    if (fd_) len = fd_len(len);
    std::string data(len, '\0');
    std::ranges::copy(packet, data.begin());

    caneo::RawCanFrame frame;
    frame.set_interface(remote_);
    frame.set_can_id(tx_id_ & ~XCP_EXT_FLAG & EFF_MASK);
    frame.set_dlc(static_cast<uint32_t>(len));
    frame.set_data(std::move(data));
    frame.set_fd(fd_);
    frame.set_brs(fd_ && brs_);

    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(1));
    caneo::SendResult result;
    const auto status = stub_->Send(&ctx, frame, &result);
    if (!status.ok())
        throw std::runtime_error(std::format("XCP: send to {} on {} failed: {}", remote_, address_, status.error_message()));
    if (!result.ok())
        throw std::runtime_error(std::format("XCP: the server {} cannot send on {}", address_, remote_));
}

std::optional<std::vector<uint8_t>> XcpGrpcTransport::receive(std::chrono::microseconds timeout)
{
    std::unique_lock lock(mutex_);
    cv_.wait_for(lock, timeout, [&] { return !rx_.empty() || !error_.empty(); });
    if (!rx_.empty()) {
        auto p = std::move(rx_.front());
        rx_.pop_front();
        return p;
    }
    if (!error_.empty()) throw std::runtime_error(error_);
    return std::nullopt;
}

std::string XcpGrpcTransport::link_report() const
{
    auto list = list_remote_interfaces(address_, 1000);
    if (list)
        if (const auto it = std::ranges::find(list->interfaces, remote_, &RemoteInterface::name); it != list->interfaces.end())
            return std::format("{} on {}: {}", remote_, list->host.empty() ? address_ : list->host,
                               it->link.empty() ? std::format("{} (server reports no bit timing - old caneo there?)", it->state) : it->link);
    return link_.empty() ? std::string{} : remote_ + ": " + link_ + " (at connect)";
}

std::ostream& operator<<(std::ostream& os, const XcpGrpcTransport& t)
{
    return os << "XcpGrpcTransport(" << t.interface_ << " = " << t.remote_ << " @ " << t.address_
              << (t.fd_ ? ", CAN FD" : ", CAN") << ", tx 0x" << std::hex << t.tx_id_ << ", rx 0x" << t.rx_id_ << std::dec
              << ")";
}
