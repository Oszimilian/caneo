#include "EthPipelineWindow.hpp"

#include "AppState.hpp"
#include "eth/EthRuntime.hpp"
#include "eth/ProtoSchema.hpp"

#include <algorithm>
#include <filesystem>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <imnodes.h>

namespace {

constexpr int ATTR_STRIDE = 1024;
constexpr int OUT_FLAG    = 512;

int  attr_id(int node, bool out, int port) { return node * ATTR_STRIDE + (out ? OUT_FLAG : 0) + port; }
int  attr_node(int attr) { return attr / ATTR_STRIDE; }
bool attr_is_out(int attr) { return (attr % ATTR_STRIDE) >= OUT_FLAG; }
int  attr_port(int attr) { return attr % OUT_FLAG; }

struct TypeInfo { const char* type; const char* label; ImU32 color; };
constexpr TypeInfo TYPES[] = {
    { "udp_in",       "UDP In",            IM_COL32(180, 100,  30, 255) },
    { "proto_decode", "Decode (protobuf)", IM_COL32(120,  60, 150, 255) },
    { "live",         "Live view",         IM_COL32( 40, 130,  60, 255) },
    { "process",      "Flows",             IM_COL32( 40,  90, 160, 255) },
    { "proto_encode", "Encode (protobuf)", IM_COL32(150,  60, 120, 255) },
    { "udp_out",      "UDP Out",           IM_COL32( 30, 130, 140, 255) },
};

const TypeInfo& block_type_info(const std::string& t)
{
    for (const auto& i : TYPES)
        if (t == i.type) return i;
    return TYPES[0];
}

// Allowed links: what may feed which block.
bool link_ok(const std::string& from, const std::string& to)
{
    return (from == "udp_in" && to == "proto_decode") || (from == "proto_decode" && (to == "live" || to == "process")) ||
           (from == "process" && to == "proto_encode") || (from == "proto_encode" && to == "udp_out");
}

const ImVec4 COL_ERROR = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);
const ImVec4 COL_OK    = ImVec4(0.15f, 0.60f, 0.20f, 1.0f);

PipelineSpec logic_only(PipelineSpec s)
{
    for (auto& n : s.nodes) n.x = n.y = 0.0f;
    return s;
}

}   // namespace

EthPipelineWindow::EthPipelineWindow(AppState& state) : state_(state) {}

EthPipelineWindow::~EthPipelineWindow()
{
    if (ctx_) {
        ImNodes::SetCurrentContext(ctx_);
        if (editor_) ImNodes::EditorContextFree(editor_);
        ImNodes::DestroyContext(ctx_);
    }
}

std::ostream& operator<<(std::ostream& os, const EthPipelineWindow& w)
{
    const auto& p = w.state_.config().eth.pipeline;
    return os << "EthPipelineWindow(" << p.nodes.size() << " blocks, " << p.links.size() << " links)";
}

PipelineNodeSpec* EthPipelineWindow::find(int id)
{
    auto&      nodes = state_.config().eth.pipeline.nodes;
    const auto it    = std::ranges::find(nodes, id, &PipelineNodeSpec::id);
    return it == nodes.end() ? nullptr : &*it;
}

void EthPipelineWindow::remove_node(int id)
{
    auto& p = state_.config().eth.pipeline;
    std::erase_if(p.nodes, [id](const PipelineNodeSpec& n) { return n.id == id; });
    std::erase_if(p.links, [id](const PipelineLinkSpec& l) { return l.from_node == id || l.to_node == id; });
}

std::string EthPipelineWindow::unique_name(const std::string& base) const
{
    const auto& nodes = state_.config().eth.pipeline.nodes;
    for (int i = 1;; ++i) {
        const std::string name = std::format("{}{}", base, i);
        if (std::ranges::none_of(nodes, [&](const auto& n) { return n.name == name; })) return name;
    }
}

