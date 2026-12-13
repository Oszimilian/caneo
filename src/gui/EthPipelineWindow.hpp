#pragma once

#include "FileBrowser.hpp"
#include "ImNodesClipboard.hpp"
#include "ImNodesInsert.hpp"
#include "ImNodesUndo.hpp"
#include "ImNodesPan.hpp"
#include "config/Config.hpp"
#include "eth/EthRuntime.hpp"

#include <format>
#include <functional>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

class AppState;
struct ImNodesContext;
struct ImNodesEditorContext;

// ETH > Settings: block diagram of the Ethernet pipeline (config `eth.pipeline`, imnodes like Settings > Channels):
//   UDP In (port) -> Decode (proto) -> Live view / Flows -> Encode (proto) -> UDP Out (host + port)
// Changes are applied without a restart ("Apply" restarts the pipeline, EthRuntime::configure).
class EthPipelineWindow {
public:
    explicit EthPipelineWindow(AppState& state);
    ~EthPipelineWindow();

    // Full-screen page (ETH > Settings).
    void render_full();
    void render_contents();

    // "Edit" next to a proto file: opens it in the PROTO mode.
    void set_open_proto(std::function<void(const std::string&)> fn) { open_proto_ = std::move(fn); }

    friend std::ostream& operator<<(std::ostream& os, const EthPipelineWindow& w);

private:
    void render_node(PipelineNodeSpec& n);
    void render_block_menu();
    void add_node(const std::string& type, float x, float y);
    void remove_node(int id);
    PipelineNodeSpec* find(int id);
    std::string unique_name(const std::string& base) const;
    std::vector<std::string> linked_names(int node, bool inputs) const;   // names of the blocks linked to node

    AppState&             state_;
    ImNodesContext*       ctx_    = nullptr;
    ImNodesEditorContext* editor_ = nullptr;
    std::string           theme_;
    ImNodesZoom           zoom_;
    ImNodesInsert         ins_;   // drop a block onto a link
    ImNodesUndo<PipelineSpec> undo_;   // Ctrl+Z / Ctrl+Y
    ImNodesClipboard<PipelineNodeSpec, PipelineLinkSpec> clip_;   // Ctrl+C / Ctrl+V
    std::string           last_path_;
    bool                  synced_ = false;
    bool                  positions_dirty_ = true;
    int                   next_id_ = 1;
    bool                  open_add_popup_ = false;
    float                 add_x_ = 0.0f, add_y_ = 0.0f;
    std::string           link_error_;
    EthRuntime::Snapshot  snap_;            // state of the running pipeline, fetched once per frame
    bool                  snap_valid_ = false;   // the running pipeline is the one shown

    FileBrowser browser_;
    int         browse_node_ = 0;
    bool        open_browser_ = false;


    std::function<void(const std::string&)> open_proto_;
};

template <>
struct std::formatter<EthPipelineWindow> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const EthPipelineWindow& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
