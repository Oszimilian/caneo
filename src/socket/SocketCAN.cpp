#include "SocketCAN.hpp"

#include "../frame/CanFrame.hpp"
#include "BusStatus.hpp"

#include <boost/asio/error.hpp>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <linux/net_tstamp.h>
#include <net/if.h>
#include <optional>
#include "compat/print.hpp"
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

// SCM_TIMESTAMPING equals SO_TIMESTAMPING; define a fallback in case the libc
// headers don't expose the SCM alias.
#ifndef SCM_TIMESTAMPING
#define SCM_TIMESTAMPING SO_TIMESTAMPING
#endif

namespace {
// Layout of the SCM_TIMESTAMPING control message: ts[0] = software,
// ts[2] = raw hardware. Defined locally to avoid pulling in <linux/errqueue.h>.
struct ScmTimestamping {
    struct timespec ts[3];
};

// An error frame of the driver (CAN_ERR_FLAG, linux/can/error.h) -> bus status. Lost arbitration is not an error
// and is not subscribed. Protocol errors (stuff, form, ACK, ...) only come with `ip link set X type can berr-reporting on`;
// state changes (warning / passive / bus off) always.
void report_error_frame(const std::string& iface, const can_frame& f)
{
    const canid_t id = f.can_id;
    const int     tx = f.can_dlc >= 7 ? f.data[6] : -1;   // error counters (CAN_ERR_CNT / most drivers)
    const int     rx = f.can_dlc >= 8 ? f.data[7] : -1;
    std::string what;
    const auto add = [&](const char* s) { what += (what.empty() ? "" : ", ") + std::string(s); };

    if (id & CAN_ERR_BUSOFF) bus::report_state(iface, bus::State::bus_off, tx, rx);
    if (id & CAN_ERR_RESTARTED) bus::report_state(iface, bus::State::active, tx, rx);
    if (id & CAN_ERR_CRTL) {
        const uint8_t c = f.data[1];
        if (c & (CAN_ERR_CRTL_RX_PASSIVE | CAN_ERR_CRTL_TX_PASSIVE))      bus::report_state(iface, bus::State::passive, tx, rx);
        else if (c & (CAN_ERR_CRTL_RX_WARNING | CAN_ERR_CRTL_TX_WARNING)) bus::report_state(iface, bus::State::warning, tx, rx);
#ifdef CAN_ERR_CRTL_ACTIVE
        else if (c & CAN_ERR_CRTL_ACTIVE)                                 bus::report_state(iface, bus::State::active, tx, rx);
#endif
        if (c & CAN_ERR_CRTL_RX_OVERFLOW) add("RX buffer overflow");
        if (c & CAN_ERR_CRTL_TX_OVERFLOW) add("TX buffer overflow");
    }
    if (id & CAN_ERR_PROT) {
        const uint8_t t = f.data[2];
        if (t & CAN_ERR_PROT_BIT)      add("bit error");
        if (t & CAN_ERR_PROT_FORM)     add("form error");
        if (t & CAN_ERR_PROT_STUFF)    add("stuff error");
        if (t & CAN_ERR_PROT_BIT0)     add("dominant bit error");
        if (t & CAN_ERR_PROT_BIT1)     add("recessive bit error");
        if (t & CAN_ERR_PROT_OVERLOAD) add("overload");
        const uint8_t loc = f.data[3];
        if (loc == CAN_ERR_PROT_LOC_ACK || loc == CAN_ERR_PROT_LOC_ACK_DEL) add("in ACK slot");
        else if (loc == CAN_ERR_PROT_LOC_CRC_SEQ || loc == CAN_ERR_PROT_LOC_CRC_DEL) add("in CRC");
        if (what.empty()) add("protocol error");
    }
    if (id & CAN_ERR_ACK)        add("no ACK (no other node on the bus?)");
    if (id & CAN_ERR_TX_TIMEOUT) add("TX timeout");
    if (id & CAN_ERR_TRX)        add("transceiver error");
    if (id & CAN_ERR_BUSOFF)     add("bus off");
    if (what.empty() && (id & CAN_ERR_BUSERROR)) add("bus error");
    if (!what.empty()) bus::report_error(iface, what, tx, rx);
}
}  // namespace

