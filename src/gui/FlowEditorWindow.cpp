#include "FlowEditorWindow.hpp"

#include "GraphWindow.hpp"
#include "flow/Flow.hpp"
#include "eth/EthRuntime.hpp"
#include "eth/ProtoSchema.hpp"
#include "eth/ProtoValue.hpp"

#include <algorithm>
#include <map>
#include <filesystem>
#include <format>
#include <cmath>
#include <optional>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <imnodes.h>
#include "ImNodesPan.hpp"
#include <set>
#include <string_view>

namespace {

constexpr int ATTR_STRIDE = 1024;
constexpr int OUT_FLAG    = 512;

int attr_id(int node, bool out, int port) { return node * ATTR_STRIDE + (out ? OUT_FLAG : 0) + port; }
int attr_node(int attr) { return attr / ATTR_STRIDE; }
bool attr_is_out(int attr) { return (attr % ATTR_STRIDE) >= OUT_FLAG; }
int attr_port(int attr) { return attr % OUT_FLAG; }

const ImVec4 COL_ERROR  = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);
const ImVec4 COL_ACTIVE = ImVec4(0.15f, 0.60f, 0.20f, 1.0f);

struct TypeInfo { const char* type; const char* label; ImU32 color; };
constexpr TypeInfo TYPES[] = {
    { "can_in",    "CAN In",    IM_COL32( 40,  90, 160, 255) },
    { "udp_in",    "UDP In",    IM_COL32(180, 100,  30, 255) },
    { "udp_out",   "UDP Out",   IM_COL32( 30, 130, 140, 255) },
    { "can_out",   "CAN Out",   IM_COL32(180, 100,  30, 255) },
    { "lua",       "Lua",       IM_COL32( 40, 130,  60, 255) },
    { "generator", "Generator", IM_COL32(120,  60, 150, 255) },
    { "scope",     "Scope",     IM_COL32( 90,  90,  95, 255) },
    { "const",     "Const",     IM_COL32(120,  60, 150, 255) },
    { "slider",    "Slider",    IM_COL32(120,  60, 150, 255) },
    { "button",    "Button",    IM_COL32(120,  60, 150, 255) },
    { "rs",        "RS Flip-Flop", IM_COL32( 30, 130, 140, 255) },
    { "switch",    "Switch",    IM_COL32( 30, 130, 140, 255) },
    { "add",       "Add",       IM_COL32(150, 120,  30, 255) },
    { "diff",      "Diff",      IM_COL32(150, 120,  30, 255) },
    { "lua_position", "Lua: Position (vx, vy, yaw rate)", IM_COL32( 40, 130,  60, 255) },
    { "mul",       "Multiply",  IM_COL32(150, 120,  30, 255) },
    { "sin",       "Sin",       IM_COL32(150, 120,  30, 255) },
    { "cos",       "Cos",       IM_COL32(150, 120,  30, 255) },
    { "gain",      "Gain",      IM_COL32(150, 120,  30, 255) },
    { "integrator", "1/s",      IM_COL32(150, 120,  30, 255) },
    { "compare",   "Compare",   IM_COL32(150, 120,  30, 255) },
    { "movavg",    "MovAvg",    IM_COL32( 30, 130, 140, 255) },
    { "fft",       "FFT",       IM_COL32( 30, 130, 140, 255) },
    { "csv",       "CSV Out",   IM_COL32( 90,  90,  95, 255) },
};

const TypeInfo& block_type_info(const std::string& type)
{
    for (const auto& t : TYPES)
        if (type == t.type) return t;
    return TYPES[0];
}

const char* const COMPARE_OPS[] = { "<", ">", ">=", "<=", "==" };
const char* const WAVES[] = { "sin", "pulse", "ramp", "sawtooth", "triangle", "noise", "const" };

FlowSpec logic_only(FlowSpec s)
{
    for (auto& n : s.nodes) {
        n.x = n.y = 0.0f;
        if (n.type == "slider") n.value = 0.0;   // moving a slider is not an edit that needs Apply
    }
    return s;
}

// The flows that run live on the CAN traffic (FlowEngine).
class LiveFlowBackend : public FlowBackend {
public:
    explicit LiveFlowBackend(AppState& state) : state_(state) {}

    std::vector<FlowInfo> snapshot() const override { return state_.flows().snapshot(); }
    void add(const FlowSpec& s) override { state_.flows().add(s); }
    void replace(std::size_t i, const FlowSpec& s) override { state_.flows().replace(i, s); }
    void remove(std::size_t i) override { state_.flows().remove(i); }
    void set_enabled(std::size_t i, bool on) override { state_.flows().set_enabled(i, on); }
    void trigger(std::size_t i, int node_id) override { state_.flows().trigger(i, node_id); }
    void set_control(std::size_t i, int node_id, double v) override { state_.flows().set_control(i, node_id, v); }

    std::vector<std::string> interfaces() const override
    {
        std::vector<std::string> out;
        for (const auto& i : state_.running().interfaces) out.push_back(i.name);
        // ETH streams (decoded inputs / encoded outputs) of the running pipeline: "eth/<block name>"
        for (const auto& n : eth_nodes())
            if ((n.type == "proto_decode" || n.type == "proto_encode") && !n.name.empty()) out.push_back(eth::iface(n.name));
        return out;
    }

    const std::vector<Msg>& messages(const std::string& iface) override
    {
        if (eth::is_iface(iface)) return eth_messages(iface);
        const auto model = state_.models().model_for(iface);
        auto&      c     = cache_[iface];
        if (c.model != model) {   // DBC (re)loaded
            c.model = model;
            c.msgs.clear();
            if (model)
                for (const auto& m : model->messages()) {
                    Msg msg{m.name, {}};
                    for (const auto& sg : m.signals) msg.signals.push_back(sg.name);
                    c.msgs.push_back(std::move(msg));
                }
        }
        return c.msgs;
    }

private:
    // Blocks of the running ETH pipeline (flows read what runs, not unapplied edits in ETH > Settings).
    const std::vector<PipelineNodeSpec>& eth_nodes() const
    {
        if (const auto* rt = state_.eth_runtime()) return rt->applied().nodes;
        return state_.config().eth.pipeline.nodes;
    }

    // One "message" = the block's message type; signals = the field paths (received fields if available,
    // else the paths of the type with repeated fields shown as [0]..[3]).
    const std::vector<Msg>& eth_messages(const std::string& iface)
    {
        auto& out = eth_cache_[iface];
        out.clear();
        const std::string name = iface.substr(4);
        const auto&       nodes = eth_nodes();
        const auto        node  = std::ranges::find(nodes, name, &PipelineNodeSpec::name);
        if (node == nodes.end()) return out;
        const auto schema = state_.protos().get(node->proto);
        if (!schema || !schema->ok()) return out;
        // every message type of the block's .proto file (the flow block picks one)
        const auto snap = state_.eth_runtime() ? state_.eth_runtime()->snapshot() : EthRuntime::Snapshot{};
        for (const auto& full : schema->message_names()) {
            const auto* desc = schema->find_message(full);
            if (!desc) continue;
            Msg m{desc->name(), {}};
            if (node->type == "proto_decode")   // inputs: the fields received with this type, if any
                for (const auto& st : snap.streams)
                    if (st.name == name && st.message == full)
                        for (const auto& sig : st.signals) m.signals.push_back(sig.name);
            if (m.signals.empty()) m.signals = proto_value::field_paths(desc);
            out.push_back(std::move(m));
        }
        return out;
    }

