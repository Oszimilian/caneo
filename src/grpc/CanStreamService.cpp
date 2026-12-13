#include "CanStreamService.hpp"
#include "logger/LogController.hpp"
#include "setup/InterfaceSetup.hpp"
#include "setup/CanLink.hpp"
#include "pcan/PcanChannel.hpp"
#include "vector/VectorChannel.hpp"
#include "socket/LocalCan.hpp"
#include "compat/print.hpp"

#include <algorithm>
#include <chrono>
#include <boost/asio/ip/host_name.hpp>
#include <boost/system/error_code.hpp>
#include <fstream>

namespace {
caneo::RawCanFrame bus_event(const std::string& iface, const bus::Status& s, const std::string& what)
{
    caneo::RawCanFrame p;
    p.set_interface(iface);
    p.set_can_id(0xFFFFFFFFu);
    p.set_bus_event(true);
    p.set_bus_state(static_cast<uint32_t>(s.state));
    p.set_bus_error(what);
    p.set_tx_errors(s.tx_errors);
    p.set_rx_errors(s.rx_errors);
    p.set_timestamp_us(std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::system_clock::now().time_since_epoch()).count());
    return p;
}
}   // namespace

void CanStreamService::broadcast_bus(const std::string& iface, const bus::Status& status, const std::string& what) {
    {
        std::lock_guard lock(interfaces_mutex_);
        if (std::ranges::none_of(interfaces_, [&](const auto& i) { return i.name == iface; })) return;
    }
    const auto proto = bus_event(iface, status, what);
    std::lock_guard lock(subs_mutex_);
    for (auto& sub : subscribers_) {
        if (!sub->interface_filter.empty() && sub->interface_filter != iface) continue;
        std::lock_guard slock(sub->mutex);
        sub->queue.push(proto);
        sub->cv.notify_one();
    }
}

void CanStreamService::broadcast(const CanFrame& frame) {
    caneo::RawCanFrame proto;
    proto.set_interface(frame.header().interface);
    proto.set_can_id(frame.header().id);
    proto.set_dlc(frame.header().dlc);
    proto.set_fd(frame.header().fd);
    proto.set_brs(frame.header().brs);
    const auto& payload = frame.payload();
    proto.set_data(std::string(payload.begin(), payload.end()));
    // RX timestamp of the frame (hardware / kernel, see SocketCAN::readFrame), not the time of forwarding
    proto.set_timestamp_us(
        std::chrono::duration_cast<std::chrono::microseconds>(
            frame.timestamp().time_since_epoch())
        .count());

    std::lock_guard lock(subs_mutex_);
    for (auto& sub : subscribers_) {
        if (!sub->interface_filter.empty() &&
            sub->interface_filter != frame.header().interface)
            continue;
        std::lock_guard slock(sub->mutex);
        sub->queue.push(proto);
        sub->cv.notify_one();
    }
}

void CanStreamService::shutdown() {
    std::lock_guard lock(subs_mutex_);
    for (auto& sub : subscribers_) {
        sub->done = true;
        sub->cv.notify_one();
    }
}

grpc::Status CanStreamService::Subscribe(grpc::ServerContext*,
                                         const caneo::SubscribeRequest* req,
                                         grpc::ServerWriter<caneo::RawCanFrame>* writer) {
    auto sub = std::make_shared<Subscriber>();
    sub->interface_filter = req->interface();

    {
        std::lock_guard lock(subs_mutex_);
        subscribers_.push_back(sub);
    }
    // tells the client that the subscription is registered (XCP waits for it before its first command)
    writer->SendInitialMetadata();
    {   // current bus state of the channels, so that a new client sees a bus off that happened before
        std::vector<std::string> names;
        {
            std::lock_guard lock(interfaces_mutex_);
            for (const auto& i : interfaces_)
                if (sub->interface_filter.empty() || sub->interface_filter == i.name) names.push_back(i.name);
        }
        std::lock_guard slock(sub->mutex);
        for (const auto& n : names)
            if (const auto s = bus::get(n); s && s->any()) {
                sub->queue.push(bus_event(n, *s, {}));
                sub->cv.notify_one();
            }
    }

    while (!sub->done) {
        std::unique_lock lock(sub->mutex);
        sub->cv.wait(lock, [&] { return !sub->queue.empty() || sub->done.load(); });

        while (!sub->queue.empty() && !sub->done) {
            caneo::RawCanFrame frame = std::move(sub->queue.front());
            sub->queue.pop();
            lock.unlock();
            if (!writer->Write(frame))
                sub->done = true;
            lock.lock();
        }
    }

    {
        std::lock_guard lock(subs_mutex_);
        std::erase(subscribers_, sub);
    }

    return grpc::Status::OK;
}

