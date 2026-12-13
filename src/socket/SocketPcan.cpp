#include "SocketPcan.hpp"

#include "frame/CanFrame.hpp"
#include "compat/print.hpp"

SocketPcan::SocketPcan(boost::asio::io_context& io, std::string interface, const pcan::Settings& settings)
    : io_(io), interface_(std::move(interface)), channel_(pcan::Channel::open(interface_, settings))
{
}

SocketPcan::~SocketPcan() { stop(); }

void SocketPcan::start()
{
    if (!channel_ || listener_) return;
    alive_    = std::make_shared<std::atomic<bool>>(true);
    listener_ = channel_->add_listener([this, alive = alive_](const pcan::Frame& f) {
        CanHeader hdr{
            .id        = f.id,
            .interface = interface_,
            .dlc       = static_cast<uint8_t>(f.data.size()),
            .fd        = f.fd,
            .brs       = f.brs,
        };
        auto frame = std::make_unique<CanFrame>(std::move(hdr), f.data);
        frame->set_timestamp(f.time);
        boost::asio::post(io_, [this, alive, p = std::move(frame)]() mutable {
            if (*alive && callback_) callback_(std::move(p));
        });
    });
}

void SocketPcan::stop()
{
    if (alive_) *alive_ = false;
    if (channel_ && listener_) channel_->remove_listener(listener_);
    listener_ = 0;
    channel_.reset();
}

void SocketPcan::send(uint64_t id, const std::vector<uint8_t>& data, bool fd, bool brs)
{
    if (!channel_) return;
    const auto error = channel_->send(static_cast<uint32_t>(id), data, fd, brs);
    if (!error.empty() && error != last_error_) std::println(stderr, "Send failed: {}", error);
    last_error_ = error;
}

std::ostream& operator<<(std::ostream& os, const SocketPcan& s)
{
    return os << "SocketPcan [" << s.interface_ << "]";
}
