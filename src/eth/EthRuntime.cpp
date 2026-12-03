#include "EthRuntime.hpp"

#include "ProtoSchema.hpp"
#include "ProtoValue.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>
#include <set>
#ifndef _WIN32
#include <sys/socket.h>
#endif

// windows.h (via asio) maps GetMessage to GetMessageA, which breaks protobuf's Reflection::GetMessage
#ifdef GetMessage
#undef GetMessage
#endif

namespace asio = boost::asio;
using udp      = asio::ip::udp;
namespace pb   = google::protobuf;

namespace eth {

int in_ports(const PipelineNodeSpec& n)
{
    return n.type == "udp_in" ? 0 : is_eth_block(n.type) ? 1 : 0;
}

int out_ports(const PipelineNodeSpec& n)
{
    return n.type == "udp_out" || n.type == "live" ? 0 : is_eth_block(n.type) ? 1 : 0;
}

bool is_eth_block(const std::string& type)
{
    return type == "udp_in" || type == "udp_out" || type == "proto_decode" || type == "proto_encode" ||
           type == "process" || type == "live";
}

}   // namespace eth

namespace {

double steady_s()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A datagram "is" a message type if it parses and nothing ends up in the unknown fields (also in sub-messages).
bool clean(const pb::Message& m)
{
    const auto* r = m.GetReflection();
    if (!r->GetUnknownFields(m).empty()) return false;
    std::vector<const pb::FieldDescriptor*> fields;
    r->ListFields(m, &fields);
    for (const auto* f : fields) {
        if (f->cpp_type() != pb::FieldDescriptor::CPPTYPE_MESSAGE) continue;
        if (f->is_repeated()) {
            for (int i = 0; i < r->FieldSize(m, f); ++i)
                if (!clean(r->GetRepeatedMessage(m, f, i))) return false;
        } else if (!clean(r->GetMessage(m, f))) {
            return false;
        }
    }
    return true;
}

}   // namespace

// ─── the running pipeline ──────────────────────────────────────────────────

struct EthRuntime::Graph : std::enable_shared_from_this<Graph> {
    struct Type {   // one message type of a stream
        const pb::Descriptor* desc = nullptr;
        std::size_t           stat = 0;      // index in snapshot_.streams
        double                last_rx = -1.0;
        uint64_t              last_count = 0;
        double                last_rate_t = 0.0;
        double                text_t = -1.0;
    };
    struct Stream {   // decode or encode block
        int                                id = 0;
        std::string                        name;
        std::shared_ptr<const ProtoSchema> schema;
        std::vector<Type>                  types;    // all messages of the .proto file
        std::vector<std::size_t>           outs;     // encode: udp_out blocks
        uint64_t                           unmatched = 0;   // decode: datagrams that fit no type
    };
    struct UdpIn {
        int                          id = 0;
        std::unique_ptr<udp::socket> sock;
        std::vector<std::size_t>     decoders;
        std::vector<char>            buf = std::vector<char>(65536);
    };
    struct UdpOut {
        int                          id = 0;
        std::unique_ptr<udp::socket> sock;
        udp::endpoint                ep;
    };

    EthRuntime&          rt;
    std::vector<Stream>  decoders, encoders;
    std::vector<UdpIn>   ins;
    std::vector<UdpOut>  outs;
    bool                 alive = true;

    explicit Graph(EthRuntime& r) : rt(r) {}

    // ── publishing (io thread) ──

    void publish(Stream& s, Type& t, const pb::Message& m, const std::string& raw, std::chrono::system_clock::time_point ts)
    {
        std::vector<DecodedSignal> sig;
        proto_value::flatten(m, sig);
        const double now  = steady_s();
        const double prev = t.last_rx;
        t.last_rx = now;
        {
            std::lock_guard lock(rt.mutex_);
            auto& st = rt.snapshot_.streams[t.stat];
            ++st.count;
            st.bytes    = raw.size();
            st.delta_ms = prev < 0.0 ? -1.0 : (now - prev) * 1e3;
            st.signals  = sig;
            if (now - t.text_t > 0.1) {
                t.text_t = now;
                st.text  = m.DebugString();
            }
        }
        if (!rt.frame_fn_) return;
        const std::vector<uint8_t> payload(raw.begin(), raw.end());
        CanFrame f(CanHeader{.id = 0, .interface = eth::iface(s.name),
                             .dlc = static_cast<uint8_t>(std::min<std::size_t>(raw.size(), 255))},
                   payload);
        f.set_msg_name(t.desc->name());
        for (auto& d : sig) f.addDecoded(std::move(d));
        f.set_timestamp(ts);
        rt.frame_fn_(f);
    }