std::vector<std::string> EthPipelineWindow::linked_names(int node, bool inputs) const
{
    std::vector<std::string> out;
    const auto& p = state_.config().eth.pipeline;
    for (const auto& l : p.links) {
        const int other = inputs ? (l.to_node == node ? l.from_node : -1) : (l.from_node == node ? l.to_node : -1);
        if (other < 0) continue;
        const auto it = std::ranges::find(p.nodes, other, &PipelineNodeSpec::id);
        if (it != p.nodes.end()) out.push_back(it->name);
    }
    return out;
}

void EthPipelineWindow::add_node(const std::string& type, float x, float y)
{
    auto& p = state_.config().eth.pipeline;
    for (const auto& o : p.nodes) next_id_ = std::max(next_id_, o.id + 1);
    PipelineNodeSpec n;
    n.id   = next_id_++;
    n.type = type;
    n.x    = x;
    n.y    = y;
    if (type == "udp_in") {
        n.host = "0.0.0.0";
        n.port = 5000;
        for (const auto& o : p.nodes)
            if (o.type == "udp_in") n.port = std::max(n.port, o.port + 1);
    } else if (type == "udp_out") {
        n.host = "127.0.0.1";
        n.port = 6000;
    } else if (type == "proto_decode") {
        n.name = unique_name("in");
    } else if (type == "proto_encode") {
        n.name = unique_name("out");
    } else if (type == "process") {
        // no settings: stands for the live flows (enabled / disabled in the block)
    }
    // proto file of a new decode / encode block: the one used last
    if (type == "proto_decode" || type == "proto_encode")
        for (auto it = p.nodes.rbegin(); it != p.nodes.rend(); ++it)
            if (!it->proto.empty()) { n.proto = it->proto; break; }
    p.nodes.push_back(std::move(n));
    positions_dirty_ = true;   // place the new block at (x, y) in the next frame
}

void EthPipelineWindow::render_block_menu()
{
    const auto item = [&](const char* type) {
        if (ImGui::MenuItem(block_type_info(type).label)) add_node(type, add_x_, add_y_);
    };
    ImGui::TextDisabled("Inputs");
    item("udp_in");
    item("proto_decode");
    ImGui::Separator();
    ImGui::TextDisabled("Processing");
    item("process");
    item("live");
    ImGui::Separator();
    ImGui::TextDisabled("Outputs");
    item("proto_encode");
    item("udp_out");
}