grpc::Status CanStreamService::Send(grpc::ServerContext*,
                                    const caneo::RawCanFrame* req,
                                    caneo::SendResult* result) {
    if (send_fn_) {
        const auto& raw = req->data();
        std::vector<uint8_t> data(raw.begin(), raw.end());
        if (req->fd() && fd_send_fn_)
            fd_send_fn_(req->interface(), req->can_id(), data, req->brs());
        else
            send_fn_(req->interface(), req->can_id(), data);
        result->set_ok(true);
    } else {
        result->set_ok(false);
    }
    return grpc::Status::OK;
}

static void fill_log_status(caneo::LogStatus* status, LogController* lc) {
    if (!lc) return;
    status->set_active(lc->is_logging());
    status->set_path(lc->current_path());
}

grpc::Status CanStreamService::StartLog(grpc::ServerContext*,
                                        const caneo::LogControlRequest*,
                                        caneo::LogStatus* status) {
    if (log_controller_) log_controller_->start();
    fill_log_status(status, log_controller_);
    return grpc::Status::OK;
}

grpc::Status CanStreamService::StopLog(grpc::ServerContext*,
                                       const caneo::LogControlRequest*,
                                       caneo::LogStatus* status) {
    if (log_controller_) log_controller_->stop();
    fill_log_status(status, log_controller_);
    return grpc::Status::OK;
}

grpc::Status CanStreamService::GetLogStatus(grpc::ServerContext*,
                                            const caneo::LogControlRequest*,
                                            caneo::LogStatus* status) {
    fill_log_status(status, log_controller_);
    return grpc::Status::OK;
}

void CanStreamService::set_interfaces(const std::vector<InterfaceConfig>& interfaces) {
    std::lock_guard lock(interfaces_mutex_);
    interfaces_.clear();
    for (const auto& i : interfaces)
        if (!i.is_remote()) interfaces_.push_back(i);   // only channels this caneo owns
}

grpc::Status CanStreamService::ListInterfaces(grpc::ServerContext*,
                                              const caneo::ListInterfacesRequest*,
                                              caneo::InterfaceList* list) {
    boost::system::error_code ec;
    if (auto host = boost::asio::ip::host_name(ec); !ec) list->set_host(host);
    std::lock_guard lock(interfaces_mutex_);
    for (const auto& i : interfaces_) {
        auto* info = list->add_interfaces();
        info->set_name(i.name);
        info->set_bitrate(i.virtual_can ? 0 : i.baudrate);
        info->set_data_bitrate(i.fd ? i.data_baudrate : 0);
        info->set_fd(i.fd);
        std::string state;
        if (uses_pcan(i)) {
            const auto present = pcan::list_channels();
            state = std::ranges::contains(present, i.name, &pcan::ChannelInfo::name) ? "up" : "missing";
        } else if (uses_vector(i)) {
            const auto present = vxl::list_channels();
            state = std::ranges::contains(present, i.name, &vxl::ChannelInfo::name) ? "up" : "missing";
        } else if (std::ifstream f("/sys/class/net/" + i.name + "/operstate"); !(f >> state)) {
            state = "missing";
        } else if (const auto link = read_can_link(i.name)) {
            // the real setting of the controller wins over the config (systemd-networkd, ip by hand, ConfigureInterface)
            info->set_bitrate(link->bitrate);
            info->set_data_bitrate(link->fd ? link->data_bitrate : 0);
            info->set_fd(link->fd);
            info->set_link(link->summary());
            info->set_sample_point(link->sample_point);
            info->set_data_sample_point(link->data_sample_point);
            info->set_fd_non_iso(link->fd_non_iso);
            info->set_can_state(link->state);
            info->set_tx_errors(link->tx_errors);
            info->set_rx_errors(link->rx_errors);
            info->set_clock(link->clock);
        }
        info->set_state(state);
    }
    return grpc::Status::OK;
}