    void stat_error(std::size_t stat, const std::string& e)
    {
        std::lock_guard lock(rt.mutex_);
        auto& st = rt.snapshot_.streams[stat];
        ++st.errors;
        st.error = e;
    }

    // ── receive ──

    void arm(std::size_t i)
    {
        auto self = shared_from_this();
        ins[i].sock->async_wait(udp::socket::wait_read, [self, i](const boost::system::error_code& ec) {
            if (ec || !self->alive) return;
            self->drain(i);
            self->arm(i);
        });
    }

    void drain(std::size_t i)
    {
        auto& in = ins[i];
        for (;;) {
#ifdef _WIN32
            // No kernel receive timestamp: the time of reading (the socket is non-blocking, would_block ends the drain)
            boost::system::error_code ec;
            const std::size_t n = in.sock->receive(asio::buffer(in.buf.data(), in.buf.size()), 0, ec);
            if (ec) return;
            const auto ts = std::chrono::system_clock::now();
#else
            iovec iov{in.buf.data(), in.buf.size()};
            alignas(cmsghdr) char control[CMSG_SPACE(sizeof(timespec)) * 2]{};
            msghdr msg{};
            msg.msg_iov        = &iov;
            msg.msg_iovlen     = 1;
            msg.msg_control    = control;
            msg.msg_controllen = sizeof(control);
            const ssize_t n = ::recvmsg(in.sock->native_handle(), &msg, MSG_DONTWAIT);
            if (n < 0) return;
            auto ts = std::chrono::system_clock::now();
            for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm))
                if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_TIMESTAMPNS) {
                    timespec t{};
                    std::memcpy(&t, CMSG_DATA(cm), sizeof(t));   // kernel receive time (CLOCK_REALTIME)
                    ts = std::chrono::system_clock::time_point(std::chrono::duration_cast<std::chrono::system_clock::duration>(
                        std::chrono::seconds(t.tv_sec) + std::chrono::nanoseconds(t.tv_nsec)));
                }
#endif
            const std::string raw(in.buf.data(), static_cast<std::size_t>(n));
            for (const std::size_t di : in.decoders) received(decoders[di], raw, ts);
        }
    }

    // Parses the datagram as every message type of the stream's file; publishes the ones that fit.
    void received(Stream& d, const std::string& raw, std::chrono::system_clock::time_point ts)
    {
        bool any = false;
        for (auto& t : d.types) {
            auto m = d.schema->make(t.desc);
            if (!m || !m->ParseFromString(raw) || !clean(*m)) continue;
            any = true;
            publish(d, t, *m, raw, ts);
        }
        if (!any) {
            ++d.unmatched;
            std::lock_guard lock(rt.mutex_);
            rt.snapshot_.blocks[d.id] = {std::format("{} packet(s) of {} bytes fit no message of the file", d.unmatched, raw.size()), true};
        }
    }

    // ── send (flows) ──

    std::string send(Stream& e, const std::string& message, const std::vector<std::pair<std::string, double>>& fields)
    {
        const auto* desc = e.schema->find_message(message);
        const auto  it   = std::ranges::find_if(e.types, [&](const Type& t) { return t.desc == desc; });
        if (!desc || it == e.types.end())
            return std::format("no message '{}' in {}", message, e.schema->path().filename().string());
        auto m = e.schema->make(desc);
        for (const auto& [path, v] : fields)
            if (auto err = proto_value::set_path(*m, path, v); !err.empty()) {
                stat_error(it->stat, err);
                return err;
            }
        std::string raw;
        m->SerializeToString(&raw);
        std::string result;
        for (const std::size_t oi : e.outs) {
            boost::system::error_code ec;
            outs[oi].sock->send_to(asio::buffer(raw), outs[oi].ep, 0, ec);
            if (ec) {
                result = std::format("send to {}:{}: {}", outs[oi].ep.address().to_string(), outs[oi].ep.port(), ec.message());
                stat_error(it->stat, result);
            }
        }
        if (e.outs.empty()) result = "the encode block '" + e.name + "' is not connected to a UDP Out block";
        publish(e, *it, *m, raw, std::chrono::system_clock::now());
        return result;
    }

    void close()
    {
        alive = false;
        boost::system::error_code ec;
        for (auto& i : ins) if (i.sock) i.sock->close(ec);
        for (auto& o : outs) if (o.sock) o.sock->close(ec);
    }
};

