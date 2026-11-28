#pragma once

#include "config/Config.hpp"
#include "frame/CanFrame.hpp"

#include <boost/asio.hpp>

#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

// Block types of the ETH pipeline (Config::eth.pipeline):
//   udp_in        -> 1 out   (bind address `host`, `port`)
//   proto_decode  1 in -> 1 out   (.proto file; the block name is the stream name). Every datagram is parsed as each
//                                 message type of the file; the types that parse cleanly (no unknown fields) are published.
//                                 The flows pick the type (UDP In block).
//   live          1 in (any number of links)  -> ETH live view (messages, graphs)
//   process       1 in (any number) -> 1 out   = the live flows: decoded inputs feed their UDP In blocks, their
//                                     UDP Out blocks send through the connected encode blocks (EthRuntime::send)
//   proto_encode  1 in -> 1 out   (.proto file; the block name is the output name; the UDP Out block of a flow picks the type)
//   udp_out       1 in            (destination `host`, `port`)
namespace eth {

int  in_ports(const PipelineNodeSpec& n);
int  out_ports(const PipelineNodeSpec& n);
bool is_eth_block(const std::string& type);

// Interface name of a decoded / encoded stream in frames, graphs, the SignalStore and flows: "eth/<block name>".
inline std::string iface(const std::string& stream) { return "eth/" + stream; }
inline bool        is_iface(const std::string& name) { return name.starts_with("eth/"); }

}   // namespace eth

// One message type of a decoded input or encoded output stream, for the ETH live view.
struct EthStreamStats {
    int                         node_id = 0;
    std::string                 name;        // block name (stream)
    bool                        tx = false;  // encoded output (process -> encode -> udp_out)
    std::string                 message;     // message type (full name)
    uint64_t                    count = 0;
    uint64_t                    errors = 0;  // packets that did not parse / messages that failed to send
    double                      rate = 0.0;  // messages per second (smoothed)
    double                      age = -1.0;  // seconds since the last message (-1 = none yet)
    double                      delta_ms = -1.0;   // time between the last two messages (-1 = fewer than two)
    std::size_t                 bytes = 0;   // size of the last message
    std::vector<DecodedSignal>  signals;     // flattened fields of the last message
    std::string                 text;        // last message as text (updated at most 10x per second)
    std::string                 error;       // last error
};

struct EthBlockStatus {
    std::string text;   // short state shown in the block ("listening on 0.0.0.0:5000", "12.3 msg/s")
    bool        error = false;
};

// Runs the ETH pipeline on the asio thread: UDP sockets, protobuf decode / encode.
// configure() may be called from any thread (proto files are parsed there); the sockets live on the io thread.
class EthRuntime {
public:
    using FrameFn = std::function<void(const CanFrame&)>;   // io thread: one frame per decoded / sent message

    explicit EthRuntime(boost::asio::io_context& io);
    ~EthRuntime();

    void set_frame_fn(FrameFn fn) { frame_fn_ = std::move(fn); }

    // Builds the pipeline and replaces the running one (an empty spec just stops). Returns build problems
    // (missing proto, unknown message, port in use, ...); blocks with problems are left out, the rest runs.
    std::vector<std::string> configure(const PipelineSpec& spec);
    void                     stop() { configure({}); }

    const PipelineSpec& applied() const { return applied_; }   // last configure() (calling thread)
    bool                running() const;

    // io thread (flows): builds a `message` (type of the encode block's .proto file) of the encode block `stream` from
    // field paths (proto_value::set_path; other fields keep their defaults), sends it to the UDP outputs of the block and
    // shows it in the live view. Returns an error text, empty on success.
    std::string send(const std::string& stream, const std::string& message,
                     const std::vector<std::pair<std::string, double>>& fields);

    struct Snapshot {
        std::vector<EthStreamStats>                           streams;
        std::map<int, EthBlockStatus>                         blocks;    // by node id
    };
    Snapshot snapshot() const;

    friend std::ostream& operator<<(std::ostream& os, const EthRuntime& r);

private:
    struct Graph;
    void tick();   // io thread: rates / ages

    boost::asio::io_context&  io_;
    FrameFn                   frame_fn_;
    std::shared_ptr<Graph>    graph_;          // io thread only
    PipelineSpec              applied_;
    boost::asio::steady_timer stats_timer_;

    mutable std::mutex mutex_;
    Snapshot           snapshot_;
    bool               running_ = false;
};

template <>
struct std::formatter<EthRuntime> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const EthRuntime& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
