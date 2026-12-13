#pragma once

#include "XcpTransport.hpp"
#include "can_stream.grpc.pb.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <memory>
#include <mutex>
#include <ostream>
#include <sstream>
#include <thread>


// XCP on CAN / CAN FD over a channel of a caneo gRPC server (`grpc_socketcan` block, e.g. the Raspberry Pi):
// CROs go out with the Send RPC, an own Subscribe stream of the channel delivers the slave's packets (filtered on
// rx_id here). CAN FD is taken from the server's channel (ListInterfaces); `fd` only forces it on.
class XcpGrpcTransport : public XcpTransport {
public:
    // address = "host:port", remote = channel name on the server, interface = local name (messages)
    XcpGrpcTransport(std::string interface, std::string address, std::string remote, uint32_t tx_id, uint32_t rx_id,
                     bool fd, bool pad);   // throws (server unreachable, channel missing / down)
    ~XcpGrpcTransport() override;
    XcpGrpcTransport(const XcpGrpcTransport&) = delete;
    XcpGrpcTransport& operator=(const XcpGrpcTransport&) = delete;

    void send(std::span<const uint8_t> packet) override;
    std::optional<std::vector<uint8_t>> receive(std::chrono::microseconds timeout) override;

    friend std::ostream& operator<<(std::ostream& os, const XcpGrpcTransport& t);

    // the server's view of its channel (ListInterfaces, asked again: state and error counters change)
    std::string link_report() const override;

private:
    void read_loop();

    std::string                             address_, remote_;
    std::string                             link_;   // the server's link summary at connect
    std::shared_ptr<grpc::Channel>          channel_;
    std::unique_ptr<caneo::CanStream::Stub> stub_;
    std::unique_ptr<grpc::ClientContext>    stream_ctx_;
    std::thread                             reader_;
    std::atomic<bool>                       running_{true};

    std::mutex                          mutex_;   // rx_, error_, subscribed_
    std::condition_variable             cv_;
    std::deque<std::vector<uint8_t>>    rx_;
    std::string                         error_;   // stream ended
    bool                                subscribed_ = false;
};

template <>
struct std::formatter<XcpGrpcTransport> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const XcpGrpcTransport& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