// ─── EthRuntime ─────────────────────────────────────────────────────────────

EthRuntime::EthRuntime(asio::io_context& io) : io_(io), stats_timer_(io) {}

EthRuntime::~EthRuntime()
{
    // The io thread is stopped by now (run_gui), so the graph can be dropped here.
    if (graph_) graph_->close();
}

bool EthRuntime::running() const
{
    std::lock_guard lock(mutex_);
    return running_;
}

EthRuntime::Snapshot EthRuntime::snapshot() const
{
    std::lock_guard lock(mutex_);
    return snapshot_;
}

std::string EthRuntime::send(const std::string& stream, const std::string& message,
                             const std::vector<std::pair<std::string, double>>& fields)
{
    if (!graph_) return "the ETH pipeline is not running (Start in the menu bar)";
    for (auto& e : graph_->encoders)
        if (e.name == stream) return graph_->send(e, message, fields);
    return "no encode block '" + stream + "' in the running ETH pipeline";
}

std::vector<std::string> EthRuntime::configure(const PipelineSpec& spec)
{
    applied_ = spec;
    std::vector<std::string> problems;
    auto     g = std::make_shared<Graph>(*this);
    Snapshot snap;

    const auto label = [](const PipelineNodeSpec& n) { return n.name.empty() ? n.type : n.name; };
    const auto block_error = [&](const PipelineNodeSpec& n, const std::string& e) {
        problems.push_back(std::format("{}: {}", label(n), e));
        snap.blocks[n.id] = {e, true};
    };

    // streams: decode / encode blocks, one stats entry per message type of their file
    std::map<int, std::size_t> dec_idx, enc_idx;
    std::set<std::string>      names;
    for (const auto& n : spec.nodes) {
        if (n.type != "proto_decode" && n.type != "proto_encode") continue;
        const bool tx = n.type == "proto_encode";
        if (n.name.empty()) { block_error(n, "needs a name"); continue; }
        if (!names.insert(n.name).second) { block_error(n, "name '" + n.name + "' is used twice"); continue; }
        Graph::Stream s;
        s.id     = n.id;
        s.name   = n.name;
        s.schema = n.proto.empty() ? nullptr : ProtoSchema::load(expand_path(n.proto));
        if (!s.schema) { block_error(n, "no .proto file"); continue; }
        if (!s.schema->ok()) { block_error(n, s.schema->errors().front()); continue; }
        for (const auto& full : s.schema->message_names()) {
            Graph::Type t;
            t.desc = s.schema->find_message(full);
            if (!t.desc) continue;
            t.stat = snap.streams.size();
            snap.streams.push_back({.node_id = n.id, .name = n.name, .tx = tx, .message = full});
            s.types.push_back(t);
        }
        if (s.types.empty()) { block_error(n, "the file has no message types"); continue; }
        snap.blocks[n.id] = {std::format("{} message type(s)", s.types.size()), false};
        auto& list = tx ? g->encoders : g->decoders;
        (tx ? enc_idx : dec_idx)[n.id] = list.size();
        list.push_back(std::move(s));
    }
    for (const auto& n : spec.nodes)
        if (n.type == "process") snap.blocks[n.id] = {"runs the enabled live flows", false};

    // sockets are created on the io thread (the old pipeline has to release its ports first); the lambda works on
    // its own copy of the spec, configure() may give up waiting
    auto done = std::make_shared<std::promise<std::vector<std::string>>>();
    auto fut  = done->get_future();
    asio::post(io_, [this, g, snap = std::move(snap), spec, dec_idx, done]() mutable {
        const auto targets = [&spec](int from) {
            std::vector<const PipelineNodeSpec*> out;
            for (const auto& l : spec.links)
                if (l.from_node == from)
                    for (const auto& n : spec.nodes)
                        if (n.id == l.to_node) out.push_back(&n);
            return out;
        };
        std::vector<std::string> errs;
        if (graph_) graph_->close();
        graph_.reset();
        std::map<int, std::size_t> out_idx;
        for (const auto& n : spec.nodes) {
            if (n.type != "udp_out") continue;
            try {
                udp::resolver res(io_);
                auto          eps = res.resolve(udp::v4(), n.host, std::to_string(n.port));
                Graph::UdpOut o;
                o.id   = n.id;
                o.ep   = *eps.begin();
                o.sock = std::make_unique<udp::socket>(io_, udp::v4());
                if (o.ep.address().to_v4().to_bytes()[3] == 255) o.sock->set_option(asio::socket_base::broadcast(true));
                snap.blocks[n.id] = {std::format("-> {}:{}", o.ep.address().to_string(), n.port), false};
                out_idx[n.id] = g->outs.size();
                g->outs.push_back(std::move(o));
            } catch (const std::exception& e) {
                errs.push_back(std::format("UDP out {}:{}: {}", n.host, n.port, e.what()));
                snap.blocks[n.id] = {e.what(), true};
            }
        }
        for (const auto& n : spec.nodes) {
            if (n.type != "udp_in") continue;
            try {
                Graph::UdpIn in;
                in.id   = n.id;
                in.sock = std::make_unique<udp::socket>(io_);
                const auto addr = asio::ip::make_address(n.host.empty() ? "0.0.0.0" : n.host);
                in.sock->open(addr.is_v6() ? udp::v6() : udp::v4());
                in.sock->set_option(asio::socket_base::reuse_address(true));
                in.sock->set_option(asio::socket_base::receive_buffer_size(1 << 21));
                in.sock->bind(udp::endpoint(addr, static_cast<unsigned short>(n.port)));
#ifndef _WIN32
                const int on = 1;
                ::setsockopt(in.sock->native_handle(), SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof(on));
#endif
                in.sock->non_blocking(true);
                for (const auto* t : targets(n.id))
                    if (t->type == "proto_decode" && dec_idx.contains(t->id)) in.decoders.push_back(dec_idx.at(t->id));
                snap.blocks[n.id] = {std::format("listening on {}:{}", addr.to_string(), n.port), false};
                g->ins.push_back(std::move(in));
            } catch (const std::exception& e) {
                errs.push_back(std::format("UDP in {}:{}: {}", n.host, n.port, e.what()));
                snap.blocks[n.id] = {e.what(), true};
            }
        }
        for (auto& e : g->encoders)
            for (const auto* t : targets(e.id))
                if (t->type == "udp_out" && out_idx.contains(t->id)) e.outs.push_back(out_idx[t->id]);

        const bool any = !spec.nodes.empty();
        {
            std::lock_guard lock(mutex_);
            snapshot_ = std::move(snap);
            running_  = any;
        }
        graph_ = any ? g : nullptr;
        if (any)
            for (std::size_t i = 0; i < g->ins.size(); ++i) g->arm(i);
        stats_timer_.cancel();
        if (any) tick();
        done->set_value(std::move(errs));
    });

    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        problems.push_back("the network thread does not respond");
        return problems;
    }
    for (auto& e : fut.get()) problems.push_back(std::move(e));
    return problems;
}

void EthRuntime::tick()
{
    stats_timer_.expires_after(std::chrono::milliseconds(500));
    stats_timer_.async_wait([this](const boost::system::error_code& ec) {
        if (ec || !graph_) return;
        const double now = steady_s();
        {
            std::lock_guard lock(mutex_);
            for (auto* list : {&graph_->decoders, &graph_->encoders})
                for (auto& s : *list)
                    for (auto& t : s.types) {
                        auto& st = snapshot_.streams[t.stat];
                        const double dt = now - t.last_rate_t;
                        if (dt > 0.0 && t.last_rate_t > 0.0) {
                            const double r = static_cast<double>(st.count - t.last_count) / dt;
                            st.rate = st.rate == 0.0 ? r : 0.5 * st.rate + 0.5 * r;
                        }
                        t.last_count  = st.count;
                        t.last_rate_t = now;
                        st.age        = t.last_rx < 0.0 ? -1.0 : now - t.last_rx;
                    }
        }
        tick();
    });
}

std::ostream& operator<<(std::ostream& os, const EthRuntime& r)
{
    return os << "EthRuntime(" << r.applied_.nodes.size() << " blocks" << (r.running() ? ", running" : "") << ")";
}
