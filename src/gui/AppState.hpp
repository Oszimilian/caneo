#pragma once

#include "config/Config.hpp"
#include "flow/FlowEngine.hpp"
#include "send/ModelCache.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class GraphWindow;
class EthRuntime;
class ProtoCache;

// GUI-side owner of the configuration (render thread only).
//
// Holds two configs: the one caneo was started with (sockets, decoders and
// trace windows are built from it) and the edited one shown in Settings.
// Actions and graphs are live objects; collect() merges their current state
// into the config for saving. Channel changes need a restart.
class AppState {
public:
    AppState(Config config, std::string path, ModelCache& models, FlowEngine& flows);

    Config&            config()        { return config_; }
    const Config&      running() const { return running_; }
    const std::string& path() const    { return path_; }

    ModelCache&    models()  { return models_; }
    FlowEngine&    flows()   { return flows_; }

    // Sends one frame (the Send window); may be called from the GUI thread.
    void set_send_fn(SendFn fn) { send_fn_ = std::move(fn); }
    void send(const std::string& iface, uint64_t id, const std::vector<uint8_t>& data) const {
        if (send_fn_) send_fn_(iface, id, data);
    }

    // Raw frame (Send window without DBC): fd = CAN FD frame, brs = bit rate switch, bit 31 of id = 29-bit ID.
    using RawSendFn = std::function<void(const std::string& iface, uint64_t id, const std::vector<uint8_t>& data, bool fd, bool brs)>;
    void set_raw_send_fn(RawSendFn fn) { raw_send_fn_ = std::move(fn); }
    void send_raw(const std::string& iface, uint64_t id, const std::vector<uint8_t>& data, bool fd, bool brs) const {
        if (raw_send_fn_) raw_send_fn_(iface, id, data, fd, brs);
    }

    void set_graph_window(GraphWindow* gw) { graph_window_ = gw; }
    GraphWindow* graph_window() const      { return graph_window_; }

    // Ethernet mode: graphs of the ETH live view, the running UDP / protobuf pipeline, parsed .proto files (render thread)
    void set_eth_graph_window(GraphWindow* gw) { eth_graph_window_ = gw; }
    GraphWindow* eth_graph_window() const      { return eth_graph_window_; }
    void set_eth_runtime(EthRuntime* rt)       { eth_runtime_ = rt; }
    EthRuntime*  eth_runtime() const           { return eth_runtime_; }
    ProtoCache&  protos();
    // Restarts the running ETH pipeline with config().eth.pipeline (no-op while stopped); problems go to the status line.
    void apply_eth();

    // True if interfaces/DBCs/baudrates/vcan differ from the running setup (needs a restart). Bit timing of remote
    // (gRPC) channels does not count: the server applies it at Start or via "Apply on server".
    bool channels_changed() const { return !config_.same_channels(running_, true); }
    // Remote channels (same name in the edited and the running setup) whose bit timing was edited.
    std::vector<InterfaceConfig> remote_timing_changes() const;
    // Takes the edited bit timing of these remote channels into the running setup (after the server applied it, or
    // right before Start, which sends the running setup).
    void adopt_remote_timing(const std::vector<InterfaceConfig>& changed);

    // The Debug view registers a function returning its current session (empty if
    // no log is loaded). save() and autosave store it in config().debug_history.
    void set_debug_snapshot(std::function<std::optional<DebugSession>()> fn) { debug_snapshot_ = std::move(fn); }

    // Stores the Debug view's current session in config().debug_history (newest first).
    void record_debug_session();

    // The XCP view registers a function returning its state (ELF, measured variables, plots) -> config().xcp on save.
    void set_xcp_snapshot(std::function<XcpConfig()> fn) { xcp_snapshot_ = std::move(fn); }

    // Scalar values for the running log (MCAP topic name). May be called from any thread; set once at start-up.
    void set_scalar_log(std::function<void(const std::string&, double)> fn) { scalar_log_ = std::move(fn); }
    void log_scalar(const std::string& topic, double value) const { if (scalar_log_) scalar_log_(topic, value); }

    // The flow editor hands over diagrams that were edited but not applied yet, so Save writes what the user sees.
    void set_flow_override(std::function<void(std::vector<FlowSpec>&)> fn) { flow_override_ = std::move(fn); }
    void set_unapplied_note(std::string note) const { unapplied_note_ = std::move(note); }

    // Edited config + current actions + current graphs.
    Config collect() const;

    // Save to path (and remember it). Returns false on error, see status().
    bool save(const std::string& path);
    bool save() { return save(path_); }

    // Loads a config file: graphs, actions and GUI settings are applied
    // immediately, channel settings only after a restart.
    bool load(const std::string& path);

    // Call every frame with the current time (s): saves to path() every
    // config().gui.autosave_s seconds if something changed since the last save.
    void autosave_tick(double now);
    double last_autosave() const { return last_autosave_time_; }

    void request_restart() { restart_requested_ = true; }
    bool restart_requested() const { return restart_requested_; }

    // Last result message for the status line.
    const std::string&              status() const       { return status_; }
    bool                            status_error() const { return status_error_; }
    const std::vector<std::string>& warnings() const     { return warnings_; }
    void set_status(std::string msg, bool error = false);

private:
    Config                  config_;
    Config                  running_;
    std::string             path_;
    ModelCache&             models_;
    FlowEngine&             flows_;
    SendFn                  send_fn_;
    RawSendFn               raw_send_fn_;
    GraphWindow*            graph_window_ = nullptr;
    GraphWindow*            eth_graph_window_ = nullptr;
    EthRuntime*             eth_runtime_ = nullptr;
    std::shared_ptr<ProtoCache> protos_;
    bool                    restart_requested_ = false;
    std::string             saved_yaml_;           // content of the last save/load
    std::function<std::optional<DebugSession>()> debug_snapshot_;
    std::function<void(std::vector<FlowSpec>&)>  flow_override_;
    std::function<XcpConfig()>                   xcp_snapshot_;
    std::function<void(const std::string&, double)> scalar_log_;
    mutable std::string                          unapplied_note_;
    double                  autosave_due_ = -1.0;
    double                  last_autosave_time_ = -1.0;

    std::string              status_;
    bool                     status_error_ = false;
    std::vector<std::string> warnings_;
};