SocketCAN::SocketCAN(boost::asio::io_context& io, std::string interface)
    : io_(io), descriptor_(io), interface_(std::move(interface)) {
    int fd = ::socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0) {
        throw std::runtime_error("Failed to open CAN socket: " + std::string(std::strerror(errno)));
    }

    struct ifreq ifr {};
    std::strncpy(ifr.ifr_name, interface_.c_str(), IFNAMSIZ - 1);
    if (::ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
        ::close(fd);
        throw std::runtime_error("Failed to get interface index for: " + interface_);
    }

    struct sockaddr_can addr {};
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error("Failed to bind CAN socket to: " + interface_);
    }

    // Echo own transmitted frames back so they appear in the trace view
    int recv_own = 1;
    if (::setsockopt(fd, SOL_CAN_RAW, CAN_RAW_RECV_OWN_MSGS, &recv_own, sizeof(recv_own)) < 0) {
        ::close(fd);
        throw std::runtime_error("Failed to set CAN_RAW_RECV_OWN_MSGS on: " + interface_);
    }

    // Receive (and allow sending) CAN FD frames. Classic frames still arrive as struct can_frame (CAN_MTU).
    int fd_frames = 1;
    fd_enabled_ = ::setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &fd_frames, sizeof(fd_frames)) == 0;

    // Error frames of the driver (bus state, protocol errors) -> bus status (trace footer). Best effort.
    can_err_mask_t err_mask = CAN_ERR_MASK & ~CAN_ERR_LOSTARB;
    ::setsockopt(fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &err_mask, sizeof(err_mask));
    bus::reset(interface_);

    // Ask the kernel to attach RX timestamps to incoming frames. Hardware
    // timestamps are used when the controller provides them, otherwise the
    // kernel software (driver RX) timestamp is delivered. Best-effort: if the
    // kernel/driver doesn't support it we silently fall back to userspace time.
    int ts_flags = SOF_TIMESTAMPING_RX_HARDWARE | SOF_TIMESTAMPING_RAW_HARDWARE |
                   SOF_TIMESTAMPING_RX_SOFTWARE | SOF_TIMESTAMPING_SOFTWARE;
    if (::setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPING, &ts_flags, sizeof(ts_flags)) < 0) {
        std::println(stderr,
                     "SocketCAN [{}]: SO_TIMESTAMPING unavailable ({}), using userspace time",
                     interface_, std::strerror(errno));
    }

    descriptor_.assign(fd);
}

SocketCAN::~SocketCAN() {
    stop();
}

void SocketCAN::start() {
    asyncRead();
}

void SocketCAN::stop() {
    boost::system::error_code ec;
    descriptor_.close(ec);
}

const std::string& SocketCAN::interface() const {
    return interface_;
}

void SocketCAN::asyncRead() {
    // Wait for readiness, then read with recvmsg() so we can pick up the
    // SCM_TIMESTAMPING ancillary data (async_read_some can't carry control msgs).
    descriptor_.async_wait(
        boost::asio::posix::stream_descriptor::wait_read,
        [this](boost::system::error_code ec) {
            if (ec) {
                if (ec != boost::asio::error::operation_aborted) {
                    std::println(stderr, "SocketCAN [{}] read error: {}", interface_, ec.message());
                }
                return;
            }

            // asio uses edge-triggered epoll, so drain everything currently
            // queued before re-arming the wait.
            while (readFrame()) {}

            asyncRead();
        });
}

