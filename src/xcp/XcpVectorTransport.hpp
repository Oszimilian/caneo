#pragma once

#include "XcpTransport.hpp"
#include "vector/VectorChannel.hpp"

#include <condition_variable>
#include <deque>
#include <format>
#include <memory>
#include <mutex>
#include <ostream>
#include <sstream>

// XCP on CAN / CAN FD over a Vector channel (XL Driver Library, Windows). Shares the channel with the live view and
// only queues the frames with the slave's ID.
class XcpVectorTransport : public XcpTransport {
public:
    XcpVectorTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad,
                     const vxl::Settings& settings);   // throws
    ~XcpVectorTransport() override;
    XcpVectorTransport(const XcpVectorTransport&) = delete;
    XcpVectorTransport& operator=(const XcpVectorTransport&) = delete;

    void send(std::span<const uint8_t> packet) override;
    std::optional<std::vector<uint8_t>> receive(std::chrono::microseconds timeout) override;

    friend std::ostream& operator<<(std::ostream& os, const XcpVectorTransport& t);

private:
    std::shared_ptr<vxl::Channel>   channel_;
    int                              listener_ = 0;
    std::mutex                       mutex_;
    std::condition_variable          cv_;
    std::deque<std::vector<uint8_t>> queue_;
};

template <>
struct std::formatter<XcpVectorTransport> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const XcpVectorTransport& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
