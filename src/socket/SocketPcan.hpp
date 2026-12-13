#pragma once

#include "LocalCanSocket.hpp"
#include "pcan/PcanChannel.hpp"

#include <boost/asio.hpp>
#include <atomic>
#include <format>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>

// Channel of a PEAK adapter through PCAN-Basic (Windows). Frames arrive on the channel's reader thread and are
// handed to the callback on the asio thread, like SocketCAN.
class SocketPcan : public LocalCanSocket {
public:
    SocketPcan(boost::asio::io_context& io, std::string interface, const pcan::Settings& settings);   // throws
    ~SocketPcan() override;

    void start() override;
    void stop() override;
    void send(uint64_t id, const std::vector<uint8_t>& data, bool fd = false, bool brs = true) override;

    const std::string& interface() const { return interface_; }

    friend std::ostream& operator<<(std::ostream& os, const SocketPcan& s);

private:
    boost::asio::io_context&           io_;
    std::string                        interface_;
    std::shared_ptr<pcan::Channel>     channel_;
    std::shared_ptr<std::atomic<bool>> alive_;      // false: queued frames are dropped
    int                                listener_ = 0;
    std::string                        last_error_;   // a repeating send error is printed once
};

template <>
struct std::formatter<SocketPcan> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SocketPcan& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
