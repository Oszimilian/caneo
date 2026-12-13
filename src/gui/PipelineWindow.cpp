#include "PipelineWindow.hpp"

#include "config/Pipeline.hpp"
#include "setup/CanDevices.hpp"
#include "compat/platform.hpp"
#include "HelpWidgets.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <imnodes.h>
#include "ImNodesPan.hpp"

namespace {

constexpr int ATTR_STRIDE = 1024;
constexpr int OUT_FLAG    = 512;

int  attr_id(int node, bool out, int port) { return node * ATTR_STRIDE + (out ? OUT_FLAG : 0) + port; }
int  attr_node(int attr) { return attr / ATTR_STRIDE; }
bool attr_is_out(int attr) { return (attr % ATTR_STRIDE) >= OUT_FLAG; }
int  attr_port(int attr) { return attr % OUT_FLAG; }

struct TypeInfo { const char* type; const char* label; ImU32 color; };
constexpr TypeInfo TYPES[] = {
    { "hw_socketcan",      "Hardware SocketCAN", IM_COL32(180, 100,  30, 255) },
    { "virtual_socketcan", "Virtual SocketCAN",  IM_COL32(150, 120,  30, 255) },
    { "grpc_socketcan",    "gRPC SocketCAN",     IM_COL32( 30, 130, 140, 255) },
    { "pcan",              "PCAN (PEAK)",        IM_COL32(180,  60,  40, 255) },
    { "vector",            "Vector (XL)",        IM_COL32(170,  40,  60, 255) },
    { "baudrate",          "Baudrate",           IM_COL32( 40,  90, 160, 255) },
    { "decode",            "Decode (DBC)",       IM_COL32(120,  60, 150, 255) },
    { "xcp",               "XCP master",         IM_COL32(170,  50,  70, 255) },
    { "switch",            "Switch",             IM_COL32( 60, 110, 120, 255) },
    { "live",              "Live view",          IM_COL32( 40, 130,  60, 255) },
    { "log",               "Log",                IM_COL32( 90,  90,  95, 255) },
};

const TypeInfo& block_type_info(const std::string& t)
{
    for (const auto& i : TYPES)
        if (t == i.type) return i;
    return TYPES[0];
}

constexpr std::array<std::pair<const char*, uint32_t>, 5> BAUDRATES = {{
    {"125 kbit/s", 125'000}, {"250 kbit/s", 250'000}, {"500 kbit/s", 500'000},
    {"800 kbit/s", 800'000}, {"1 Mbit/s", 1'000'000},
}};

constexpr std::array<std::pair<const char*, uint32_t>, 5> DATA_BAUDRATES = {{
    {"1 Mbit/s", 1'000'000}, {"2 Mbit/s", 2'000'000}, {"4 Mbit/s", 4'000'000},
    {"5 Mbit/s", 5'000'000}, {"8 Mbit/s", 8'000'000},
}};

// "0x7F0" / "2032" -> id; false if not a number
bool parse_id(const std::string& s, uint32_t& out)
{
    try {
        std::size_t pos = 0;
        const unsigned long v = std::stoul(s, &pos, 0);
        if (pos != s.size() || v > 0x9FFFFFFFul) return false;
        out = static_cast<uint32_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

const ImVec4 COL_ERROR = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);
const ImVec4 COL_OK    = ImVec4(0.15f, 0.60f, 0.20f, 1.0f);

}   // namespace

PipelineWindow::PipelineWindow(AppState& state)
    : state_(state)
{
    visible = false;
}

PipelineWindow::~PipelineWindow()
{
    if (ctx_) {
        ImNodes::SetCurrentContext(ctx_);
        if (editor_) ImNodes::EditorContextFree(editor_);
        ImNodes::DestroyContext(ctx_);
    }
}

std::ostream& operator<<(std::ostream& os, const PipelineWindow& w)
{
    return os << "PipelineWindow(" << w.state_.config().pipeline.nodes.size() << " blocks, "
              << w.state_.config().pipeline.links.size() << " links)";
}

void PipelineWindow::refresh_devices()
{
    if (devices_time_ >= 0.0 && ImGui::GetTime() - devices_time_ < 2.0) return;
    devices_time_ = ImGui::GetTime();
    devices_      = detect_can_devices();
    if constexpr (!platform::has_socketcan) {
        pcan_error_.clear();
        pcan::available(&pcan_error_);
        pcan_channels_ = pcan::list_channels();
        vector_error_.clear();
        vxl::available(&vector_error_);
        vector_channels_ = vxl::list_channels();
    }
}

PipelineNodeSpec* PipelineWindow::find(int id)
{
    auto& nodes = state_.config().pipeline.nodes;
    const auto it = std::ranges::find(nodes, id, &PipelineNodeSpec::id);
    return it == nodes.end() ? nullptr : &*it;
}

void PipelineWindow::remove_node(int id)
{
    auto& p = state_.config().pipeline;
    std::erase_if(p.nodes, [id](const PipelineNodeSpec& n) { return n.id == id; });
    std::erase_if(p.links, [id](const PipelineLinkSpec& l) { return l.from_node == id || l.to_node == id; });
}

// Edited bit timing of remote (gRPC) channels: no restart, the server applies it - at Start, or now with
// "Apply on server" (ConfigureInterface on a worker thread; the open subscriptions keep running).
void PipelineWindow::render_remote_timing()
{
    if (remote_apply_.valid() && remote_apply_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto [changed, lines, errors] = remote_apply_.get();
        std::erase_if(changed, [&](const InterfaceConfig& c) {   // failed ones stay "changed"
            return std::ranges::any_of(errors, [&](const std::string& e) { return e.starts_with(c.name + " "); });
        });
        state_.adopt_remote_timing(changed);
        std::string msg;
        for (const auto& l : lines) msg += (msg.empty() ? "Remote: " : "; ") + l;
        for (const auto& e : errors) msg += (msg.empty() ? "" : "\n") + e;
        state_.set_status(msg.empty() ? "Remote: nothing to configure" : msg, !errors.empty());
    }
    const auto changes = state_.remote_timing_changes();
    if (changes.empty()) return;
    std::string names;
    for (const auto& c : changes) names += (names.empty() ? "" : ", ") + c.name;
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.5f, 0.0f, 1.0f));
    ImGui::Text("Bit timing of remote channel(s) %s changed - Start applies it on the server, or:", names.c_str());
    ImGui::PopStyleColor();
    ImGui::SameLine();
    const bool busy = remote_apply_.valid();
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(busy ? "Applying...##remote_apply" : "Apply on server##remote_apply")) {
        remote_apply_ = std::async(std::launch::async, [changes] {
            RemoteApply r;
            r.changed = changes;
            r.lines   = configure_remote_channels(changes, r.errors);
            return r;
        });
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Sends the bit timing to the caneo gRPC server now (ConfigureInterface); the server takes the\n"
                          "channel down and up with the new setting, open channels keep running");
}

