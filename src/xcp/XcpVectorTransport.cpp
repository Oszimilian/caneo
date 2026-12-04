#include "XcpVectorTransport.hpp"

#include <algorithm>
#include <stdexcept>
#include <thread>

namespace {
// bit 31 or a value above 0x7FF = 29-bit ID, as in XcpCanTransport; the channel derives the flag from the value
uint32_t plain_id(uint32_t id) { return id & 0x1FFFFFFFu; }
}   // namespace

XcpVectorTransport::XcpVectorTransport(std::string interface, uint32_t tx_id, uint32_t rx_id, bool fd, bool pad,
                                   const vxl::Settings& settings)
    : XcpTransport(std::move(interface), tx_id, rx_id, fd, pad), channel_(vxl::Channel::open(interface_, settings))
{
    listener_ = channel_->add_listener([this](const vxl::Frame& f) {
        if (f.id != plain_id(rx_id_) || f.data.empty()) return;
        {
            std::lock_guard lock(mutex_);
            if (queue_.size() >= 4096) queue_.pop_front();
            queue_.push_back(f.data);
        }
        cv_.notify_one();
    });
}

XcpVectorTransport::~XcpVectorTransport() { channel_->remove_listener(listener_); }

void XcpVectorTransport::send(std::span<const uint8_t> packet)
{
    if (packet.size() > max_packet())
        throw std::runtime_error(std::format("XCP: packet of {} bytes does not fit into a CAN{} frame", packet.size(),
                                             fd_ ? " FD" : ""));
    std::vector<uint8_t> data(packet.begin(), packet.end());
    if (pad_ && data.size() < 8) data.resize(8, 0);   // FD: the channel pads on to the next valid length
    auto error = channel_->send(plain_id(tx_id_), data, fd_);
    if (!error.empty()) {   // TX queue full: give the bus a moment, then once more
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        error = channel_->send(plain_id(tx_id_), data, fd_);
    }
    if (!error.empty()) throw std::runtime_error("XCP: send failed, " + error);
}

std::optional<std::vector<uint8_t>> XcpVectorTransport::receive(std::chrono::microseconds timeout)
{
    std::unique_lock lock(mutex_);
    if (!cv_.wait_for(lock, std::max(timeout, std::chrono::microseconds(0)), [this] { return !queue_.empty(); }))
        return std::nullopt;
    auto packet = std::move(queue_.front());
    queue_.pop_front();
    return packet;
}

std::ostream& operator<<(std::ostream& os, const XcpVectorTransport& t)
{
    return os << "XcpVectorTransport(" << t.interface_ << (t.fd_ ? ", CAN FD" : ", CAN") << ", tx 0x" << std::hex
              << t.tx_id_ << ", rx 0x" << t.rx_id_ << std::dec << ")";
}