    struct Cache {
        std::shared_ptr<const SendModel> model;
        std::vector<Msg>                 msgs;
    };
    std::map<std::string, std::vector<Msg>> eth_cache_;
    AppState&                    state_;
    std::map<std::string, Cache> cache_;
};

}   // namespace

FlowEditorWindow::FlowEditorWindow(AppState& state)
    : state_(state), backend_(std::make_unique<LiveFlowBackend>(state)), title_("Flow Editor")
{
    visible = false;
    // Save writes the diagram as shown, also edits that were not applied yet
    state_.set_flow_override([this](std::vector<FlowSpec>& flows) {
        if (!has_edit_ || edit_idx_ < 0 || edit_idx_ >= static_cast<int>(flows.size())) return;
        auto& f = flows[static_cast<std::size_t>(edit_idx_)];
        if (logic_only(edit_) == logic_only(f)) {
            // only node positions (or a slider) changed: the running flow stays, but save the layout as shown
            for (auto& n : f.nodes)
                for (const auto& e : edit_.nodes)
                    if (e.id == n.id) { n.x = e.x; n.y = e.y; }
            return;
        }
        FlowSpec spec = edit_;
        spec.enabled  = f.enabled;
        // slider values are live, keep the running ones
        for (auto& n : spec.nodes)
            if (n.type == "slider")
                for (const auto& o : f.nodes)
                    if (o.id == n.id && o.type == "slider") n.value = o.value;
        f = std::move(spec);
        state_.set_unapplied_note(std::format("flow '{}' has unapplied changes (saved, but not running - press Apply)", f.name));
    });
}

FlowEditorWindow::FlowEditorWindow(AppState& state, std::unique_ptr<FlowBackend> backend, std::string title)
    : state_(state), backend_(std::move(backend)), title_(std::move(title))
{
}

FlowEditorWindow::~FlowEditorWindow()
{
    if (ctx_) {
        ImNodes::SetCurrentContext(ctx_);
        if (editor_) ImNodes::EditorContextFree(editor_);
        ImNodes::DestroyContext(ctx_);
    }
}

// ─── flow selection / apply ─────────────────────────────────────────────────

void FlowEditorWindow::select(std::size_t idx)
{
    const auto flows = backend_->snapshot();
    if (idx >= flows.size()) return;
    edit_            = flows[idx].spec;
    applied_         = edit_;
    edit_idx_        = static_cast<int>(idx);
    has_edit_        = true;
    positions_dirty_ = true;
    undo_.reset();
    next_id_         = 1;
    for (const auto& n : edit_.nodes) next_id_ = std::max(next_id_, n.id + 1);
}

void FlowEditorWindow::new_flow()
{
    edit_            = {};
    edit_.name       = std::format("flow {}", backend_->snapshot().size() + 1);
    applied_         = {};
    edit_idx_        = -1;
    has_edit_        = true;
    positions_dirty_ = true;
    undo_.reset();
    next_id_         = 1;
}

void FlowEditorWindow::create_flow(FlowSpec spec)
{
    edit_            = std::move(spec);
    applied_         = {};
    edit_idx_        = -1;
    has_edit_        = true;
    positions_dirty_ = true;
    undo_.reset();
    next_id_         = 1;
    for (const auto& n : edit_.nodes) next_id_ = std::max(next_id_, n.id + 1);
    apply();
}

void FlowEditorWindow::apply()
{
    if (edit_idx_ < 0) {
        edit_idx_ = static_cast<int>(backend_->snapshot().size());
        backend_->add(edit_);
    } else {
        backend_->replace(static_cast<std::size_t>(edit_idx_), edit_);
    }
    applied_ = edit_;
}

bool FlowEditorWindow::dirty(const FlowSpec& applied) const
{
    return edit_idx_ < 0 || logic_only(edit_) != logic_only(applied);
}

// ─── editing helpers ────────────────────────────────────────────────────────

int FlowEditorWindow::node_index(int id) const
{
    for (std::size_t i = 0; i < edit_.nodes.size(); ++i)
        if (edit_.nodes[i].id == id) return static_cast<int>(i);
    return -1;
}

void FlowEditorWindow::add_node(const std::string& type, float x, float y)
{
    FlowNodeSpec n;
    n.id   = next_id_++;
    n.type = type == "lua_position" ? "lua" : type;
    n.x    = x;
    n.y    = y;
    n.name = std::format("{} {}", type == "lua_position" ? "Position" : block_type_info(type).label, n.id);
    if (type == "can_in" || type == "can_out") {
        for (const auto& i : backend_->interfaces())
            if (!eth::is_iface(i)) { n.interface = i; break; }
        n.name = block_type_info(type).label;
    } else if (type == "udp_in" || type == "udp_out") {
        n.name = block_type_info(type).label;   // stream + message are chosen in the block
    } else if (type == "lua") {
        n.code = Flow::LUA_TEMPLATE;
    } else if (type == "lua_position") {
        n.code    = Flow::LUA_POSITION_TEMPLATE;
        n.inputs  = {"vx", "vy", "yaw_rate"};
        n.signals = {"X", "Y", "psi", "vX", "vY"};
    } else if (type == "scope") {
        n.name = std::format("scope{}", n.id);
    } else if (type == "rs") {
        n.op = "R";
    } else if (type == "slider") {
        n.name = "Slider";
    } else if (type == "csv") {
        n.signals = {"in1", "in2"};
        n.path    = "flow_out.csv";
    }
    edit_.nodes.push_back(std::move(n));
    positions_dirty_ = true;
}

void FlowEditorWindow::remove_node(int id)
{
    std::erase_if(edit_.nodes, [id](const FlowNodeSpec& n) { return n.id == id; });
    std::erase_if(edit_.links, [id](const FlowLinkSpec& l) { return l.from_node == id || l.to_node == id; });
}

// Replaces the signal (= port) list of a CAN block; links follow their signal.
void FlowEditorWindow::set_signals(FlowNodeSpec& node, std::vector<std::string> signals)
{
    const bool is_out = node.type == "can_in" || node.type == "udp_in";   // inputs have output ports
    auto new_port = [&](int old_port) -> int {
        if (old_port < 0 || old_port >= static_cast<int>(node.signals.size())) return -1;
        const auto it = std::ranges::find(signals, node.signals[static_cast<std::size_t>(old_port)]);
        return it == signals.end() ? -1 : static_cast<int>(it - signals.begin());
    };
    std::vector<FlowLinkSpec> links;
    for (auto l : edit_.links) {
        int* port = nullptr;
        if (is_out && l.from_node == node.id) port = &l.from_port;
        if (!is_out && l.to_node == node.id)  port = &l.to_port;
        if (port) {
            *port = new_port(*port);
            if (*port < 0) continue;   // signal removed
        }
        links.push_back(l);
    }
    edit_.links  = std::move(links);
    if (node.type == "can_out") {   // constants follow their signals
        std::vector<double> values;
        for (const auto& s : signals) {
            const auto it = std::ranges::find(node.signals, s);
            const auto k  = static_cast<std::size_t>(it - node.signals.begin());
            values.push_back(it != node.signals.end() && k < node.sig_values.size() ? node.sig_values[k] : 0.0);
        }
        node.sig_values = std::move(values);
    }
    node.signals = std::move(signals);
}