void EthPipelineWindow::render_node(PipelineNodeSpec& n)
{
    const float em   = ImGui::GetFontSize();
    const auto& ti   = block_type_info(n.type);

    ImNodes::PushColorStyle(ImNodesCol_TitleBar, ti.color);
    ImNodes::PushColorStyle(ImNodesCol_TitleBarHovered, ti.color + IM_COL32(25, 25, 25, 0));
    ImNodes::PushColorStyle(ImNodesCol_TitleBarSelected, ti.color + IM_COL32(25, 25, 25, 0));
    ins_.begin_node(n.id);
    ImGui::PushID(n.id);

    ImNodes::BeginNodeTitleBar();
    ImGui::TextUnformatted(ti.label);
    ImNodes::EndNodeTitleBar();

    if (eth::in_ports(n) > 0) {
        ins_.begin_in(attr_id(n.id, false, 0));
        const char* in_label = n.type == "proto_decode" ? "bytes"
                             : n.type == "udp_out"      ? "bytes"
                             : n.type == "proto_encode" ? "message"
                             : n.type == "live"         ? "messages"
                                                        : "messages";
        ImGui::TextUnformatted(in_label);
        ins_.end_in();
    }

    if (n.type == "udp_in" || n.type == "udp_out") {
        ImGui::SetNextItemWidth(em * 9);
        ImGui::InputTextWithHint(n.type == "udp_in" ? "bind" : "host", n.type == "udp_in" ? "0.0.0.0" : "host / IP", &n.host,
                                 ImGuiInputTextFlags_CharsNoBlank);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(n.type == "udp_in" ? "Local address to listen on; 0.0.0.0 = all interfaces"
                                                 : "Destination host name or IP (x.x.x.255 = broadcast)");
        ImGui::SetNextItemWidth(em * 5);
        ImGui::InputInt("port", &n.port, 0);
        n.port = std::clamp(n.port, 1, 65535);
    } else if (n.type == "proto_decode" || n.type == "proto_encode") {
        ImGui::SetNextItemWidth(em * 9);
        ImGui::InputText("name", &n.name, ImGuiInputTextFlags_CharsNoBlank);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(n.type == "proto_decode" ? "Stream name: UDP In blocks of the flows and graphs show it as [name]"
                                                       : "Output name: UDP Out blocks of the flows send through it");
    }

    if (n.type == "proto_decode" || n.type == "proto_encode") {
        const std::string file = n.proto.empty() ? "(no .proto)" : std::filesystem::path(n.proto).filename().string();
        ImGui::TextUnformatted(file.c_str());
        if (ImGui::IsItemHovered() && !n.proto.empty()) ImGui::SetTooltip("%s", n.proto.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("...")) {
            browse_node_  = n.id;
            open_browser_ = true;
        }
        if (!n.proto.empty() && open_proto_) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Edit")) open_proto_(n.proto);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open the file in the PROTO mode");
        }
        const auto schema = state_.protos().get(n.proto);
        if (schema && !schema->ok()) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 16);
            ImGui::TextColored(COL_ERROR, "%s", schema->errors().front().c_str());
            ImGui::PopTextWrapPos();
        } else if (schema) {
            // the message type is chosen in the flows (UDP In / UDP Out); here only for information
            const auto names = schema->message_names();
            const std::size_t shown = std::min<std::size_t>(names.size(), 6);
            for (std::size_t i = 0; i < shown; ++i) ImGui::TextDisabled("  %s", names[i].c_str());
            if (names.size() > shown) ImGui::TextDisabled("  ... %zu more", names.size() - shown);
            if (names.empty()) ImGui::TextColored(COL_ERROR, "no message types");
        }
    } else if (n.type == "process") {
        // the live flows: switch them on / off here; UDP In / UDP Out blocks of the flows use the streams
        const auto flows = state_.flows().snapshot();
        if (flows.empty()) ImGui::TextDisabled("no flows yet - ETH > Live > Flows");
        for (const auto& f : flows) {
            bool on = f.spec.enabled;
            const bool uses_eth = std::ranges::any_of(f.spec.nodes, [](const FlowNodeSpec& b) {
                return b.type == "udp_in" || b.type == "udp_out";
            });
            ImGui::PushID(static_cast<int>(f.idx));
            if (ImGui::Checkbox(f.spec.name.c_str(), &on)) state_.flows().set_enabled(f.idx, on);
            ImGui::SameLine();
            if (!f.state->log.error().empty() || !f.loaded) ImGui::TextColored(COL_ERROR, "error");
            else if (f.running)                           ImGui::TextColored(COL_OK, uses_eth ? "running (UDP)" : "running");
            else                                          ImGui::TextDisabled(uses_eth ? "off (UDP)" : "off");
            if (ImGui::IsItemHovered() && !f.state->log.error().empty()) ImGui::SetTooltip("%s", f.state->log.error().c_str());
            ImGui::PopID();
        }
    } else if (n.type == "live") {
        ImGui::TextDisabled("ETH > Live: messages,");
        ImGui::TextDisabled("graphs, flows");
    }

    // state of the running block
    if (snap_valid_) {
        const auto& snap = snap_;
        if (auto it = snap.blocks.find(n.id); it != snap.blocks.end()) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 16);
            ImGui::TextColored(it->second.error ? COL_ERROR : COL_OK, "%s", it->second.text.c_str());
            ImGui::PopTextWrapPos();
        }
        for (const auto& s : snap.streams)
            if (s.node_id == n.id)
                ImGui::TextDisabled("%llu msg, %.1f/s%s", static_cast<unsigned long long>(s.count), s.rate,
                                    s.errors ? std::format(", {} errors", s.errors).c_str() : "");
    }

    if (eth::out_ports(n) > 0) {
        ins_.begin_out(attr_id(n.id, true, 0));
        const char* out_label = n.type == "udp_in" ? "bytes" : n.type == "proto_encode" ? "bytes" : n.type == "process" ? "messages" : "message";
        ImGui::Indent(em * 6);
        ImGui::TextUnformatted(out_label);
        ins_.end_out();
    }

    ImGui::PopID();
    ImNodes::EndNode();
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
}

