#pragma once

#include "AppState.hpp"
#include "FileBrowser.hpp"
#include "ImNodesClipboard.hpp"
#include "ImNodesInsert.hpp"
#include "ImNodesUndo.hpp"
#include "ImNodesPan.hpp"
#include "Window.hpp"
#include "setup/CanDevices.hpp"
#include "pcan/PcanChannel.hpp"
#include "vector/VectorChannel.hpp"
#include "grpc/RemoteInterfaces.hpp"

#include <expected>
#include <future>
#include <map>
#include <optional>

#include <format>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

struct ImNodesContext;
struct ImNodesEditorContext;

// Settings > Channels: graphical channel setup (config `pipeline:`). Devices (hardware / virtual SocketCAN) -> baudrate ->
// decode (DBC) -> live view / log. Edits Config::pipeline; Config::interfaces is derived from it.
// Channel changes need a restart.
class PipelineWindow : public Window {
public:
    explicit PipelineWindow(AppState& state);
    ~PipelineWindow() override;

    const char* title() const override { return "Inputs"; }
    void render() override;
    void render_contents();   // toolbar + canvas, embedded in the Settings tab

    friend std::ostream& operator<<(std::ostream& os, const PipelineWindow& w);

private:
    void render_node(PipelineNodeSpec& n);
    void render_add_popup();
    void render_block_menu();
    void add_node(const std::string& type, float x, float y);
    PipelineNodeSpec new_node(const std::string& type);
    void remove_node(int id);
    void set_channels(PipelineNodeSpec& n, std::vector<std::string> channels);
    PipelineNodeSpec* find(int id);
    void              render_switch_node(PipelineNodeSpec& n);
    std::string       source_label(int id, int port);
    void refresh_devices();
    void render_pcan_node(PipelineNodeSpec& n);
    void render_vector_node(PipelineNodeSpec& n);
    void render_grpc_node(PipelineNodeSpec& n);
    void query_remote(const PipelineNodeSpec& n);
    void render_remote_timing();

    struct RemoteApply {   // "Apply on server" of edited remote bit timing
        std::vector<InterfaceConfig> changed;
        std::vector<std::string>     lines, errors;
    };
    std::future<RemoteApply> remote_apply_;

    // gRPC SocketCAN: ListInterfaces of the server, per block (worker thread, polled while rendering)
    using RemoteResult = std::expected<RemoteInterfaceList, std::string>;
    struct RemoteQuery {
        std::string                    address;   // the query was made for this address
        std::future<RemoteResult>      pending;
        std::optional<RemoteResult>    result;
    };
    std::map<int, RemoteQuery> remote_;

    AppState&             state_;
    ImNodesContext*       ctx_ = nullptr;
    ImNodesEditorContext* editor_ = nullptr;
    std::string           theme_;
    ImNodesZoom           zoom_;
    ImNodesInsert         ins_;   // drop a block onto a link
    ImNodesUndo<PipelineSpec> undo_;   // Ctrl+Z / Ctrl+Y
    ImNodesClipboard<PipelineNodeSpec, PipelineLinkSpec> clip_;   // Ctrl+C / Ctrl+V
    std::string           link_error_;   // rejected link (shown above the canvas)

    PipelineSpec last_;                 // to notice edits
    bool         synced_ = false;
    std::string  last_path_;
    bool         positions_dirty_ = true;
    int          next_id_ = 1;

    bool  open_add_popup_ = false;
    float add_x_ = 0.0f, add_y_ = 0.0f;

    std::vector<CanDevice> devices_;
    std::vector<pcan::ChannelInfo> pcan_channels_;   // refreshed with devices_ (Windows)
    std::string                    pcan_error_;      // PCANBasic.dll missing
    std::vector<vxl::ChannelInfo>  vector_channels_;   // likewise for the Vector XL driver
    std::string                    vector_error_;      // vxlapi64.dll missing / driver not opened
    double                 devices_time_ = -1.0;

    FileBrowser browser_;
    int         browse_node_ = 0;
    bool        open_browser_ = false;
};

template <>
struct std::formatter<PipelineWindow> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const PipelineWindow& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