bool FlowEditorWindow::msg_combo(FlowNodeSpec& node, const std::vector<FlowBackend::Msg>& msgs)
{
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
    if (ImGui::BeginCombo("##msg", node.msg.empty() ? "(message)" : node.msg.c_str())) {
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
            msg_filter_.clear();
        }
        ImGui::InputTextWithHint("##filter", "filter", &msg_filter_);
        std::string f = msg_filter_;
        std::ranges::transform(f, f.begin(), [](unsigned char c) { return std::tolower(c); });
        if (!msgs.empty()) {
            for (const auto& m : msgs) {
                std::string low = m.name;
                std::ranges::transform(low, low.begin(), [](unsigned char c) { return std::tolower(c); });
                if (!f.empty() && low.find(f) == std::string::npos) continue;
                if (ImGui::Selectable(m.name.c_str(), m.name == node.msg) && m.name != node.msg) {
                    node.msg = m.name;
                    set_signals(node, {});
                    node.name = node.msg;
                    changed = true;
                }
            }
        } else {
            ImGui::TextDisabled(backend_->offline() ? "no decoded messages for this interface" : "interface has no DBC");
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool FlowEditorWindow::signal_popup(FlowNodeSpec& node, const std::vector<FlowBackend::Msg>& msgs)
{
    bool changed = false;
    const std::string label = std::format("Signals ({})...", node.signals.size());
    if (ImGui::Button(label.c_str()))
        ImGui::OpenPopup("##signals");
    if (ImGui::BeginPopup("##signals")) {
        const auto mit = std::ranges::find(msgs, node.msg, &FlowBackend::Msg::name);
        if (mit == msgs.end()) {
            ImGui::TextDisabled("choose a message first");
        } else {
            const auto& msg = *mit;
            if (ImGui::SmallButton("all")) {
                set_signals(node, msg.signals);
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("none")) {
                set_signals(node, {});
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::IsWindowAppearing()) sig_filter_.clear();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
            ImGui::InputTextWithHint("##sigfilter", "filter", &sig_filter_);
            std::string sf = sig_filter_;
            std::ranges::transform(sf, sf.begin(), [](unsigned char c) { return std::tolower(c); });
            ImGui::Separator();
            for (const auto& name : msg.signals) {
                if (!sf.empty()) {
                    std::string low = name;
                    std::ranges::transform(low, low.begin(), [](unsigned char c) { return std::tolower(c); });
                    if (low.find(sf) == std::string::npos) continue;
                }
                bool on = std::ranges::find(node.signals, name) != node.signals.end();
                if (ImGui::Checkbox(name.c_str(), &on)) {
                    // keep DBC order so ports do not jump around
                    std::vector<std::string> next;
                    for (const auto& o : msg.signals) {
                        const bool keep = o == name ? on : std::ranges::find(node.signals, o) != node.signals.end();
                        if (keep) next.push_back(o);
                    }
                    set_signals(node, std::move(next));
                    changed = true;
                }
            }
        }
        ImGui::EndPopup();
    }
    return changed;
}

// UDP In / UDP Out: one list "<message>  [stream]" of the decode (in) / encode (out) blocks of the running ETH pipeline,
// filterable by message or stream. Messages of the used .proto files without such a block are listed greyed out.
bool FlowEditorWindow::eth_combo(FlowNodeSpec& node, bool tx)
{
    bool changed = false;
    const std::string stream  = eth::is_iface(node.interface) ? node.interface.substr(4) : std::string{};
    const std::string preview = node.msg.empty() ? "(protobuf message)" : std::format("{}  [{}]", node.msg, stream);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    if (!ImGui::BeginCombo("##ethmsg", preview.c_str(), ImGuiComboFlags_HeightLarge)) return false;
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
        msg_filter_.clear();
    }
    ImGui::InputTextWithHint("##filter", "filter: message or stream", &msg_filter_);
    std::string f = msg_filter_;
    std::ranges::transform(f, f.begin(), [](unsigned char c) { return std::tolower(c); });

    // every message type of every decode (in) / encode (out) block of the running pipeline
    const auto* rt    = state_.eth_runtime();
    const auto& nodes = rt ? rt->applied().nodes : state_.config().eth.pipeline.nodes;
    const char* block = tx ? "proto_encode" : "proto_decode";
    bool any = false;
    for (const auto& n : nodes) {
        if (n.type != block || n.name.empty()) continue;
        const auto schema = state_.protos().get(n.proto);
        if (!schema || !schema->ok()) continue;
        const std::string iface = eth::iface(n.name);
        for (const auto& full : schema->message_names()) {
            const std::string name  = full.substr(full.rfind('.') == std::string::npos ? 0 : full.rfind('.') + 1);
            const std::string label = std::format("{}  [{}]", name, n.name);
            std::string       low   = label;
            std::ranges::transform(low, low.begin(), [](unsigned char c) { return std::tolower(c); });
            if (!f.empty() && low.find(f) == std::string::npos) continue;
            any = true;
            const bool cur = iface == node.interface && name == node.msg;
            if (ImGui::Selectable(label.c_str(), cur) && !cur) {
                node.interface = iface;
                node.msg       = name;
                set_signals(node, {});
                node.name = node.msg;
                changed   = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s from %s", full.c_str(), n.proto.c_str());
        }
    }
    if (!any)
        ImGui::TextDisabled(!msg_filter_.empty() ? "nothing matches"
                            : tx ? "no Encode blocks (with a .proto file) - ETH > Settings"
                                 : "no Decode blocks (with a .proto file) - ETH > Settings");
    ImGui::EndCombo();
    return changed;
}

std::string FlowEditorWindow::eth_problem(const FlowNodeSpec& node, bool tx) const
{
    if (!eth::is_iface(node.interface) || node.msg.empty()) return {};
    const auto* rt = state_.eth_runtime();
    if (!rt) return {};
    const std::string stream = node.interface.substr(4);
    if (!rt->running()) return "ETH pipeline stopped (Start in the menu bar)";
    bool stream_found = false;
    for (const auto& s : rt->snapshot().streams) {
        if (s.name != stream) continue;
        stream_found = true;
        const std::string short_name = s.message.substr(s.message.rfind('.') == std::string::npos ? 0 : s.message.rfind('.') + 1);
        if (short_name != node.msg) continue;
        if (!s.error.empty() && tx) return s.error;
        if (s.count == 0) return tx ? "nothing sent yet" : "nothing received as " + node.msg + " yet";
        return {};
    }
    return stream_found ? std::format("{} is not in the .proto file of '{}'", node.msg, stream)
                        : std::format("stream '{}' is not in the ETH pipeline (ETH > Settings)", stream);
}

// ─── rendering ──────────────────────────────────────────────────────────────

void FlowEditorWindow::render()
{
    if (!ImGui::Begin(title(), &visible)) {
        ImGui::End();
        return;
    }
    render_contents();
    ImGui::End();
}

void FlowEditorWindow::render_contents()
{
    if (!ctx_) {
        ctx_ = ImNodes::CreateContext();
        ImNodes::SetCurrentContext(ctx_);
        editor_ = ImNodes::EditorContextCreate();
        imnodes_setup_navigation();
        theme_.clear();
    }
    // Several editors exist (live window + Debug flow tabs): select both context and editor every frame.
    ImNodes::SetCurrentContext(ctx_);
    ImNodes::EditorContextSet(editor_);
    if (theme_ != state_.config().gui.theme) {
        theme_ = state_.config().gui.theme;
        if (theme_ == "light") ImNodes::StyleColorsLight();
        else                   ImNodes::StyleColorsDark();
    }

    const auto flows = backend_->snapshot();
    if (!has_edit_ && !flows.empty()) select(0);
    // the engine lost our flow (config loaded, deleted elsewhere)
    if (has_edit_ && edit_idx_ >= static_cast<int>(flows.size()) && edit_idx_ >= 0 && flows.empty())
        has_edit_ = false;

    if (!compact_ && home_fn_) {
        // home button fixed at the top right, the toolbar gets the rest (clipped, never pushes it out)
        const float  bw    = ImGui::GetFrameHeight() * 1.3f;
        const ImVec2 start = ImGui::GetCursorPos();
        ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - bw);
        home_button();
        ImGui::SetCursorPos(start);
        ImGui::BeginChild("##flow_toolbar", ImVec2(ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x,
                                                   ImGui::GetFrameHeight()),
                          ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        render_toolbar(flows);
        ImGui::EndChild();
    } else {
        render_toolbar(flows);
    }
    if (has_edit_) {
        const FlowInfo* info = edit_idx_ >= 0 && edit_idx_ < static_cast<int>(flows.size())
                                   ? &flows[static_cast<std::size_t>(edit_idx_)] : nullptr;
        render_canvas(info);
    } else {
        ImGui::TextDisabled("No flow yet - press New.");
    }
}

void FlowEditorWindow::render_toolbar(const std::vector<FlowInfo>& flows)
{
    const float em = ImGui::GetFontSize();

    if (!compact_) {
        ImGui::SetNextItemWidth(em * 12);
        const std::string cur = !has_edit_ ? "" : edit_.name + (edit_idx_ < 0 ? " (new)" : "");
        if (ImGui::BeginCombo("##flow", cur.c_str())) {
            for (const auto& f : flows)
                if (ImGui::Selectable(f.spec.name.c_str(), static_cast<int>(f.idx) == edit_idx_))
                    select(f.idx);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("New"))
            new_flow();
    }

    if (!has_edit_) return;

    if (!compact_) ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 9);
    ImGui::InputText("##name", &edit_.name);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 5);
    ImGui::InputInt("step ms", &edit_.step_ms, 0, 0);
    edit_.step_ms = std::max(1, edit_.step_ms);

    const FlowInfo* info = edit_idx_ >= 0 && edit_idx_ < static_cast<int>(flows.size())
                               ? &flows[static_cast<std::size_t>(edit_idx_)] : nullptr;
    if (info) edit_.enabled = applied_.enabled = info->spec.enabled;   // may be toggled in the flow list
    ImGui::SameLine();
    const bool is_dirty = dirty(info ? info->spec : applied_);
    if (is_dirty) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.50f, 0.10f, 1.0f));
    if (ImGui::Button("Apply"))
        apply();
    if (is_dirty) ImGui::PopStyleColor();
    if (is_dirty && !backend_->offline()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.85f, 0.5f, 0.05f, 1.0f), "not applied - new/changed blocks (scopes, plots) do nothing until Apply");
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(backend_->offline() ? "Saves the diagram and runs all enabled flows over the loaded log"
                                              : "Creates or restarts the flow with the current diagram");

    if (info) {
        if (!backend_->offline()) {   // offline flows always run
            ImGui::SameLine();
            bool on = info->spec.enabled;
            if (ImGui::Checkbox("Run", &on)) {
                backend_->set_enabled(info->idx, on);
                edit_.enabled = applied_.enabled = on;
            }
        }
        if (!compact_) {
            ImGui::SameLine();
            if (ImGui::Button("Delete")) {
                backend_->remove(info->idx);
                has_edit_ = false;
                edit_idx_ = -1;
                if (home_fn_) home_fn_();   // embedded in the Flows tab: back to the tiles
            }
        }
        const std::string err = info->state->log.error();
        ImGui::SameLine();
        if (!err.empty())
            ImGui::TextColored(COL_ERROR, "error: %s", err.c_str());
        else if (!info->loaded)
            ImGui::TextColored(COL_ERROR, "not loaded");
        else if (info->spec.enabled || backend_->offline())
            ImGui::TextColored(COL_ACTIVE, backend_->offline() ? "ok" : "running");
        else
            ImGui::TextDisabled("stopped");
    }
    ImGui::SameLine();
    ImGui::Checkbox("Log", &show_log_);
}