void EthPipelineWindow::render_full()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                       ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin("ETH Settings##full", nullptr, flags)) render_contents();
    ImGui::End();
}

void EthPipelineWindow::render_contents()
{
    if (!ctx_) {
        ctx_ = ImNodes::CreateContext();
        ImNodes::SetCurrentContext(ctx_);
        editor_ = ImNodes::EditorContextCreate();
        imnodes_setup_navigation();
        theme_.clear();
    }
    ImNodes::SetCurrentContext(ctx_);
    ImNodes::EditorContextSet(editor_);
    if (theme_ != state_.config().gui.theme) {
        theme_ = state_.config().gui.theme;
        if (theme_ == "light") ImNodes::StyleColorsLight();
        else                   ImNodes::StyleColorsDark();
    }

    auto& p  = state_.config().eth.pipeline;
    auto* rt = state_.eth_runtime();
    if (last_path_ != state_.path()) {
        last_path_ = state_.path();
        synced_    = false;
    }
    if (!synced_) {
        next_id_ = 1;
        for (const auto& n : p.nodes) next_id_ = std::max(next_id_, n.id + 1);
        synced_          = true;
        positions_dirty_ = true;
    }

    snap_valid_ = rt && logic_only(rt->applied()) == logic_only(p);
    snap_       = rt ? rt->snapshot() : EthRuntime::Snapshot{};

    // toolbar
    if (ImGui::Button("+ Block")) ImGui::OpenPopup("##eth_add_toolbar");
    if (ImGui::BeginPopup("##eth_add_toolbar")) {
        add_x_ = (40.0f - ImNodes::EditorContextGetPanning().x) / zoom_.zoom + 30.0f * static_cast<float>(p.nodes.size() % 8);
        add_y_ = (40.0f - ImNodes::EditorContextGetPanning().y) / zoom_.zoom + 30.0f * static_cast<float>(p.nodes.size() % 8);
        render_block_menu();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (rt) {
        const bool running = rt->running();
        const bool changed = running && logic_only(rt->applied()) != logic_only(p);
        ImGui::BeginDisabled(!running);
        if (changed) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.55f, 0.10f, 1.0f));
        if (ImGui::Button("Apply")) state_.apply_eth();
        if (changed) ImGui::PopStyleColor();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(running ? "Restart the running ETH pipeline with these blocks (also done when leaving Settings)"
                                      : "The ETH pipeline starts with Start in the menu bar");
        ImGui::SameLine();
        if (changed)      ImGui::TextColored(ImVec4(0.8f, 0.5f, 0.0f, 1.0f), "not applied");
        else if (running) ImGui::TextColored(COL_OK, "running");
        else              ImGui::TextDisabled("stopped - Start in the menu bar");
        ImGui::SameLine();
    }
    ImGui::TextDisabled("Right-click: add block. UDP In -> Decode -> Live / Flows -> Encode -> UDP Out.");
    if (!link_error_.empty()) {
        ImGui::TextColored(COL_ERROR, "%s", link_error_.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) link_error_.clear();
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    zoom_.toolbar(ImVec2(avail.x * 0.5f, avail.y * 0.5f));
    ImGui::SameLine();
    ImGui::TextDisabled("wheel = zoom, right-drag = pan, Space = fit, Ctrl+Z = undo");
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 canvas = ImGui::GetContentRegionAvail();
    zoom_.begin();
    ins_.begin_frame();
    ImNodes::BeginNodeEditor();
    zoom_.inside();
    for (auto& n : p.nodes) {
        if (positions_dirty_) ImNodes::SetNodeGridSpacePos(n.id, zoom_.to_grid(n.x, n.y));
        render_node(n);
    }
    positions_dirty_ = false;
    for (std::size_t i = 0; i < p.links.size(); ++i) {
        const auto& l = p.links[i];
        const bool hl = ins_.highlighted(i);   // a block is dragged over this link
        if (hl) ImNodes::PushColorStyle(ImNodesCol_Link, ImNodesInsert::COLOR);
        ImNodes::Link(static_cast<int>(i), attr_id(l.from_node, true, l.from_port), attr_id(l.to_node, false, l.to_port));
        if (hl) ImNodes::PopColorStyle();
    }
    const bool hovered = ImNodes::IsEditorHovered();
    ImNodes::EndNodeEditor();
    zoom_.end();

    for (auto& n : p.nodes) {
        const ImVec2 pos = zoom_.from_grid(ImNodes::GetNodeGridSpacePos(n.id));
        n.x = pos.x;
        n.y = pos.y;
    }
    if (zoom_.navigate(hovered, origin)) {
        const ImVec2 pan = ImNodes::EditorContextGetPanning();
        const ImVec2 mp  = ImGui::GetMousePos();
        add_x_ = (mp.x - origin.x - pan.x) / zoom_.zoom;
        add_y_ = (mp.y - origin.y - pan.y) / zoom_.zoom;
        open_add_popup_ = true;
    }
    if (zoom_.want_fit(hovered)) {
        std::vector<int> ids;
        for (const auto& n : p.nodes) ids.push_back(n.id);
        zoom_.fit(ids, canvas);
    }
    if (zoom_.changed) positions_dirty_ = true;

    const auto can_insert = [&](int id, std::size_t li) {
        const auto* n = find(id);
        if (!n || eth::in_ports(*n) == 0 || eth::out_ports(*n) == 0 || ImNodesInsert::has_links(p.links, id)) return false;
        const auto* from = find(p.links[li].from_node);
        const auto* to   = find(p.links[li].to_node);
        return from && to && link_ok(from->type, n->type) && link_ok(n->type, to->type);
    };
    // snap: allowed, new, and not replacing the source of a one-source input (Decode / Encode / UDP Out)
    const auto snap_ok = [&](int out_attr, int in_attr) {
        const PipelineLinkSpec l{attr_node(out_attr), attr_port(out_attr), attr_node(in_attr), attr_port(in_attr)};
        const auto* from = find(l.from_node);
        const auto* to   = find(l.to_node);
        if (!from || !to || !link_ok(from->type, to->type) || std::ranges::contains(p.links, l)) return false;
        const bool single = to->type == "proto_decode" || to->type == "proto_encode" || to->type == "udp_out";
        return !single || std::ranges::none_of(p.links, [&](const auto& o) { return o.to_node == l.to_node; });
    };
    {   // drop a block onto a link / dock a pin to a matching pin (ImNodesInsert, the same in every editor)
        std::vector<ImNodesInsert::Link> il;
        for (const auto& l : p.links)
            il.push_back({l.from_node, attr_id(l.from_node, true, l.from_port), l.to_node, attr_id(l.to_node, false, l.to_port)});
        const ImNodesInsert::Snap snap{snap_ok};
        ins_.update(il, can_insert, &snap);
    }
    if (const auto done = ins_.take_insert()) ImNodesInsert::insert_into(p.links, done->second, done->first);

    // new link (drawn or snapped)
    const auto add_link = [&](const PipelineLinkSpec& l) {
        const auto* from = find(l.from_node);
        const auto* to   = find(l.to_node);
        if (from && to && link_ok(from->type, to->type)) {
            link_error_.clear();
            const bool single = to->type == "proto_decode" || to->type == "proto_encode" || to->type == "udp_out";
            if (single) std::erase_if(p.links, [&](const auto& o) { return o.to_node == l.to_node; });
            std::erase_if(p.links, [&](const auto& o) { return o == l; });
            p.links.push_back(l);
        } else if (from && to) {
            link_error_ = std::format("{} cannot feed {} (UDP In -> Decode -> Live / Flows -> Encode -> UDP Out)",
                                      block_type_info(from->type).label, block_type_info(to->type).label);
        }
    };
    if (const auto made = ins_.take_snap()) {
        const PipelineLinkSpec l{attr_node(made->first), attr_port(made->first), attr_node(made->second), attr_port(made->second)};
        if (snap_ok(made->first, made->second)) add_link(l);
    }
    int a = 0, b = 0;
    if (ImNodes::IsLinkCreated(&a, &b)) {
        if (!attr_is_out(a)) std::swap(a, b);
        if (attr_is_out(a) && !attr_is_out(b) && attr_node(a) != attr_node(b))
            add_link(PipelineLinkSpec{attr_node(a), attr_port(a), attr_node(b), attr_port(b)});
    }

    // Ctrl+C / Ctrl+V: copy the selected blocks (with the links between them), paste at the mouse
    clip_.select_pasted(p.nodes);
    if (clip_.want_copy()) clip_.copy_selected(p.nodes, p.links);
    if (clip_.want_paste()) {
        std::optional<ImVec2> at;
        if (hovered) {
            const ImVec2 pan = ImNodes::EditorContextGetPanning();
            const ImVec2 mp  = ImGui::GetMousePos();
            at = ImVec2((mp.x - origin.x - pan.x) / zoom_.zoom, (mp.y - origin.y - pan.y) / zoom_.zoom);
        }
        clip_.paste(p.nodes, p.links, next_id_, at,
            [&](PipelineNodeSpec& n, const PipelineNodeSpec&) {
                if (!n.name.empty())   // stream / output names are keys
                    n.name = decltype(clip_)::unique_name(n.name, [&](const std::string& c) {
                        return std::ranges::contains(p.nodes, c, &PipelineNodeSpec::name);
                    });
                if (n.type == "udp_in")   // a port can be bound once
                    for (const auto& o : p.nodes)
                        if (o.type == "udp_in" && o.host == n.host) n.port = std::max(n.port, o.port + 1);
            },
            [](const PipelineLinkSpec&) { return true; });
        positions_dirty_ = true;
    }

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && hovered &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) && !ImGui::GetIO().WantTextInput) {
        std::vector<int> links(static_cast<std::size_t>(ImNodes::NumSelectedLinks()));
        if (!links.empty()) {
            ImNodes::GetSelectedLinks(links.data());
            std::ranges::sort(links, std::greater<>{});
            for (int li : links)
                if (li >= 0 && li < static_cast<int>(p.links.size())) p.links.erase(p.links.begin() + li);
            ImNodes::ClearLinkSelection();
        }
        std::vector<int> nodes(static_cast<std::size_t>(ImNodes::NumSelectedNodes()));
        if (!nodes.empty()) {
            ImNodes::GetSelectedNodes(nodes.data());
            for (int id : nodes) remove_node(id);
            ImNodes::ClearNodeSelection();
        }
    }

    // Ctrl+Z / Ctrl+Y: one step per finished change
    if (undo_.update(p, ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) positions_dirty_ = true;

    if (open_add_popup_) {
        ImGui::OpenPopup("##eth_add_block");
        open_add_popup_ = false;
    }
    if (ImGui::BeginPopup("##eth_add_block")) {
        ImGui::TextDisabled("Add block");
        ImGui::Separator();
        render_block_menu();
        ImGui::EndPopup();
    }

    if (open_browser_) {
        open_browser_ = false;
        if (const auto* n = find(browse_node_))
            browser_.open("Select .proto", FileBrowser::Mode::Open, {".proto"},
                          n->proto.empty() ? std::filesystem::path{} : expand_path(n->proto));
    }
    if (const auto chosen = browser_.render())
        if (auto* n = find(browse_node_)) {
            n->proto = chosen->string();
        }

}
