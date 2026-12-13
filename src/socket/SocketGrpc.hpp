#pragma once

#include "Socket.hpp"
#include "can_stream.grpc.pb.h"

#include <boost/asio.hpp>
#include <atomic>
#include <chrono>
#include <optional>
#include <format>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>
#include <thread>

class SocketGrpc : public Socket {
public:
    // interface = local channel name (frames carry it); remote = channel name on the server (empty = same name)
    SocketGrpc(boost::asio::io_context& io, std::string interface, std::string server_address, std::string remote = {});
    ~SocketGrpc() override;

    void start() override;
    void stop() override;

    const std::string& interface() const { return interface_; }
    const std::string& server_address() const { return server_address_; }
    bool               connected() const { return connected_; }

    // fd: CAN FD frame even with <= 8 bytes (> 8 bytes are always FD), brs: bit rate switch; bit 31 of id = 29-bit ID
    void send(uint64_t id, const std::vector<uint8_t>& data, bool fd = false, bool brs = true);

    friend std::ostream& operator<<(std::ostream& os, const SocketGrpc& s);

private:
    std::chrono::system_clock::time_point map_remote_time(int64_t remote_us);   // reader thread only

    boost::asio::io_context& io_;
    std::string              interface_;
    std::string              server_address_;
    std::string              remote_;
    std::atomic<bool>        running_{false};
    std::atomic<bool>        connected_{false};
    std::thread              reader_thread_;
    std::optional<std::chrono::microseconds> remote_offset_;   // our clock - server clock (see map_remote_time)

    // Protects current_ctx_ so stop() can cancel an in-progress Read()
    std::mutex           ctx_mutex_;
    grpc::ClientContext* current_ctx_ = nullptr;

    // Persistent stub for outgoing Send RPCs (thread-safe).
    std::shared_ptr<grpc::Channel>          send_channel_;
    std::unique_ptr<caneo::CanStream::Stub> send_stub_;
};

template <>
struct std::formatter<SocketGrpc> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SocketGrpc& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