// Replaces the channel (= output port) list; links of removed ports go away, the others keep their port.
void PipelineWindow::set_channels(PipelineNodeSpec& n, std::vector<std::string> channels)
{
    auto& links = state_.config().pipeline.links;
    const int count = static_cast<int>(channels.size());
    std::erase_if(links, [&](const PipelineLinkSpec& l) { return l.from_node == n.id && l.from_port >= count; });
    n.channels = std::move(channels);
}

void PipelineWindow::add_node(const std::string& type, float x, float y)
{
    auto& p = state_.config().pipeline;
    for (const auto& o : p.nodes) next_id_ = std::max(next_id_, o.id + 1);
    PipelineNodeSpec n = new_node(type);
    n.id = next_id_++;
    n.x = x;
    n.y = y;
    p.nodes.push_back(std::move(n));
    positions_dirty_ = true;   // place the new block at (x, y) in the next frame
}

// A new block of `type` with its defaults (free channels / device, sample points ...); no id, no position.
PipelineNodeSpec PipelineWindow::new_node(const std::string& type)
{
    auto& p = state_.config().pipeline;
    PipelineNodeSpec n;
    n.type = type;

    auto used = [&](const std::string& name) {
        return std::ranges::any_of(p.nodes, [&](const auto& o) { return std::ranges::contains(o.channels, name); });
    };
    if (type == "virtual_socketcan") {
        for (int i = 0;; ++i)
            if (const std::string name = std::format("vcan{}", i); !used(name)) { n.channels = {name}; break; }
    } else if (type == "hw_socketcan") {
        refresh_devices();
        for (const auto& d : devices_) {
            const bool taken = std::ranges::any_of(p.nodes, [&](const auto& o) { return o.device == d.id; });
            if (taken) continue;
            n.device   = d.id;
            n.channels = d.channels;
            break;
        }
        if (n.channels.empty())
            for (int i = 0;; ++i)
                if (const std::string name = std::format("can{}", i); !used(name)) { n.channels = {name}; break; }
    } else if (type == "pcan") {
        refresh_devices();
        for (const auto& c : pcan_channels_)   // all channels no other block has
            if (!used(c.name)) n.channels.push_back(c.name);
    } else if (type == "vector") {
        refresh_devices();
        for (const auto& c : vector_channels_)   // all hardware channels no other block has (virtual ones: tick them)
            if (!used(c.name) && !c.name.starts_with("vector_virtual")) n.channels.push_back(c.name);
    } else if (type == "grpc_socketcan") {
        // address: default of PipelineNodeSpec; the channels come from the server (query_remote, all selected)
    } else if (type == "baudrate") {
        n.sample_point      = 0.85;   // like the ECUs in use (AM263P4 M_CAN: 85 % / 80 %)
        n.data_sample_point = 0.80;
    } else if (type == "log") {
        n.format = "mcap";
    } else if (type == "switch") {
        n.switch_inputs  = 2;   // typical: two adapters -> one Baudrate block (outputs: 2 for two DBCs)
        n.switch_outputs = 1;
    } else if (type == "xcp") {
        const int count = static_cast<int>(std::ranges::count(p.nodes, std::string("xcp"), &PipelineNodeSpec::type));
        n.name = count == 0 ? "ECU" : std::format("ECU {}", count + 1);
    }
    return n;
}

// Blocks grouped by role: inputs (devices), processing, outputs.
void PipelineWindow::render_block_menu()
{
    const auto item = [&](const char* type) {
        const auto& ti = block_type_info(type);
        if (ImGui::MenuItem(ti.label)) add_node(type, add_x_, add_y_);
    };
    ImGui::TextDisabled("Inputs");
    if constexpr (platform::has_socketcan) {
        item("hw_socketcan");
        item("virtual_socketcan");
    } else {
        item("pcan");
        item("vector");
    }
    if (state_.config().grpc.enabled)
        item("grpc_socketcan");
    else
        ImGui::TextDisabled("gRPC SocketCAN: enable in General > Remote (gRPC)");
    ImGui::Separator();
    ImGui::TextDisabled("Processing");
    item("baudrate");
    item("decode");
    item("xcp");
    item("switch");
    ImGui::Separator();
    ImGui::TextDisabled("Outputs");
    item("live");
    if (ImGui::MenuItem("Log (MCAP)")) add_node("log", add_x_, add_y_);
    if (ImGui::MenuItem("Log (BLF)")) {
        add_node("log", add_x_, add_y_);
        state_.config().pipeline.nodes.back().format = "blf";
    }
}

