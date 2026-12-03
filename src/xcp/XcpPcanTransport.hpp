#pragma once

#include "XcpTransport.hpp"
#include "pcan/PcanChannel.hpp"

#include <condition_variable>
#include <deque>
#include <format>
#include <memory>
#include <mutex>
#include <ostream>
#include <sstream>

// XCP on CAN / CAN FD over a PCAN channel (PCAN-Basic, Windows). Shares the channel with the live view and
// only queues the frames with the slave's ID.
class XcpPcanTransport : public XcpTransport {
public:
    XcpPcanTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad,
                     const pcan::Settings& settings);   // throws
    ~XcpPcanTransport() override;
    XcpPcanTransport(const XcpPcanTransport&) = delete;
    XcpPcanTransport& operator=(const XcpPcanTransport&) = delete;

    void send(std::span<const uint8_t> packet) override;
    std::optional<std::vector<uint8_t>> receive(std::chrono::microseconds timeout) override;

    friend std::ostream& operator<<(std::ostream& os, const XcpPcanTransport& t);

private:
    std::shared_ptr<pcan::Channel>   channel_;
    int                              listener_ = 0;
    std::mutex                       mutex_;
    std::condition_variable          cv_;
    std::deque<std::vector<uint8_t>> queue_;
};

template <>
struct std::formatter<XcpPcanTransport> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const XcpPcanTransport& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