bool SocketCAN::readFrame() {
    struct canfd_frame raw {};
    struct iovec iov {
        .iov_base = &raw,
        .iov_len  = sizeof(raw),
    };
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(ScmTimestamping))]{};
    struct msghdr msg {};
    msg.msg_iov        = &iov;
    msg.msg_iovlen     = 1;
    msg.msg_control    = control;
    msg.msg_controllen = sizeof(control);

    const ssize_t n = ::recvmsg(descriptor_.native_handle(), &msg, 0);
    if (n < 0)
        return false;  // EAGAIN/EWOULDBLOCK (drained) or error
    const bool is_fd = static_cast<std::size_t>(n) == CANFD_MTU;
    if (!is_fd && static_cast<std::size_t>(n) != CAN_MTU)
        return true;   // runt frame, skip but keep draining
    if (raw.can_id & CAN_ERR_FLAG) {   // error frame: always a classic can_frame
        can_frame err{};
        std::memcpy(&err, &raw, sizeof(err));
        report_error_frame(interface_, err);
        return true;
    }

    // Extract the RX timestamp (prefer hardware, fall back to software).
    std::optional<std::chrono::system_clock::time_point> ts;
    for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm != nullptr; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_TIMESTAMPING)
            continue;
        ScmTimestamping scm {};
        std::memcpy(&scm, CMSG_DATA(cm), sizeof(scm));
        const timespec& hw = scm.ts[2];
        const timespec& sw = scm.ts[0];
        auto ns = [](const timespec& t) {
            return std::chrono::seconds(t.tv_sec) + std::chrono::nanoseconds(t.tv_nsec);
        };
        auto wall = [](std::chrono::nanoseconds d) {
            return std::chrono::system_clock::time_point(
                std::chrono::duration_cast<std::chrono::system_clock::duration>(d));
        };
        if (hw.tv_sec || hw.tv_nsec) {
            // The hardware clock is not the wall clock (peak_usb: time since boot) -> map it with the
            // smallest observed offset (= the frame with the least receive latency). A jump of more than
            // 1 s (adapter re-plugged, clock set, suspend) restarts the estimate.
            const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch());
            const auto d = now - ns(hw);
            if (!hw_offset_ || d < *hw_offset_ || d - *hw_offset_ > std::chrono::seconds(1))
                hw_offset_ = d;
            ts = wall(ns(hw) + *hw_offset_);
        } else if (sw.tv_sec || sw.tv_nsec) {
            ts = wall(ns(sw));   // kernel software timestamp: CLOCK_REALTIME
        }
        break;
    }

    const uint8_t len = std::min<uint8_t>(raw.len, is_fd ? CANFD_MAX_DLEN : CAN_MAX_DLEN);
    std::vector<uint8_t> payload(raw.data, raw.data + len);
    CanHeader header{
        .id        = raw.can_id & CAN_EFF_MASK,
        .interface = interface_,
        .dlc       = len,
        .fd        = is_fd,
        .brs       = is_fd && (raw.flags & CANFD_BRS) != 0,
    };

    auto frame = std::make_unique<CanFrame>(std::move(header), std::move(payload));
    if (ts)
        frame->set_timestamp(*ts);  // else keep the construction-time fallback
    if (callback_)
        callback_(std::move(frame));

    return true;
}

// Smallest valid CAN FD payload length >= n (0..8, 12, 16, 20, 24, 32, 48, 64).
static std::size_t canfd_len(std::size_t n) {
    constexpr std::size_t LENS[] = {12, 16, 20, 24, 32, 48, 64};
    if (n <= 8) return n;
    for (auto l : LENS)
        if (n <= l) return l;
    return 64;
}

void SocketCAN::send(uint64_t id, const std::vector<uint8_t>& data, bool fd, bool brs) {
    if ((fd || data.size() > CAN_MAX_DLEN) && fd_enabled_) {
        struct canfd_frame frame{};
        frame.can_id = static_cast<canid_t>(id & CAN_EFF_MASK);
        if (frame.can_id > CAN_SFF_MASK || (id & CAN_EFF_FLAG))   // CAN_EFF_FLAG in id: 29-bit ID even if small
            frame.can_id |= CAN_EFF_FLAG;
        const std::size_t n = std::min(data.size(), std::size_t{CANFD_MAX_DLEN});
        frame.len   = static_cast<uint8_t>(canfd_len(n));
        frame.flags = brs ? CANFD_BRS : 0;
        std::copy_n(data.begin(), n, frame.data);   // padding stays 0
        boost::asio::write(descriptor_, boost::asio::buffer(&frame, sizeof(frame)));
        return;
    }
    struct can_frame frame{};
    frame.can_id  = static_cast<canid_t>(id & CAN_EFF_MASK);
    // Received frames carry the ID without flags; anything above 11 bit must
    // be sent as an extended frame, or the kernel truncates it to 11 bit.
    if (frame.can_id > CAN_SFF_MASK || (id & CAN_EFF_FLAG))
        frame.can_id |= CAN_EFF_FLAG;
    frame.can_dlc = static_cast<uint8_t>(std::min(data.size(), std::size_t{8}));
    std::copy_n(data.begin(), frame.can_dlc, frame.data);
    boost::asio::write(descriptor_, boost::asio::buffer(&frame, sizeof(frame)));
}

std::ostream& operator<<(std::ostream& os, const SocketCAN& socket) {
    return os << "SocketCAN [" << socket.interface_ << "]";
}