void PipelineWindow::render_add_popup()
{
    if (open_add_popup_) {
        ImGui::OpenPopup("##add_pipeline_block");
        open_add_popup_ = false;
    }
    if (!ImGui::BeginPopup("##add_pipeline_block")) return;
    ImGui::TextDisabled("Add block");
    ImGui::Separator();
    render_block_menu();
    ImGui::EndPopup();
}

void PipelineWindow::query_remote(const PipelineNodeSpec& n)
{
    auto& q   = remote_[n.id];
    q.address = n.address;
    q.result.reset();
    q.pending = std::async(std::launch::async, [addr = n.address] { return list_remote_interfaces(addr); });
}

// PCAN-Basic: one checkbox per channel the driver sees; selected channels that are gone stay listed.
void PipelineWindow::render_pcan_node(PipelineNodeSpec& n)
{
    refresh_devices();
    if (!pcan_error_.empty()) {   // no driver: how to install it
        if (help::driver_guide(help::Driver::pcan, pcan_error_, 22.0f)) devices_time_ = -1.0;
        return;
    }
    if (pcan_channels_.empty()) ImGui::TextDisabled("no PCAN channel connected");

    std::vector<std::string> names;
    for (const auto& c : pcan_channels_) names.push_back(c.name);
    for (const auto& c : n.channels)
        if (!std::ranges::contains(names, c)) names.push_back(c);

    for (const auto& name : names) {
        const auto info = std::ranges::find(pcan_channels_, name, &pcan::ChannelInfo::name);
        bool on = std::ranges::contains(n.channels, name);
        if (ImGui::Checkbox(name.c_str(), &on)) {
            std::vector<std::string> ch;
            for (const auto& o : names)
                if (o == name ? on : std::ranges::contains(n.channels, o)) ch.push_back(o);
            set_channels(n, std::move(ch));
        }
        ImGui::SameLine();
        if (info == pcan_channels_.end())
            ImGui::TextColored(COL_ERROR, "not connected");
        else
            ImGui::TextDisabled("%s%s%s", info->device.c_str(), info->fd_capable ? ", FD" : "",
                                info->occupied ? ", in use" : "");
    }
}

// Vector XL: one checkbox per CAN channel the driver sees; selected channels that are gone stay listed.
void PipelineWindow::render_vector_node(PipelineNodeSpec& n)
{
    refresh_devices();
    if (!vector_error_.empty()) {   // no driver: how to install it
        if (help::driver_guide(help::Driver::vector, vector_error_, 22.0f)) devices_time_ = -1.0;
        return;
    }
    if (vector_channels_.empty()) ImGui::TextDisabled("no Vector channel connected");

    std::vector<std::string> names;
    for (const auto& c : vector_channels_) names.push_back(c.name);
    for (const auto& c : n.channels)
        if (!std::ranges::contains(names, c)) names.push_back(c);

    for (const auto& name : names) {
        const auto info = std::ranges::find(vector_channels_, name, &vxl::ChannelInfo::name);
        bool on = std::ranges::contains(n.channels, name);
        if (ImGui::Checkbox(name.c_str(), &on)) {
            std::vector<std::string> ch;
            for (const auto& o : names)
                if (o == name ? on : std::ranges::contains(n.channels, o)) ch.push_back(o);
            set_channels(n, std::move(ch));
        }
        ImGui::SameLine();
        if (info == vector_channels_.end()) {
            ImGui::TextColored(COL_ERROR, "not connected");
            continue;
        }
        ImGui::TextDisabled("%s%s%s", info->device.c_str(), info->fd_capable ? ", FD" : "", info->on_bus ? ", on bus" : "");
        if (ImGui::IsItemHovered() && !info->transceiver.empty())
            ImGui::SetTooltip("%s\nserial %u", info->transceiver.c_str(), info->serial);
    }
}

