#include "SocketGrpc.hpp"

#include "frame/CanFrame.hpp"
#include "BusStatus.hpp"
#include "compat/print.hpp"

#include <algorithm>
#include <chrono>
#include <grpcpp/grpcpp.h>

SocketGrpc::SocketGrpc(boost::asio::io_context& io,
                       std::string interface,
                       std::string server_address,
                       std::string remote)
    : io_(io)
    , interface_(std::move(interface))
    , server_address_(std::move(server_address))
    , remote_(remote.empty() ? interface_ : std::move(remote)) {}

SocketGrpc::~SocketGrpc() {
    stop();
}

void SocketGrpc::start() {
    running_ = true;

    send_channel_ = grpc::CreateChannel(server_address_, grpc::InsecureChannelCredentials());
    send_stub_    = caneo::CanStream::NewStub(send_channel_);

    reader_thread_ = std::thread([this]() {
        while (running_) {
            auto channel = grpc::CreateChannel(server_address_,
                                               grpc::InsecureChannelCredentials());
            auto stub = caneo::CanStream::NewStub(channel);
            auto ctx  = std::make_unique<grpc::ClientContext>();

            {
                std::lock_guard lock(ctx_mutex_);
                current_ctx_ = ctx.get();
            }

            caneo::SubscribeRequest req;
            req.set_interface(remote_);
            auto reader = stub->Subscribe(ctx.get(), req);

            connected_ = true;
            caneo::RawCanFrame proto_frame;
            while (running_ && reader->Read(&proto_frame)) {
                if (proto_frame.bus_event()) {   // bus state / error of the server's channel
                    const auto st = static_cast<bus::State>(std::min<uint32_t>(proto_frame.bus_state(), 4));
                    const int  tx = proto_frame.tx_errors(), rx = proto_frame.rx_errors();
                    if (st == bus::State::unknown && proto_frame.bus_error().empty()) {
                        bus::reset(interface_);
                        continue;
                    }
                    if (st != bus::State::unknown) bus::report_state(interface_, st, tx, rx);
                    if (!proto_frame.bus_error().empty()) bus::report_error(interface_, proto_frame.bus_error(), tx, rx);
                    continue;
                }
                CanHeader hdr{
                    .id        = proto_frame.can_id(),
                    .interface = interface_,
                    .dlc       = static_cast<uint8_t>(proto_frame.dlc()),
                    .fd        = proto_frame.fd(),
                    .brs       = proto_frame.brs(),
                };
                const auto& data = proto_frame.data();
                std::vector<uint8_t> payload(data.begin(), data.end());
                auto frame = std::make_unique<CanFrame>(std::move(hdr), std::move(payload));
                if (proto_frame.timestamp_us() != 0)
                    frame->set_timestamp(map_remote_time(proto_frame.timestamp_us()));
                boost::asio::post(io_, [this, f = std::move(frame)]() mutable {
                    if (callback_) callback_(std::move(f));
                });
            }

            connected_ = false;

            {
                std::lock_guard lock(ctx_mutex_);
                current_ctx_ = nullptr;
            }

            if (running_)
                std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    });
}

// The server's timestamps (taken at its CAN controller) run on the server's clock, which need not be synchronised
// with ours (the Pi has no NTP on an isolated network). Map them with the smallest seen offset (= the frame
// with the least network latency): the spacing of the frames stays the one measured at the hardware. A jump of
// more than 1 s (server clock set, reconnect to another server) restarts the estimate.
std::chrono::system_clock::time_point SocketGrpc::map_remote_time(int64_t remote_us) {
    using namespace std::chrono;
    const auto now = duration_cast<microseconds>(system_clock::now().time_since_epoch());
    const auto d   = now - microseconds(remote_us);
    if (!remote_offset_ || d < *remote_offset_ || d - *remote_offset_ > seconds(1))
        remote_offset_ = d;
    return system_clock::time_point(duration_cast<system_clock::duration>(microseconds(remote_us) + *remote_offset_));
}

void SocketGrpc::stop() {
    running_ = false;
    {
        std::lock_guard lock(ctx_mutex_);
        if (current_ctx_) current_ctx_->TryCancel();
    }
    if (reader_thread_.joinable()) reader_thread_.join();
}

void SocketGrpc::send(uint64_t id, const std::vector<uint8_t>& data, bool fd, bool brs) {
    if (!send_stub_) return;
    caneo::RawCanFrame frame;
    frame.set_interface(remote_);
    frame.set_can_id(static_cast<uint32_t>(id));
    frame.set_dlc(static_cast<uint32_t>(data.size()));
    frame.set_data(std::string(data.begin(), data.end()));
    if (fd) {
        frame.set_fd(true);
        frame.set_brs(brs);
    }
    caneo::SendResult result;
    grpc::ClientContext ctx;
    const grpc::Status status = send_stub_->Send(&ctx, frame, &result);
    if (!status.ok())
        std::println(stderr, "SocketGrpc::send [{}] failed: {}", interface_, status.error_message());
}

std::ostream& operator<<(std::ostream& os, const SocketGrpc& s) {
    return os << "SocketGrpc [" << s.interface_ << "] -> " << s.server_address_ << " [" << s.remote_ << "]";
}