grpc::Status CanStreamService::ConfigureInterface(grpc::ServerContext*, const caneo::ConfigureRequest* req,
                                                  caneo::ConfigureResult* result)
{
    InterfaceConfig want;
    {
        std::lock_guard lock(interfaces_mutex_);
        const auto it = std::ranges::find(interfaces_, req->interface(), &InterfaceConfig::name);
        if (it == interfaces_.end()) {
            result->set_error(req->interface() + ": not a channel of this server");
            return grpc::Status::OK;
        }
        if (uses_pcan(*it) || uses_vector(*it) || it->virtual_can) {
            result->set_ok(true);   // PCAN / Vector: bit rate is set when the server opens them; vcan: none
            result->set_error(req->interface() + ": bit timing is fixed by the server's configuration");
            return grpc::Status::OK;
        }
        want = *it;
    }
    want.baudrate          = req->bitrate();
    want.fd                = req->fd();
    want.data_baudrate     = req->fd() ? req->data_bitrate() : 0;
    want.sample_point      = req->sample_point();
    want.data_sample_point = req->fd() ? req->data_sample_point() : 0.0;
    want.fd_non_iso        = req->fd() && req->fd_non_iso();

    std::vector<std::string> warnings;
    const auto cmds = plan_link(want, &warnings);
    std::string err;
    for (const auto& w : warnings) err += (err.empty() ? "" : "; ") + w;
    if (err.empty() && !cmds.empty()) {
        std::println("gRPC: configure {} ({})", want.name, can_link_args(want));
        err = run_direct(cmds);
        if (err.empty()) {
            bus::reset(want.name);
            std::lock_guard lock(interfaces_mutex_);   // ListInterfaces / FD sends follow the new setting
            if (auto it = std::ranges::find(interfaces_, want.name, &InterfaceConfig::name); it != interfaces_.end())
                *it = want;
        }
    }
    const auto link = read_can_link(want.name);
    if (link) {
        result->set_link(link->summary());
        std::println("gRPC: {}", *link);
    }
    if (err.empty() && link && !can_link_matches(*link, want))
        err = "the controller did not take the setting (now: " + link->summary() + ")";
    result->set_ok(err.empty());
    result->set_error(err);
    result->set_changed(!cmds.empty());
    return grpc::Status::OK;
}

grpc::Status CanStreamService::ResetInterfaces(grpc::ServerContext*,
                                               const caneo::ResetRequest* req,
                                               caneo::ResetResult* result) {
    std::vector<std::string> names, pcan_names, vector_names, errors;
    {
        std::lock_guard lock(interfaces_mutex_);
        for (const auto& i : interfaces_)
            if (req->interfaces().empty() || std::ranges::contains(req->interfaces(), i.name))
                (uses_pcan(i) ? pcan_names : uses_vector(i) ? vector_names : names).push_back(i.name);
        for (const auto& want : req->interfaces())
            if (std::ranges::none_of(interfaces_, [&](const auto& i) { return i.name == want; }))
                errors.push_back(want + ": not a channel of this server");
    }
    std::string err = reset_interfaces(names, /*allow_privileged=*/false);
    for (const auto& name : names) bus::reset(name);   // PCAN / Vector reset their status themselves
    for (const auto& name : pcan_names)
        if (auto e = pcan::reset_channel(name); !e.empty()) errors.push_back(e);
    for (const auto& name : vector_names)
        if (auto e = vxl::reset_channel(name); !e.empty()) errors.push_back(e);
    for (const auto& e : errors) err += (err.empty() ? "" : "; ") + e;
    std::println("gRPC: reset {} channel(s){}", names.size() + pcan_names.size() + vector_names.size(), err.empty() ? "" : " - " + err);
    result->set_ok(err.empty());
    result->set_error(err);
    return grpc::Status::OK;
}