// gRPC SocketCAN: server address, local name prefix, channel selection from ListInterfaces.
void PipelineWindow::render_grpc_node(PipelineNodeSpec& n)
{
    const float em = ImGui::GetFontSize();
    if (!state_.config().grpc.enabled)
        ImGui::TextColored(COL_ERROR, "inactive: enable General > Remote (gRPC)");

    ImGui::SetNextItemWidth(em * 12);
    ImGui::InputTextWithHint("##addr", "host:port", &n.address, ImGuiInputTextFlags_CharsNoBlank);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("caneo gRPC server, started there with --grpc_server (default port 50051)");
    const bool addr_done = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();

    auto it = remote_.find(n.id);
    const bool busy = it != remote_.end() && it->second.pending.valid();
    ImGui::BeginDisabled(busy || n.address.empty());
    const bool clicked = ImGui::SmallButton("Query");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Ask the server for its channels");
    // first render of the block, button, or address edited (on Enter / leaving the field, not per keystroke)
    if (!busy && !n.address.empty() && (clicked || addr_done || it == remote_.end())) {
        query_remote(n);
        it = remote_.find(n.id);
    }

    ImGui::SetNextItemWidth(em * 6);
    ImGui::InputTextWithHint("prefix", "none", &n.prefix, ImGuiInputTextFlags_CharsNoBlank);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Local channel name = prefix + name on the server, e.g. \"pi_\" -> pi_can0.\n"
                          "Needed when a local channel has the same name.");

    if (it == remote_.end()) return;
    auto& q = it->second;
    if (q.pending.valid()) {
        if (q.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            q.result = q.pending.get();
            // a new block takes all channels of the server
            if (q.result->has_value() && n.channels.empty()) {
                std::vector<std::string> all;
                for (const auto& r : (*q.result)->interfaces) all.push_back(r.name);
                set_channels(n, std::move(all));
            }
        } else {
            ImGui::TextDisabled("querying %s ...", q.address.c_str());
        }
    }
    if (!q.result) return;
    if (!q.result->has_value()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 17);
        ImGui::TextColored(COL_ERROR, "%s", q.result->error().c_str());
        ImGui::PopTextWrapPos();
        return;
    }

    const auto& list = **q.result;
    ImGui::TextColored(COL_OK, "%s: %zu channel(s)", list.host.empty() ? q.address.c_str() : list.host.c_str(),
                       list.interfaces.size());
    // checkbox per server channel; the outputs follow the order of the server
    for (const auto& r : list.interfaces) {
        bool on = std::ranges::contains(n.channels, r.name);
        std::string info = r.state;
        if (r.bitrate) info += std::format(", {} k", r.bitrate / 1000);
        if (r.fd) info += r.data_bitrate ? std::format(", FD {} k", r.data_bitrate / 1000) : ", FD";
        if (ImGui::Checkbox(std::format("{}##rc_{}", r.name, r.name).c_str(), &on)) {
            std::vector<std::string> ch;
            for (const auto& o : list.interfaces)
                if (o.name == r.name ? on : std::ranges::contains(n.channels, o.name)) ch.push_back(o.name);
            for (const auto& c : n.channels)   // selected earlier but not on the server (any more)
                if (!std::ranges::contains(ch, c) && std::ranges::none_of(list.interfaces, [&](const auto& o) { return o.name == c; }))
                    ch.push_back(c);
            set_channels(n, std::move(ch));
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", info.c_str());
        if (!r.link.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s on the server:\n%s", r.name.c_str(), r.link.c_str());
    }
}

// What feeds input `port` of node `id`: the channel name of a device, else the block's label.
std::string PipelineWindow::source_label(int id, int port)
{
    const auto& p = state_.config().pipeline;
    const auto l = std::ranges::find_if(p.links, [&](const auto& o) { return o.to_node == id && o.to_port == port; });
    if (l == p.links.end()) return {};
    const auto* src = find(l->from_node);
    if (!src) return {};
    if (pipeline_is_device(*src) && l->from_port >= 0 && l->from_port < static_cast<int>(src->channels.size()))
        return (src->type == "grpc_socketcan" ? src->prefix : std::string{}) + src->channels[static_cast<std::size_t>(l->from_port)];
    if (src->type == "decode" && !src->dbc.empty())
        return std::filesystem::path(src->dbc).filename().string();
    return block_type_info(src->type).label;
}

// Switch: N inputs (radio = active one, label = what is connected), +/- for the port counts; the outputs are
// drawn with the other output ports in render_node.
void PipelineWindow::render_switch_node(PipelineNodeSpec& n)
{
    const float em = ImGui::GetFontSize();
    auto& links = state_.config().pipeline.links;
    for (int p = 0; p < n.switch_inputs; ++p) {
        ins_.begin_in(attr_id(n.id, false, p));
        ImGui::RadioButton(std::format("##si{}", p).c_str(), &n.switch_in, p);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Active input: only this source passes (the others are not opened)");
        ImGui::SameLine();
        const std::string src = source_label(n.id, p);
        const std::string text = std::format("in {}{}", p + 1, src.empty() ? "" : ": " + src);
        if (n.switch_in == p) ImGui::TextColored(COL_OK, "%s", text.c_str());
        else ImGui::TextDisabled("%s", text.c_str());
        ins_.end_in();
    }
    const auto counter = [&](const char* label, int& count, int& active, bool inputs) {
        ImGui::TextDisabled("%s", label);
        ImGui::SameLine(em * 4.5f);
        ImGui::PushID(label);
        if (ImGui::SmallButton("-") && count > 1) {
            --count;
            active = std::min(active, count - 1);
            std::erase_if(links, [&](const auto& l) {
                return inputs ? l.to_node == n.id && l.to_port >= count : l.from_node == n.id && l.from_port >= count;
            });
        }
        ImGui::SameLine();
        ImGui::Text("%d", count);
        ImGui::SameLine();
        if (ImGui::SmallButton("+") && count < 8) ++count;
        ImGui::PopID();
    };
    counter("inputs", n.switch_inputs, n.switch_in, true);
    counter("outputs", n.switch_outputs, n.switch_out, false);
}

void PipelineWindow::render_node(PipelineNodeSpec& n)
{
    const float em = ImGui::GetFontSize();
    const auto& ti = block_type_info(n.type);
    const bool is_hw = n.type == "hw_socketcan", is_virtual = n.type == "virtual_socketcan";

    ImNodes::PushColorStyle(ImNodesCol_TitleBar, ti.color);
    ImNodes::PushColorStyle(ImNodesCol_TitleBarHovered, ti.color + IM_COL32(25, 25, 25, 0));
    ImNodes::PushColorStyle(ImNodesCol_TitleBarSelected, ti.color + IM_COL32(25, 25, 25, 0));
    ins_.begin_node(n.id);
    ImGui::PushID(n.id);

    ImNodes::BeginNodeTitleBar();
    ImGui::TextUnformatted(n.type == "log" ? (n.format == "blf" ? "Log (BLF)" : "Log (MCAP)") : ti.label);
    ImNodes::EndNodeTitleBar();

    if (is_hw) {
        const auto cur = std::ranges::find(devices_, n.device, &CanDevice::id);
        const bool present = cur != devices_.end();
        std::string preview = "(choose by interface name)";
        if (!n.device.empty())
            preview = present ? cur->label : n.device + " (not connected)";
        ImGui::SetNextItemWidth(em * 17);
        if (ImGui::BeginCombo("##device", preview.c_str())) {
            if (ImGui::Selectable("(choose by interface name)", n.device.empty()))
                n.device.clear();
            if (devices_.empty())
                ImGui::TextDisabled("No CAN hardware found");
            for (const auto& d : devices_)
                if (ImGui::Selectable(d.label.c_str(), d.id == n.device)) {
                    n.device = d.id;
                    set_channels(n, d.channels);
                }
            ImGui::EndCombo();
        }
        if (!n.device.empty() && !present)
            ImGui::TextColored(COL_ERROR, "not connected");
        else if (present)
            ImGui::TextDisabled("%zu channel(s)", cur->channels.size());
        // follow a device whose interface names changed (re-plugged)
        if (present && cur->channels != n.channels && cur->channels.size() == n.channels.size())
            n.channels = cur->channels;
    }

    if (n.type == "grpc_socketcan") render_grpc_node(n);
    if (n.type == "pcan") render_pcan_node(n);
    if (n.type == "vector") render_vector_node(n);

    const bool editable = is_virtual || (is_hw && n.device.empty());
    if (editable) {
        std::vector<std::string> ch = n.channels;
        bool changed = false;
        if (ImGui::SmallButton("+ channel")) {
            ch.push_back(std::string(is_virtual ? "vcan" : "can") + std::to_string(ch.size()));
            changed = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(ch.empty());
        if (ImGui::SmallButton("- channel")) {
            ch.pop_back();
            changed = true;
        }
        ImGui::EndDisabled();
        if (changed) set_channels(n, std::move(ch));
    }

    if (n.type == "baudrate") {
        ins_.begin_in(attr_id(n.id, false, 0));
        ImGui::TextUnformatted("in");
        ins_.end_in();

        const char* preview = n.virtual_can ? "virtual" : "custom";
        if (!n.virtual_can)
            for (const auto& [label, rate] : BAUDRATES)
                if (rate == n.baudrate) preview = label;
        ImGui::SetNextItemWidth(em * 9);
        if (ImGui::BeginCombo("##baud", preview)) {
            if (ImGui::Selectable("virtual", n.virtual_can))
                n.virtual_can = true;
            for (const auto& [label, rate] : BAUDRATES)
                if (ImGui::Selectable(label, !n.virtual_can && n.baudrate == rate)) {
                    n.virtual_can = false;
                    n.baudrate    = rate;
                }
            if (ImGui::Selectable("custom", false)) {
                n.virtual_can = false;
                if (std::ranges::any_of(BAUDRATES, [&](const auto& b) { return b.second == n.baudrate; }))
                    n.baudrate = 100'000;   // a value that is not a preset shows the input field
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("virtual: no real bus, the interface is created as a vcan device");
        if (!n.virtual_can && std::string_view(preview) == "custom") {
            ImGui::SetNextItemWidth(em * 9);
            ImGui::InputScalar("bit/s", ImGuiDataType_U32, &n.baudrate);
        }
        ImGui::Checkbox("CAN FD", &n.fd);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("CAN FD: up to 64 bytes per frame, faster data phase (needs an FD capable adapter).\n"
                              "virtual: the vcan device gets MTU 72");
        if (n.fd && !n.virtual_can) {
            const char* dpreview = "custom";
            for (const auto& [label, rate] : DATA_BAUDRATES)
                if (rate == n.data_baudrate) dpreview = label;
            ImGui::SetNextItemWidth(em * 9);
            if (ImGui::BeginCombo("data##dbaud", dpreview)) {
                for (const auto& [label, rate] : DATA_BAUDRATES)
                    if (ImGui::Selectable(label, n.data_baudrate == rate)) n.data_baudrate = rate;
                if (ImGui::Selectable("custom", false) &&
                    std::ranges::any_of(DATA_BAUDRATES, [&](const auto& b) { return b.second == n.data_baudrate; }))
                    n.data_baudrate = 3'000'000;
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bit rate of the data phase (dbitrate)");
            if (std::string_view(dpreview) == "custom") {
                ImGui::SetNextItemWidth(em * 9);
                ImGui::InputScalar("data bit/s", ImGuiDataType_U32, &n.data_baudrate);
            }
        }
        if (!n.virtual_can) {
            // sample points in %, 0 = driver default (CiA: 87.5 % up to 500k, 80 % at 800k, 75 % above)
            const auto sp_field = [&](const char* label, double& v, const char* tip) {
                float pct = static_cast<float>(v * 100.0);
                ImGui::SetNextItemWidth(em * 5);
                if (ImGui::InputFloat(label, &pct, 0.0f, 0.0f, pct > 0 ? "%.1f %%" : "default"))
                    v = pct <= 0.0f ? 0.0 : std::clamp(static_cast<double>(pct), 50.0, 95.0) / 100.0;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            };
            sp_field("sample point", n.sample_point,
                     "Nominal sample point in % (0 = driver default).\nMust be close to the other nodes, e.g. 85 for an ECU with 85 %.");
            if (n.fd) {
                sp_field("data sample pt.", n.data_sample_point, "Sample point of the CAN FD data phase in % (0 = driver default)");
                ImGui::Checkbox("non-ISO CAN FD", &n.fd_non_iso);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Bosch CAN FD before ISO 11898-1:2015 (other CRC). Only if the other nodes need it;\n"
                                      "off = ISO CAN FD (normal).");
            }
        }
    } else if (n.type == "decode") {
        ins_.begin_in(attr_id(n.id, false, 0));
        ImGui::TextUnformatted("in");
        ins_.end_in();

        ImGui::SetNextItemWidth(em * 13);
        ImGui::InputTextWithHint("##dbc", "DBC file", &n.dbc);
        ImGui::SameLine();
        if (ImGui::SmallButton("...")) {
            browse_node_  = n.id;
            open_browser_ = true;
        }
        if (n.dbc.empty())
            ImGui::TextDisabled("no DBC: raw frames");
        else if (!std::filesystem::exists(expand_path(n.dbc)))
            ImGui::TextColored(COL_ERROR, "file not found");
        else
            ImGui::TextColored(COL_OK, "%s", expand_path(n.dbc).filename().string().c_str());
    } else if (n.type == "xcp") {
        ins_.begin_in(attr_id(n.id, false, 0));
        ImGui::TextUnformatted("channel");
        ins_.end_in();

        ImGui::SetNextItemWidth(em * 10);
        ImGui::InputTextWithHint("name", "ECU", &n.name);
        const auto id_field = [&](const char* label, uint32_t& id, const char* tip) {
            std::string text = std::format("0x{:X}", id);
            ImGui::SetNextItemWidth(em * 6);
            if (ImGui::InputText(label, &text, ImGuiInputTextFlags_CharsNoBlank)) {
                uint32_t v = 0;
                if (parse_id(text, v)) id = v;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n11-bit ID, values > 0x7FF (or bit 31 set) are 29-bit IDs", tip);
        };
        id_field("master -> ECU", n.xcp_tx_id, "CAN ID of the XCP commands (CRO), sent by caneo");
        id_field("ECU -> master", n.xcp_rx_id, "CAN ID of the responses and DAQ data (DTO), sent by the ECU");
        if (n.xcp_tx_id == n.xcp_rx_id) ImGui::TextColored(COL_ERROR, "both IDs are equal");
        ImGui::SetNextItemWidth(em * 6);
        ImGui::InputInt("timeout ms", &n.xcp_timeout_ms, 0);
        n.xcp_timeout_ms = std::clamp(n.xcp_timeout_ms, 5, 5000);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("XCP T1: how long to wait for a response");
        ImGui::SetNextItemWidth(em * 6);
        ImGui::InputInt("addr. ext.", &n.xcp_addr_ext, 0);
        n.xcp_addr_ext = std::clamp(n.xcp_addr_ext, 0, 255);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Address extension of all memory accesses (normally 0)");
        ImGui::Checkbox("pad frames", &n.xcp_pad);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Pad every frame to 8 bytes (CAN FD: at least 8, then the next valid length).\n"
                              "Only for ECUs that require it (MAX_DLC_REQUIRED). XCPlite rejects a padded CONNECT\n"
                              "while XCP_ENABLE_PROTOCOL_LAYER_ETH is defined - leave it off there.");
        ImGui::Checkbox("BRS (CAN FD)", &n.xcp_brs);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("CAN FD frames with bit rate switch: the data phase runs at the data bit rate.\n"
                              "Off: FD frames (up to 64 bytes) entirely at the nominal bit rate - for buses where the\n"
                              "fast data phase does not work. No effect on classic CAN channels.");
        const auto& targets = state_.config().xcp_targets;
        const auto it = std::ranges::find_if(targets, [&](const auto& t) {
            return n.name.empty() ? t.name.starts_with("XCP ") : t.name == n.name;
        });
        if (it != targets.end())
            ImGui::TextColored(COL_OK, "%s%s", it->interface.c_str(),
                               it->fd ? (it->brs ? ", CAN FD + BRS" : ", CAN FD, no BRS") : !it->grpc.empty() ? ", FD from the server" : ", classic CAN");
        else
            ImGui::TextDisabled("connect a channel (after Baudrate)");
    } else if (n.type == "switch") {
        render_switch_node(n);
    } else if (n.type == "live") {
        ins_.begin_in(attr_id(n.id, false, 0));
        ImGui::TextUnformatted("trace / graphs");
        ins_.end_in();
    } else if (n.type == "log") {
        ins_.begin_in(attr_id(n.id, false, 0));
        ImGui::TextUnformatted("frames");
        ins_.end_in();
        ImGui::SetNextItemWidth(em * 7);
        if (ImGui::BeginCombo("##fmt", n.format == "blf" ? "BLF" : "MCAP")) {
            if (ImGui::Selectable("MCAP", n.format != "blf")) n.format = "mcap";
            if (ImGui::Selectable("BLF", n.format == "blf")) n.format = "blf";
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("MCAP: decoded signals (needs a Decode block before)\nBLF: raw frames");
    }

    const int outs = pipeline_out_ports(n);
    for (int p = 0; p < outs; ++p) {
        ins_.begin_out(attr_id(n.id, true, p));
        if (n.type == "grpc_socketcan") {
            const auto& ch = n.channels[static_cast<std::size_t>(p)];
            ImGui::Text("%s%s", n.prefix.c_str(), ch.c_str());
            const auto q = remote_.find(n.id);
            if (q != remote_.end() && q->second.result && q->second.result->has_value() &&
                std::ranges::none_of((*q->second.result)->interfaces, [&](const auto& r) { return r.name == ch; })) {
                ImGui::SameLine();
                ImGui::TextColored(COL_ERROR, "not on server");
            }
            ins_.end_out();
            continue;
        }
        if (n.type == "pcan" || n.type == "vector") {
            ImGui::TextUnformatted(n.channels[static_cast<std::size_t>(p)].c_str());
            ins_.end_out();
            continue;
        }
        if (n.type == "switch") {
            ImGui::RadioButton(std::format("##so{}", p).c_str(), &n.switch_out, p);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Active output: the data goes only here");
            ImGui::SameLine();
            if (n.switch_out == p) ImGui::TextColored(COL_OK, "out %d", p + 1);
            else ImGui::TextDisabled("out %d", p + 1);
            ins_.end_out();
            continue;
        }
        if (!is_hw && !is_virtual) {   // baudrate / decode: one plain output
            ImGui::TextUnformatted("out");
            ins_.end_out();
            continue;
        }
        auto& name = n.channels[static_cast<std::size_t>(p)];
        if (editable) {
            ImGui::SetNextItemWidth(em * 7);
            ImGui::InputText("##ch", &name, ImGuiInputTextFlags_CharsNoBlank);
            ImGui::SameLine();
            ImGui::TextDisabled("ch %d", p);
        } else {
            ImGui::Text("ch %d: %s", p, name.c_str());
        }
        ins_.end_out();
    }

    ImGui::PopID();
    ImNodes::EndNode();
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
}

void PipelineWindow::render()
{
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 60, ImGui::GetFontSize() * 30), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(title(), &visible))
        render_contents();
    ImGui::End();
}

void PipelineWindow::render_contents()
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

    auto& cfg = state_.config();
    auto& p   = cfg.pipeline;
    refresh_devices();

    if (last_path_ != state_.path()) {   // another config was loaded
        last_path_ = state_.path();
        synced_    = false;
    }
    if (!synced_) {   // ids of a loaded graph
        next_id_ = 1;
        for (const auto& n : p.nodes) next_id_ = std::max(next_id_, n.id + 1);
        last_ = p;
        synced_ = true;
        positions_dirty_ = true;
    }

    // toolbar
    if (ImGui::Button("+ Block"))
        ImGui::OpenPopup("##add_toolbar");
    if (ImGui::BeginPopup("##add_toolbar")) {
        add_x_ = (40.0f - ImNodes::EditorContextGetPanning().x) / zoom_.zoom + 30.0f * static_cast<float>(p.nodes.size() % 8);
        add_y_ = (40.0f - ImNodes::EditorContextGetPanning().y) / zoom_.zoom + 30.0f * static_cast<float>(p.nodes.size() % 8);
        render_block_menu();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Right-click: add block. Drag from a port to another to connect, Del removes the selection.");

    if (state_.channels_changed()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.5f, 0.0f, 1.0f));
        ImGui::TextUnformatted("Changes need a restart.");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Save & Restart") && state_.save())
            state_.request_restart();
        ImGui::SameLine();
        if (ImGui::Button("Revert")) {
            p = state_.running().pipeline;
            cfg.interfaces = state_.running().interfaces;
            cfg.xcp_targets = state_.running().xcp_targets;
            cfg.logging.format = state_.running().logging.format;
            synced_ = false;
        }
    }
    render_remote_timing();

    if (!link_error_.empty()) {
        ImGui::TextColored(COL_ERROR, "%s", link_error_.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("x##linkerr")) link_error_.clear();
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

    for (auto& n : p.nodes) {   // before navigate(): it may change the zoom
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

    // link rules. Baudrate / Decode / XCP / Switch inputs take one source, Live / Log any number. Decoding is per
    // channel: Live / Log next to a Decode block would be a second, identical path - they belong behind it.
    const auto is_sink   = [](const std::string& t) { return t == "live" || t == "log"; };
    const auto is_decode = [](const std::string& t) { return t == "decode"; };
    const auto single_in = [](const std::string& t) { return t == "baudrate" || t == "decode" || t == "xcp" || t == "switch"; };
    const auto fed = [&](const PipelineLinkSpec& l, auto pred) {   // what this output already feeds
        return std::ranges::any_of(p.links, [&](const auto& o) {
            if (o.from_node != l.from_node || o.from_port != l.from_port || o == l) return false;
            const auto* t = find(o.to_node);
            return t && pred(t->type);
        });
    };
    const auto link_problem = [&](const PipelineLinkSpec& l) -> std::string {
        const auto* target = find(l.to_node);
        if (!target) return "unknown block";
        if (is_decode(target->type) && fed(l, is_decode))
            return "This output already goes through a Decode block - one DBC per channel (use a Switch to choose between DBCs)";
        if (is_sink(target->type) && fed(l, is_decode))
            return std::format("This output goes through a Decode block - connect {} after the Decode block",
                               block_type_info(target->type).label);
        return {};
    };
    const auto add_link = [&](const PipelineLinkSpec& l) {
        const auto* target = find(l.to_node);
        if (!target) return;
        if (single_in(target->type))
            std::erase_if(p.links, [&](const auto& o) { return o.to_node == l.to_node && o.to_port == l.to_port; });
        std::erase_if(p.links, [&](const auto& o) { return o == l; });
        if (is_decode(target->type)) {   // Live / Log that hung directly on this output move behind the new Decode block
            std::vector<PipelineLinkSpec> moved;
            std::erase_if(p.links, [&](const auto& o) {
                if (o.from_node != l.from_node || o.from_port != l.from_port) return false;
                const auto* t = find(o.to_node);
                if (!t || !is_sink(t->type)) return false;
                moved.push_back({target->id, 0, o.to_node, o.to_port});
                return true;
            });
            for (const auto& m : moved)
                if (!std::ranges::contains(p.links, m)) p.links.push_back(m);
        }
        p.links.push_back(l);
    };
    // snap: only links that are allowed, new, and do not replace the source of a one-source input
    const auto snap_ok = [&](int out_attr, int in_attr) {
        const PipelineLinkSpec l{attr_node(out_attr), attr_port(out_attr), attr_node(in_attr), attr_port(in_attr)};
        const auto* target = find(l.to_node);
        if (!target || std::ranges::contains(p.links, l) || !link_problem(l).empty()) return false;
        return !single_in(target->type) ||
               std::ranges::none_of(p.links, [&](const auto& o) { return o.to_node == l.to_node && o.to_port == l.to_port; });
    };

    // insert: only where the chain keeps its order (adapter -> Baudrate -> Decode -> Live / Log; a Switch fits
    // anywhere in front of Decode) and the new A -> block link is allowed
    const auto stage = [](const PipelineNodeSpec& n) {
        if (pipeline_is_device(n)) return 0;
        if (n.type == "baudrate") return 1;
        if (n.type == "decode") return 2;
        if (n.type == "switch") return -1;   // takes the stage of its neighbours
        return 3;                            // live, log, xcp
    };
    const auto can_insert = [&](int id, std::size_t li) {
        const auto* n = find(id);
        if (!n || pipeline_in_ports(*n) == 0 || pipeline_out_ports(*n) == 0 || pipeline_is_device(*n) ||
            ImNodesInsert::has_links(p.links, id) || li >= p.links.size())
            return false;
        const auto& l    = p.links[li];
        const auto* from = find(l.from_node);
        const auto* to   = find(l.to_node);
        if (!from || !to) return false;
        const int s = stage(*n);
        if (s >= 0 && ((stage(*from) >= 0 && stage(*from) > s) || (stage(*to) >= 0 && stage(*to) < s))) return false;
        if (n->type == "switch" && stage(*to) == 3) return false;   // a Switch belongs in front of Decode
        if (n->type == "decode" && to->type == "decode") return false;
        return link_problem(PipelineLinkSpec{l.from_node, l.from_port, id, 0}).empty();
    };
    {   // drop a block onto a link / dock a pin to a matching pin (ImNodesInsert, the same in every editor)
        std::vector<ImNodesInsert::Link> il;
        for (const auto& l : p.links)
            il.push_back({l.from_node, attr_id(l.from_node, true, l.from_port), l.to_node, attr_id(l.to_node, false, l.to_port)});
        const ImNodesInsert::Snap snap{snap_ok};
        ins_.update(il, can_insert, &snap);
    }
    if (const auto made = ins_.take_snap()) {   // released next to a matching pin
        const PipelineLinkSpec l{attr_node(made->first), attr_port(made->first), attr_node(made->second), attr_port(made->second)};
        if (snap_ok(made->first, made->second)) add_link(l);
    }
    if (const auto done = ins_.take_insert()) {   // released on a link
        const auto src = p.links[done->second];   // A -> B before the insert
        ImNodesInsert::insert_into(p.links, done->second, done->first);
        const auto* n = find(done->first);
        if (n && n->type == "decode")   // other Live / Log links of A move behind the Decode block too
            for (auto& o : p.links) {
                const auto* t = find(o.to_node);
                if (o.from_node == src.from_node && o.from_port == src.from_port && t && (t->type == "live" || t->type == "log")) {
                    o.from_node = n->id;
                    o.from_port = 0;
                }
            }
        std::vector<PipelineLinkSpec> unique;   // drop duplicates created by moving
        for (const auto& o : p.links)
            if (!std::ranges::contains(unique, o)) unique.push_back(o);
        p.links = std::move(unique);
    }

    // new link (drawn or snapped): output -> input
    int a = 0, b = 0;
    if (ImNodes::IsLinkCreated(&a, &b)) {
        if (!attr_is_out(a)) std::swap(a, b);
        if (attr_is_out(a) && !attr_is_out(b) && attr_node(a) != attr_node(b)) {
            const PipelineLinkSpec l{attr_node(a), attr_port(a), attr_node(b), attr_port(b)};
            link_error_ = link_problem(l);
            if (link_error_.empty()) add_link(l);
        }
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
            [&](PipelineNodeSpec& n, const PipelineNodeSpec& o) {
                if (o.type == "grpc_socketcan") {
                    n.channels.clear();   // same server, channels chosen again (a channel belongs to one block)
                } else if (pipeline_is_device(o)) {   // adapters / vcan: the next free ones, like a new block
                    PipelineNodeSpec fresh = new_node(o.type);
                    fresh.id = n.id;
                    fresh.x  = n.x;
                    fresh.y  = n.y;
                    n        = std::move(fresh);
                }
                if (n.type == "xcp")
                    n.name = decltype(clip_)::unique_name(n.name, [&](const std::string& c) {
                        return std::ranges::contains(p.nodes, c, &PipelineNodeSpec::name);
                    });
            },
            [&](const PipelineLinkSpec& l) {
                const auto* from = find(l.from_node);
                const auto* to   = find(l.to_node);
                return from && to && l.from_port < pipeline_out_ports(*from) && l.to_port < pipeline_in_ports(*to);
            });
        positions_dirty_ = true;
    }

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && hovered &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) &&
        !ImGui::GetIO().WantTextInput) {
        std::vector<int> links(static_cast<std::size_t>(ImNodes::NumSelectedLinks()));
        if (!links.empty()) {
            ImNodes::GetSelectedLinks(links.data());
            std::ranges::sort(links, std::greater<>{});
            for (int li : links)
                if (li >= 0 && li < static_cast<int>(p.links.size()))
                    p.links.erase(p.links.begin() + li);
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

    render_add_popup();

    if (open_browser_) {
        open_browser_ = false;
        if (const auto* n = find(browse_node_))
            browser_.open("Select DBC", FileBrowser::Mode::Open, {".dbc"}, n->dbc.empty() ? std::filesystem::path{} : expand_path(n->dbc));
    }
    if (const auto chosen = browser_.render())
        if (auto* n = find(browse_node_)) n->dbc = chosen->string();

    // the interface list follows the graph (positions are not part of it)
    auto strip = [](PipelineSpec s) { for (auto& n : s.nodes) n.x = n.y = 0.0f; return s; };
    if (strip(p) != strip(last_)) {
        derive_interfaces(cfg);
        last_ = p;
    } else {
        last_ = p;
    }
}