bool FlowEditorWindow::home_button()
{
    const float h = ImGui::GetFrameHeight(), bw = h * 1.3f;
    const bool clicked = ImGui::Button("##home", ImVec2(bw, h));
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const ImU32  c = ImGui::GetColorU32(ImGuiCol_Text);
    const float  w = b.x - a.x, hh = b.y - a.y;
    const ImVec2 roof[] = {ImVec2(a.x + w * 0.2f, a.y + hh * 0.5f), ImVec2(a.x + w * 0.5f, a.y + hh * 0.18f),
                           ImVec2(a.x + w * 0.8f, a.y + hh * 0.5f)};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddPolyline(roof, 3, c, 0, 2.0f);
    dl->AddRect(ImVec2(a.x + w * 0.3f, a.y + hh * 0.48f), ImVec2(a.x + w * 0.7f, a.y + hh * 0.82f), c, 0, 0, 2.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("All flows (tiles in the Flows window)");
    if (clicked && home_fn_) home_fn_();
    return clicked;
}


void FlowEditorWindow::render_canvas(const FlowInfo* info)
{
    FlowState::Values live;
    if (info) live = info->state->values();
    const bool live_ok = info && live.out.size() == edit_.nodes.size();

    float log_h = 0.0f;
    if (show_log_) log_h = ImGui::GetTextLineHeightWithSpacing() * 7;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    zoom_.toolbar(ImVec2(avail.x * 0.5f, avail.y * 0.5f));
    ImGui::SameLine();
    ImGui::TextDisabled("wheel = zoom, right-drag = pan, Space = fit, Ctrl+Z = undo");
    ImGui::BeginChild("##canvas", ImVec2(0, -log_h), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 canvas = ImGui::GetContentRegionAvail();
    zoom_.begin();
    ins_.begin_frame();
    ImNodes::BeginNodeEditor();
    zoom_.inside();

    for (std::size_t i = 0; i < edit_.nodes.size(); ++i) {
        auto& node = edit_.nodes[i];
        if (positions_dirty_)
            ImNodes::SetNodeGridSpacePos(node.id, zoom_.to_grid(node.x, node.y));
        render_node(node, i, live_ok ? &live : nullptr);
    }
    positions_dirty_ = false;

    for (std::size_t i = 0; i < edit_.links.size(); ++i) {
        const auto& l = edit_.links[i];
        const bool hl = ins_.highlighted(i);   // a block is dragged over this link
        if (hl) ImNodes::PushColorStyle(ImNodesCol_Link, ImNodesInsert::COLOR);
        ImNodes::Link(static_cast<int>(i), attr_id(l.from_node, true, l.from_port), attr_id(l.to_node, false, l.to_port));
        if (hl) ImNodes::PopColorStyle();
    }

    const bool hovered = ImNodes::IsEditorHovered();
    ImNodes::EndNodeEditor();
    zoom_.end();

    for (auto& n : edit_.nodes) {   // before navigate(): it may change the zoom
        const ImVec2 p = zoom_.from_grid(ImNodes::GetNodeGridSpacePos(n.id));
        n.x = p.x;
        n.y = p.y;
        const ImVec2 d = ImNodes::GetNodeDimensions(n.id);   // for the tile preview
        if (d.x > 0.0f && zoom_.zoom > 0.0f) node_sizes()[{edit_.name, n.id}] = ImVec2(d.x / zoom_.zoom, d.y / zoom_.zoom);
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
        for (const auto& n : edit_.nodes) ids.push_back(n.id);
        zoom_.fit(ids, canvas);
    }
    if (zoom_.changed) positions_dirty_ = true;

    const auto can_insert = [&](int id, std::size_t) {
        const auto it = std::ranges::find(edit_.nodes, id, &FlowNodeSpec::id);
        return it != edit_.nodes.end() && flow_in_ports(*it) > 0 && flow_out_ports(*it) > 0 &&
               !ImNodesInsert::has_links(edit_.links, id);
    };
    {   // drop a block onto a link / dock a pin to a matching pin (ImNodesInsert, the same in every editor)
        std::vector<ImNodesInsert::Link> il;
        for (const auto& l : edit_.links)
            il.push_back({l.from_node, attr_id(l.from_node, true, l.from_port), l.to_node, attr_id(l.to_node, false, l.to_port)});
        // snap: an input takes one source
        const ImNodesInsert::Snap snap{
            [&](int, int in_attr) {
                return std::ranges::none_of(edit_.links, [&](const FlowLinkSpec& l) {
                    return l.to_node == attr_node(in_attr) && l.to_port == attr_port(in_attr);
                });
            }};
        ins_.update(il, can_insert, &snap);
    }
    if (const auto done = ins_.take_insert()) ImNodesInsert::insert_into(edit_.links, done->second, done->first);
    if (const auto made = ins_.take_snap()) {   // released next to a matching pin
        const FlowLinkSpec l{attr_node(made->first), attr_port(made->first), attr_node(made->second), attr_port(made->second)};
        if (std::ranges::none_of(edit_.links, [&](const FlowLinkSpec& o) { return o.to_node == l.to_node && o.to_port == l.to_port; }))
            edit_.links.push_back(l);
    }

    // new link: normalise to output -> input; an input has one source
    int a = 0, b = 0;
    if (ImNodes::IsLinkCreated(&a, &b)) {
        if (!attr_is_out(a)) std::swap(a, b);
        if (attr_is_out(a) && !attr_is_out(b) && attr_node(a) != attr_node(b)) {
            FlowLinkSpec l{ attr_node(a), attr_port(a), attr_node(b), attr_port(b) };
            std::erase_if(edit_.links, [&](const FlowLinkSpec& o) { return o.to_node == l.to_node && o.to_port == l.to_port; });
            edit_.links.push_back(l);
        }
    }

    // Ctrl+C / Ctrl+V: copy the selected blocks (with the links between them), paste at the mouse; the
    // clipboard stays when another flow is opened, so blocks can be moved between flows
    clip_.select_pasted(edit_.nodes);
    if (clip_.want_copy()) clip_.copy_selected(edit_.nodes, edit_.links);
    if (clip_.want_paste()) {
        std::optional<ImVec2> at;
        if (hovered) {
            const ImVec2 pan = ImNodes::EditorContextGetPanning();
            const ImVec2 mp  = ImGui::GetMousePos();
            at = ImVec2((mp.x - origin.x - pan.x) / zoom_.zoom, (mp.y - origin.y - pan.y) / zoom_.zoom);
        }
        clip_.paste(edit_.nodes, edit_.links, next_id_, at,
            [&](FlowNodeSpec& n, const FlowNodeSpec&) {   // names are series / log keys (scope, slider ...)
                n.name = decltype(clip_)::unique_name(n.name, [&](const std::string& c) {
                    return std::ranges::contains(edit_.nodes, c, &FlowNodeSpec::name);
                });
            },
            [](const FlowLinkSpec&) { return true; });
        positions_dirty_ = true;
    }

    // Delete / Backspace removes the selection
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && hovered
        && (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace))
        && !ImGui::GetIO().WantTextInput) {
        std::vector<int> links(static_cast<std::size_t>(ImNodes::NumSelectedLinks()));
        if (!links.empty()) {
            ImNodes::GetSelectedLinks(links.data());
            std::ranges::sort(links, std::greater<>{});
            for (int li : links)
                if (li >= 0 && li < static_cast<int>(edit_.links.size()))
                    edit_.links.erase(edit_.links.begin() + li);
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
    if (undo_.update(edit_, ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) positions_dirty_ = true;

    ImGui::EndChild();

    if (show_log_) {
        ImGui::BeginChild("##flowlog", ImVec2(0, 0), true);
        if (info)
            for (const auto& line : info->state->log.lines())
                ImGui::TextUnformatted(line.c_str());
        ImGui::EndChild();
    }

    render_add_popup();
    render_plot_popup();

    if (open_csv_browser_) {
        open_csv_browser_ = false;
        if (const int i = node_index(csv_browse_node_); i >= 0) {
            const auto& path = edit_.nodes[static_cast<std::size_t>(i)].path;
            csv_browser_.open("Export CSV", FileBrowser::Mode::Save, {".csv"}, expand_path(path.empty() ? "flow_out.csv" : path));
        }
    }
    if (const auto chosen = csv_browser_.render()) {
        if (const int i = node_index(csv_browse_node_); i >= 0) {
            auto p = *chosen;
            if (p.extension().empty()) p.replace_extension(".csv");
            edit_.nodes[static_cast<std::size_t>(i)].path = p.string();
        }
    }
}

void FlowEditorWindow::render_add_popup()
{
    if (open_add_popup_) {
        ImGui::OpenPopup("##add_block");
        open_add_popup_ = false;
    }
    if (ImGui::BeginPopup("##add_block")) {
        ImGui::TextDisabled("Add block");
        ImGui::Separator();
        // grouped: sources -> processing -> sinks
        struct Group { const char* title; std::initializer_list<std::string_view> types; };
        const Group groups[] = {
            { "Inputs",     { "can_in", "udp_in", "generator", "const", "slider", "button" } },
            { "Processing", { "lua", "lua_position", "add", "mul", "gain", "integrator", "sin", "cos", "diff", "compare", "movavg", "fft", "rs", "switch" } },
            { "Outputs",    { "can_out", "udp_out", "scope", "csv" } },
        };
        bool first = true;
        for (const auto& g : groups) {
            if (!first) ImGui::Separator();
            first = false;
            ImGui::TextDisabled("%s", g.title);
            for (const auto type : g.types) {
                if (backend_->offline() && type == "can_out") continue;
                // ETH live view: UDP In / UDP Out, CAN: CAN In / CAN Out
                if (type == (eth_ ? "can_in" : "udp_in") || type == (eth_ ? "can_out" : "udp_out")) continue;
                if (backend_->offline() && type == "udp_out") continue;
                if (!backend_->offline() && type == "csv") continue;
                for (const auto& t : TYPES)
                    if (type == t.type && ImGui::MenuItem(t.label))
                        add_node(t.type, add_x_, add_y_);
            }
        }
        ImGui::EndPopup();
    }
}

void FlowEditorWindow::render_plot_popup()
{
    if (open_plot_popup_) {
        ImGui::OpenPopup("##flow_plot");
        open_plot_popup_ = false;
    }
    if (!ImGui::BeginPopup("##flow_plot")) return;
    GraphWindow* gw = eth_ && state_.eth_graph_window() ? state_.eth_graph_window() : state_.graph_window();   // ETH view: ETH Graphs
    ImGui::TextUnformatted(plot_series_.c_str());
    ImGui::Separator();
    if (!gw) {
        ImGui::TextDisabled("no graph window");
    } else {
        const char* axes[] = { "Y1", "Y2", "Y3" };
        const auto  names  = gw->graph_names();
        for (std::size_t gi = 0; gi < names.size(); ++gi) {
            if (ImGui::BeginMenu(names[gi].c_str())) {
                for (int a = 0; a < 3; ++a)
                    if (ImGui::MenuItem(axes[a]))
                        gw->add_signal(gi, GraphWindow::GUARD_IFACE, 0, {}, plot_series_, 0.0, 0.0, a);
                ImGui::EndMenu();
            }
        }
        if (ImGui::BeginMenu("+ New Graph")) {
            for (int a = 0; a < 3; ++a)
                if (ImGui::MenuItem(axes[a])) {
                    const std::size_t gi = gw->add_graph();
                    gw->add_signal(gi, GraphWindow::GUARD_IFACE, 0, {}, plot_series_, 0.0, 0.0, a);
                }
            ImGui::EndMenu();
        }
    }
    ImGui::EndPopup();
}

void FlowEditorWindow::render_node(FlowNodeSpec& node, std::size_t idx, const FlowState::Values* live)
{
    const float em = ImGui::GetFontSize();
    const auto& ti = block_type_info(node.type);

    ImNodes::PushColorStyle(ImNodesCol_TitleBar, ti.color);
    ImNodes::PushColorStyle(ImNodesCol_TitleBarHovered, ti.color + IM_COL32(25, 25, 25, 0));
    ImNodes::PushColorStyle(ImNodesCol_TitleBarSelected, ti.color + IM_COL32(25, 25, 25, 0));
    ins_.begin_node(node.id);
    ImGui::PushID(node.id);

    ImNodes::BeginNodeTitleBar();
    ImGui::TextUnformatted(node.type == "can_in" || node.type == "can_out" || node.type == "udp_in" || node.type == "udp_out"
                               ? std::format("{}: {}", ti.label, node.msg.empty() ? "?" : node.msg).c_str()
                               : node.type == "scope" ? ti.label : node.name.c_str());
    ImNodes::EndNodeTitleBar();

    if (node.type == "can_in" || node.type == "can_out") {
        const auto ifaces = backend_->interfaces();
        ImGui::SetNextItemWidth(em * 12);
        if (ImGui::BeginCombo("##iface", node.interface.empty() ? "(interface)" : node.interface.c_str())) {
            for (const auto& i : ifaces)
                if (!eth::is_iface(i) &&   // ETH streams: UDP In block
                    ImGui::Selectable(i.c_str(), i == node.interface) && i != node.interface) {
                    node.interface = i;
                    node.msg.clear();
                    set_signals(node, {});
                }
            ImGui::EndCombo();
        }
        const auto& msgs = backend_->messages(node.interface);
        msg_combo(node, msgs);
        signal_popup(node, msgs);
        if (node.type == "can_out") {
            ImGui::SetNextItemWidth(em * 6);
            ImGui::InputInt("period ms", &node.period_ms, 0, 0);
            node.period_ms = std::max(0, node.period_ms);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 = send once when the flow starts");

            // constants for the inputs that are not connected
            node.sig_values.resize(node.signals.size(), 0.0);
            for (std::size_t k = 0; k < node.signals.size(); ++k) {
                const bool linked = std::ranges::any_of(edit_.links, [&](const FlowLinkSpec& l) {
                    return l.to_node == node.id && l.to_port == static_cast<int>(k);
                });
                ImGui::BeginDisabled(linked);
                ImGui::PushID(static_cast<int>(k));
                ImGui::SetNextItemWidth(em * 7);
                ImGui::InputDouble(node.signals[k].c_str(), &node.sig_values[k], 0, 0, "%.6g");
                ImGui::PopID();
                ImGui::EndDisabled();
            }
            if (!backend_->offline() && ImGui::Button("Send now")) {
                if (edit_idx_ >= 0) backend_->trigger(static_cast<std::size_t>(edit_idx_), node.id);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sends the message once (the flow has to be running)");
        }
    } else if (node.type == "udp_in" || node.type == "udp_out") {
        const bool tx = node.type == "udp_out";
        eth_combo(node, tx);
        signal_popup(node, backend_->messages(node.interface));
        if (tx) {
            ImGui::SetNextItemWidth(em * 6);
            ImGui::InputInt("period ms", &node.period_ms, 0, 0);
            node.period_ms = std::max(0, node.period_ms);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 = send once when the flow starts");
            // constants for the fields whose input is not connected
            node.sig_values.resize(node.signals.size(), 0.0);
            for (std::size_t k = 0; k < node.signals.size(); ++k) {
                const bool linked = std::ranges::any_of(edit_.links, [&](const FlowLinkSpec& l) {
                    return l.to_node == node.id && l.to_port == static_cast<int>(k);
                });
                ImGui::BeginDisabled(linked);
                ImGui::PushID(static_cast<int>(k));
                ImGui::SetNextItemWidth(em * 7);
                ImGui::InputDouble(node.signals[k].c_str(), &node.sig_values[k], 0, 0, "%.6g");
                ImGui::PopID();
                ImGui::EndDisabled();
            }
            if (ImGui::Button("Send now") && edit_idx_ >= 0) backend_->trigger(static_cast<std::size_t>(edit_idx_), node.id);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sends the message once (the flow has to be running)");
        }
        if (const auto problem = eth_problem(node, tx); !problem.empty()) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 14);
            ImGui::TextColored(COL_ERROR, "%s", problem.c_str());
            ImGui::PopTextWrapPos();
        }
    } else if (node.type == "lua") {
        {   // output names: "a, b" -> two output ports, step() returns {a = .., b = ..}
            std::string joined;
            for (const auto& s : node.signals) joined += (joined.empty() ? "" : ", ") + s;
            ImGui::SetNextItemWidth(em * 14);
            if (ImGui::InputTextWithHint("##outs", "outputs: a, b, c", &joined)) {
                std::vector<std::string> names;
                std::string              cur;
                for (const char c : joined + ",") {
                    if (c == ',') {
                        const auto b = cur.find_first_not_of(' '), e = cur.find_last_not_of(' ');
                        if (b != std::string::npos) names.push_back(cur.substr(b, e - b + 1));
                        cur.clear();
                    } else {
                        cur += c;
                    }
                }
                // links of removed outputs go away
                const int n = std::max<int>(1, static_cast<int>(names.size()));
                std::erase_if(edit_.links, [&](const FlowLinkSpec& l) { return l.from_node == node.id && l.from_port >= n; });
                node.signals = std::move(names);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Names of the outputs. step() may return a table {name = value} (or an array);\n"
                                  "send(msg, {sig = value}[, iface]) and send_raw(id, {bytes}[, iface]) send CAN frames.");
        }
        {   // input names: "vx, vy" -> step(vx, vy, t)
            std::string joined;
            for (const auto& s : node.inputs) joined += (joined.empty() ? "" : ", ") + s;
            ImGui::SetNextItemWidth(em * 14);
            if (ImGui::InputTextWithHint("##ins", "inputs: a, b, c (default u)", &joined)) {
                std::vector<std::string> names;
                std::string              cur;
                for (const char c : joined + ",") {
                    if (c == ',') {
                        const auto b = cur.find_first_not_of(' '), e = cur.find_last_not_of(' ');
                        if (b != std::string::npos) names.push_back(cur.substr(b, e - b + 1));
                        cur.clear();
                    } else {
                        cur += c;
                    }
                }
                const int n = std::max<int>(1, static_cast<int>(names.size()));
                std::erase_if(edit_.links, [&](const FlowLinkSpec& l) { return l.to_node == node.id && l.to_port >= n; });
                node.inputs = std::move(names);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Names of the inputs. One input: step(u, t); several: step(in1, in2, ..., t).");
        }
        ImGui::InputTextMultiline("##code", &node.code, ImVec2(em * 24, em * 11), ImGuiInputTextFlags_AllowTabInput);
    } else if (node.type == "generator") {
        ImGui::SetNextItemWidth(em * 8);
        if (ImGui::BeginCombo("wave", node.wave.c_str())) {
            for (const char* w : WAVES)
                if (ImGui::Selectable(w, node.wave == w)) node.wave = w;
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(em * 8);
        ImGui::InputDouble("amplitude", &node.amplitude, 0, 0, "%.4g");
        ImGui::SetNextItemWidth(em * 8);
        ImGui::InputDouble("offset", &node.offset, 0, 0, "%.4g");
        if (node.wave != "const" && node.wave != "noise") {
            ImGui::SetNextItemWidth(em * 8);
            ImGui::InputDouble("freq Hz", &node.frequency, 0, 0, "%.4g");
            ImGui::SetNextItemWidth(em * 8);
            ImGui::InputDouble("phase deg", &node.phase, 0, 0, "%.4g");
        }
        if (node.wave == "pulse") {
            ImGui::SetNextItemWidth(em * 8);
            ImGui::InputDouble("duty", &node.duty, 0, 0, "%.3g");
            node.duty = std::clamp(node.duty, 0.0, 1.0);
        }
    } else if (node.type == "const") {
        ImGui::SetNextItemWidth(em * 8);
        ImGui::InputDouble("value", &node.offset, 0, 0, "%.6g");
    } else if (node.type == "slider") {
        // live: every change goes straight into the running flow (no Apply)
        ImGui::SetNextItemWidth(em * 12);
        if (ImGui::SliderScalar("##value", ImGuiDataType_Double, &node.value, &node.min, &node.max, "%.4g")) {
            if (edit_idx_ >= 0) backend_->set_control(static_cast<std::size_t>(edit_idx_), node.id, node.value);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+click to type a value");
        ImGui::SetNextItemWidth(em * 5);
        ImGui::InputDouble("min", &node.min, 0, 0, "%.4g");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 5);
        ImGui::InputDouble("max", &node.max, 0, 0, "%.4g");
        if (node.max <= node.min) node.max = node.min + 1.0;
        node.value = std::clamp(node.value, node.min, node.max);
    } else if (node.type == "button") {
        if (ImGui::Button("Press", ImVec2(em * 6, 0)) && edit_idx_ >= 0)
            backend_->set_control(static_cast<std::size_t>(edit_idx_), node.id, 1.0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Output is 1 for one step, then 0 again (not sent to the CAN bus)");
    } else if (node.type == "rs") {
        ImGui::SetNextItemWidth(em * 9);
        if (ImGui::BeginCombo("##rsdom", node.op == "S" ? "set dominant" : "reset dominant")) {
            if (ImGui::Selectable("reset dominant", node.op != "S")) node.op = "R";
            if (ImGui::Selectable("set dominant", node.op == "S")) node.op = "S";
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Which input wins when S and R are 1 at the same time");
    } else if (node.type == "switch") {
        ImGui::TextDisabled("ctrl > 0.5: b, else a");
    } else if (node.type == "compare") {
        ImGui::SetNextItemWidth(em * 5);
        if (ImGui::BeginCombo("a ? b", node.op.c_str())) {
            for (const char* o : COMPARE_OPS)
                if (ImGui::Selectable(o, node.op == o)) node.op = o;
            ImGui::EndCombo();
        }
    } else if (node.type == "sin" || node.type == "cos") {
        ImGui::Checkbox("degrees", &node.degrees);
    } else if (node.type == "gain") {
        ImGui::SetNextItemWidth(em * 8);
        ImGui::InputDouble("gain", &node.gain, 0, 0, "%.9g");
    } else if (node.type == "integrator") {
        ImGui::SetNextItemWidth(em * 8);
        ImGui::InputDouble("start value", &node.offset, 0, 0, "%.9g");
    } else if (node.type == "diff") {
        ImGui::Checkbox("divide by dt", &node.derivative);
    } else if (node.type == "movavg") {
        ImGui::SetNextItemWidth(em * 6);
        ImGui::InputInt("samples", &node.window, 0, 0);
        node.window = std::clamp(node.window, 1, 100000);
    } else if (node.type == "fft") {
        ImGui::SetNextItemWidth(em * 6);
        if (ImGui::BeginCombo("samples", std::to_string(node.window).c_str())) {
            for (int n = 16; n <= 8192; n <<= 1)
                if (ImGui::Selectable(std::to_string(n).c_str(), node.window == n)) node.window = n;
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("out: peak freq [Hz], amplitude");
    } else if (node.type == "csv") {
        ImGui::SetNextItemWidth(em * 11);
        ImGui::InputText("##csvpath", &node.path);
        ImGui::SameLine();
        if (ImGui::SmallButton("...")) {
            csv_browse_node_  = node.id;
            open_csv_browser_ = true;   // opened outside of the node, see render_canvas()
        }
        ImGui::SameLine();
        ImGui::TextUnformatted("file");
        for (std::size_t k = 0; k < node.signals.size(); ++k) {
            ImGui::PushID(static_cast<int>(k));
            ImGui::SetNextItemWidth(em * 10);
            ImGui::InputText("##col", &node.signals[k]);
            ImGui::SameLine();
            ImGui::TextDisabled("col %zu", k + 1);
            ImGui::PopID();
        }
        if (ImGui::SmallButton("+ input"))
            node.signals.push_back("in" + std::to_string(node.signals.size() + 1));
        ImGui::SameLine();
        ImGui::BeginDisabled(node.signals.size() <= 1);
        if (ImGui::SmallButton("- input")) {
            node.signals.pop_back();
            const int last = static_cast<int>(node.signals.size());
            std::erase_if(edit_.links, [&](const FlowLinkSpec& l) { return l.to_node == node.id && l.to_port >= last; });
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton("Export")) {
            csv_status_[node.id] = edit_idx_ < 0 ? "Apply the flow first"
                                                 : backend_->export_csv(static_cast<std::size_t>(edit_idx_), node.id, node.path);
        }
        if (const auto it = csv_status_.find(node.id); it != csv_status_.end())
            ImGui::TextDisabled("%s", it->second.c_str());
    } else if (node.type == "scope") {
        ImGui::SetNextItemWidth(em * 10);
        ImGui::InputText("##scope", &node.name);
        if (backend_->offline()) {
            ImGui::TextDisabled("-> flow/%s/%s   ('/' in the name = sub-folders)", edit_.name.c_str(), node.name.c_str());
        } else if (ImGui::Button("Plot...")) {
            plot_series_     = series_name(edit_.name, node.name);
            open_plot_popup_ = true;
        }
    }

    ImGui::Spacing();

    const int n_in = flow_in_ports(node), n_out = flow_out_ports(node);
    auto port_name = [&](int p, bool out) -> std::string {
        if (node.type == "can_in" || node.type == "can_out" || node.type == "udp_in" || node.type == "udp_out" || node.type == "csv")
            return p < static_cast<int>(node.signals.size()) ? node.signals[static_cast<std::size_t>(p)] : "?";
        if (node.type == "add" || node.type == "mul" || node.type == "compare") {
            if (!out) return p == 0 ? "a" : "b";
            return node.type == "add" ? "a+b" : node.type == "mul" ? "a*b" : "a" + node.op + "b";
        }
        if (node.type == "fft" && out) return p == 0 ? "f [Hz]" : "amp";
        if (node.type == "rs") return out ? (p == 0 ? "Q" : "!Q") : (p == 0 ? "S" : "R");
        if (node.type == "switch" && !out) return p == 0 ? "a (ctrl 0)" : p == 1 ? "b (ctrl 1)" : "ctrl";
        if (node.type == "lua" && !out && p < static_cast<int>(node.inputs.size()))
            return node.inputs[static_cast<std::size_t>(p)];
        if (node.type == "lua" && out && p < static_cast<int>(node.signals.size()))
            return node.signals[static_cast<std::size_t>(p)];
        return out ? "y" : "u";
    };
    for (int p = 0; p < n_in; ++p) {
        ins_.begin_in(attr_id(node.id, false, p));
        if (live && idx < live->in.size() && p < static_cast<int>(live->in[idx].size()))
            ImGui::Text("%s  %.5g", port_name(p, false).c_str(), live->in[idx][static_cast<std::size_t>(p)]);
        else
            ImGui::TextUnformatted(port_name(p, false).c_str());
        ins_.end_in();
    }
    for (int p = 0; p < n_out; ++p) {
        ins_.begin_out(attr_id(node.id, true, p));
        const std::string label = port_name(p, true);
        if (live && idx < live->out.size() && p < static_cast<int>(live->out[idx].size()))
            ImGui::Text("%.5g  %s", live->out[idx][static_cast<std::size_t>(p)], label.c_str());
        else
            ImGui::TextUnformatted(label.c_str());
        ins_.end_out();
    }

    ImGui::PopID();
    ImNodes::EndNode();
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
}

const char* FlowEditorWindow::block_label(const std::string& type)
{
    return block_type_info(type).label;
}

std::map<std::pair<std::string, int>, ImVec2>& FlowEditorWindow::node_sizes()
{
    static std::map<std::pair<std::string, int>, ImVec2> sizes;
    return sizes;
}

// Miniature of the diagram: blocks as boxes with their title colour, links as curves, scaled to fit [a, b].
// Block sizes come from the last time the flow was shown in the editor, else they are estimated.
void FlowEditorWindow::draw_preview(ImDrawList* dl, const FlowSpec& spec, ImVec2 a, ImVec2 b, bool running)
{
    if (spec.nodes.empty() || b.x - a.x < 8.0f || b.y - a.y < 8.0f) return;
    constexpr float TITLE = 26.0f, ROW = 22.0f;   // editor units (zoom 1)
    struct Box { ImVec2 p, s; int n_in, n_out; };
    std::vector<Box> boxes;
    boxes.reserve(spec.nodes.size());
    ImVec2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (const auto& n : spec.nodes) {
        const int n_in = flow_in_ports(n), n_out = flow_out_ports(n);
        ImVec2 sz(n.type == "lua" || n.type == "can_in" || n.type == "can_out" ? 210.0f : 160.0f,
                  TITLE + ROW * static_cast<float>(std::max({n_in, n_out, 1})) + 12.0f);
        if (const auto it = node_sizes().find({spec.name, n.id}); it != node_sizes().end()) sz = it->second;
        boxes.push_back({ImVec2(n.x, n.y), sz, n_in, n_out});
        lo = ImVec2(std::min(lo.x, n.x), std::min(lo.y, n.y));
        hi = ImVec2(std::max(hi.x, n.x + sz.x), std::max(hi.y, n.y + sz.y));
    }
    const float pad = 6.0f;
    const float aw = b.x - a.x - 2 * pad, ah = b.y - a.y - 2 * pad;
    const float s  = std::min({aw / std::max(hi.x - lo.x, 1.0f), ah / std::max(hi.y - lo.y, 1.0f), 0.75f});
    const ImVec2 off(a.x + pad + (aw - (hi.x - lo.x) * s) * 0.5f - lo.x * s,
                     a.y + pad + (ah - (hi.y - lo.y) * s) * 0.5f - lo.y * s);
    const auto map = [&](ImVec2 p) { return ImVec2(off.x + p.x * s, off.y + p.y * s); };
    const auto pin = [&](const Box& bx, bool out, int port) {
        const int   cnt = std::max(out ? bx.n_out : bx.n_in, 1);
        const float body = bx.s.y - TITLE;
        const float y = bx.p.y + TITLE + body * (static_cast<float>(port) + 0.5f) / static_cast<float>(cnt);
        return map(ImVec2(out ? bx.p.x + bx.s.x : bx.p.x, y));
    };
    const auto index_of = [&](int id) -> int {
        for (std::size_t i = 0; i < spec.nodes.size(); ++i) if (spec.nodes[i].id == id) return static_cast<int>(i);
        return -1;
    };

    dl->PushClipRect(a, b, true);
    const ImU32 link_col = running ? IM_COL32(60, 150, 230, 230) : ImGui::GetColorU32(ImGuiCol_TextDisabled, 0.9f);
    const float thick    = std::clamp(2.5f * s, 1.0f, 2.5f);
    for (const auto& l : spec.links) {
        const int f = index_of(l.from_node), t = index_of(l.to_node);
        if (f < 0 || t < 0) continue;
        const ImVec2 p0 = pin(boxes[static_cast<std::size_t>(f)], true, l.from_port);
        const ImVec2 p1 = pin(boxes[static_cast<std::size_t>(t)], false, l.to_port);
        const float  dx = std::max(std::abs(p1.x - p0.x) * 0.5f, 12.0f);
        dl->AddBezierCubic(p0, ImVec2(p0.x + dx, p0.y), ImVec2(p1.x - dx, p1.y), p1, link_col, thick);
    }
    // blocks as chips in their title colour with the name, at least readable height
    ImFont*     font  = ImGui::GetFont();
    const float fsize = ImGui::GetFontSize() * 0.72f;
    const float round = std::clamp(4.0f * s, 2.0f, 4.0f);
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& bx = boxes[i];
        const auto& n  = spec.nodes[i];
        ImVec2 p0 = map(bx.p), p1 = map(ImVec2(bx.p.x + bx.s.x, bx.p.y + bx.s.y));
        const float min_h = fsize + 4.0f;
        if (p1.y - p0.y < min_h) {   // tiny: grow around the centre so the name fits
            const float c = (p0.y + p1.y) * 0.5f;
            p0.y = c - min_h * 0.5f;
            p1.y = c + min_h * 0.5f;
        }
        const ImU32 col = block_type_info(n.type).color;
        dl->AddRectFilled(p0, p1, col, round);
        dl->AddRect(p0, p1, IM_COL32(0, 0, 0, 60), round);
        const char*  label = n.name.empty() ? block_type_info(n.type).label : n.name.c_str();
        const ImVec2 ts    = font->CalcTextSizeA(fsize, FLT_MAX, 0.0f, label);
        const ImVec4 clip(p0.x + 2.0f, p0.y, p1.x - 2.0f, p1.y);
        const float  tx = std::max(p0.x + 3.0f, (p0.x + p1.x - ts.x) * 0.5f);
        dl->AddText(font, fsize, ImVec2(tx, (p0.y + p1.y - ts.y) * 0.5f), IM_COL32(255, 255, 255, 240), label, nullptr,
                    0.0f, &clip);
    }
    dl->PopClipRect();
}
