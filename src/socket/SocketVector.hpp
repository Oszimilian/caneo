#pragma once

#include "LocalCanSocket.hpp"
#include "vector/VectorChannel.hpp"

#include <boost/asio.hpp>
#include <atomic>
#include <format>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>

// Channel of a Vector interface (VN16xx ...) through the XL Driver Library (Windows). Frames arrive on the channel's reader thread and are
// handed to the callback on the asio thread, like SocketCAN.
class SocketVector : public LocalCanSocket {
public:
    SocketVector(boost::asio::io_context& io, std::string interface, const vxl::Settings& settings);   // throws
    ~SocketVector() override;

    void start() override;
    void stop() override;
    void send(uint64_t id, const std::vector<uint8_t>& data, bool fd = false, bool brs = true) override;

    const std::string& interface() const { return interface_; }

    friend std::ostream& operator<<(std::ostream& os, const SocketVector& s);

private:
    boost::asio::io_context&           io_;
    std::string                        interface_;
    std::shared_ptr<vxl::Channel>     channel_;
    std::shared_ptr<std::atomic<bool>> alive_;      // false: queued frames are dropped
    int                                listener_ = 0;
    std::string                        last_error_;   // a repeating send error is printed once
};

template <>
struct std::formatter<SocketVector> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SocketVector& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
