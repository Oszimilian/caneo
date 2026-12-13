#include "FlowsWindow.hpp"

#include "FlowEditorWindow.hpp"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <optional>

namespace {

const ImVec4 COL_ERROR  = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);
const ImVec4 COL_ACTIVE = ImVec4(0.15f, 0.60f, 0.20f, 1.0f);

const char* const GUARD_CODE = R"(-- Guard: watches the input signal.
-- step(u, t) returns a table; every key is an output (see the "outputs" field).
local limit = 100

function step(u, t)
    return {
        too_high = u > limit,   -- booleans become 1 / 0
        margin   = limit - u,
    }
end
)";

} // namespace

FlowSpec FlowsWindow::guard_template(const std::string& iface, const std::string& msg, const std::string& signal)
{
    FlowSpec f;
    f.name    = std::format("Guard: {}.{}", msg, signal);
    f.step_ms = 10;

    FlowNodeSpec in;
    in.id = 1; in.type = "can_in"; in.name = "CAN In"; in.x = 0; in.y = 0;
    in.interface = iface; in.msg = msg; in.signals = {signal};

    FlowNodeSpec lua;
    lua.id = 2; lua.type = "lua"; lua.name = "check"; lua.x = 320; lua.y = 0;
    lua.interface = iface;
    lua.signals   = {"too_high", "margin"};
    lua.code      = GUARD_CODE;

    f.nodes = {in, lua};
    f.links.push_back({1, 0, 2, 0});
    for (int i = 0; i < 2; ++i) {
        FlowNodeSpec sc;
        sc.id = 3 + i; sc.type = "scope"; sc.x = 700; sc.y = static_cast<float>(i) * 90;
        sc.name = std::format("guard/{}/{}", signal, lua.signals[static_cast<std::size_t>(i)]);
        f.nodes.push_back(sc);
        f.links.push_back({2, i, sc.id, 0});
    }
    return f;
}

void FlowsWindow::open_editor(std::optional<std::size_t> idx)
{
    if (idx) editor_.open_flow(*idx);
    editing_ = true;
}

// All flows as tiles (up to 4 per row): name, state, blocks; the last tile is a big "+".
// Click = the editor of that flow replaces the tiles (its home button comes back here).
void FlowsWindow::render()
{
    if (focus_) {
        ImGui::SetNextWindowFocus();
        focus_ = false;
    }
    if (!ImGui::Begin(title(), &visible)) {
        ImGui::End();
        return;
    }
    if (editing_) {   // the editor replaces the tiles (home button -> show_tiles())
        editor_.render_contents();
        ImGui::End();
        return;
    }

    const auto flows = state_.flows().snapshot();
    if (ImGui::SmallButton("Run all"))
        for (const auto& f : flows) if (!f.spec.enabled) state_.flows().set_enabled(f.idx, true);
    ImGui::SameLine();
    if (ImGui::SmallButton("Stop all"))
        for (const auto& f : flows) if (f.spec.enabled) state_.flows().set_enabled(f.idx, false);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu flows - click a tile to edit", flows.size());

    const float  em     = ImGui::GetFontSize();
    const ImVec2 avail  = ImGui::GetContentRegionAvail();
    const float  gap    = ImGui::GetStyle().ItemSpacing.x;
    const float  usable = avail.x - ImGui::GetStyle().ScrollbarSize;
    const std::size_t cols = std::clamp<std::size_t>(static_cast<std::size_t>((usable + gap) / (em * 11 + gap)), 1, 4);
    const float  tile_w = std::floor((usable - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    const float  tile_h = std::max(em * 7, tile_w * 0.62f);

    // a new flow that is not applied yet has a tile of its own
    const bool        pending_new = editor_.has_flow() && editor_.current_flow() < 0;
    const std::size_t n = flows.size() + (pending_new ? 1 : 0) + 1;

    std::optional<std::size_t> open, remove, duplicate;
    bool open_pending = false, add = false;
    ImGui::BeginChild("##flow_tiles", ImVec2(0, 0));
    for (std::size_t i = 0; i < n; ++i) {
        if (i % cols != 0) ImGui::SameLine(0, gap);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 p1(p0.x + tile_w, p0.y + tile_h);
        ImDrawList*  dl = ImGui::GetWindowDrawList();

        if (i == n - 1) {   // big "+"
            add = ImGui::InvisibleButton("##plus", ImVec2(tile_w, tile_h));
            const bool  hov = ImGui::IsItemHovered();
            const ImU32 col = hov ? IM_COL32(40, 150, 220, 255) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
            dl->AddRectFilled(p0, p1, hov ? IM_COL32(40, 150, 220, 40) : ImGui::GetColorU32(ImGuiCol_FrameBg, 0.5f), 6.0f);
            dl->AddRect(p0, p1, col, 6.0f, 0, 1.5f);
            const ImVec2 c((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
            const float  r = std::min(tile_w, tile_h) * 0.18f, w = std::max(4.0f, r * 0.18f);
            dl->AddRectFilled(ImVec2(c.x - r, c.y - w * 0.5f), ImVec2(c.x + r, c.y + w * 0.5f), col, w * 0.5f);
            dl->AddRectFilled(ImVec2(c.x - w * 0.5f, c.y - r), ImVec2(c.x + w * 0.5f, c.y + r), col, w * 0.5f);
            const ImVec2 ts = ImGui::CalcTextSize("new flow");
            dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y + r + em * 0.4f), col, "new flow");
            if (hov) ImGui::SetTooltip("New flow");
            continue;
        }

        const bool is_pending = i == flows.size();
        ImGui::PushID(static_cast<int>(i));
        ImGui::BeginChild("##tile", ImVec2(tile_w, tile_h), ImGuiChildFlags_Border,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        std::string err;
        bool        btn_hov = false;
        if (!is_pending) {
            // play / stop button at the top right of the tile
            const auto& f  = flows[i];
            const float bh = ImGui::GetFrameHeight(), bw = bh * 1.4f;
            const ImVec2 back = ImGui::GetCursorPos();
            ImGui::SetCursorPos(ImVec2(ImGui::GetWindowContentRegionMax().x - bw, back.y));
            ImGui::PushStyleColor(ImGuiCol_Button, f.spec.enabled ? ImVec4(0.55f, 0.15f, 0.12f, 0.85f)
                                                                  : ImVec4(0.12f, 0.45f, 0.18f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, f.spec.enabled ? ImVec4(0.75f, 0.20f, 0.15f, 1.0f)
                                                                         : ImVec4(0.15f, 0.62f, 0.25f, 1.0f));
            if (ImGui::Button("##run", ImVec2(bw, bh))) state_.flows().set_enabled(f.idx, !f.spec.enabled);
            ImGui::PopStyleColor(2);
            btn_hov = ImGui::IsItemHovered();
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const float  w = b.x - a.x, h = b.y - a.y;
            const ImU32  white = IM_COL32(255, 255, 255, 240);
            if (f.spec.enabled)   // stop: square
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x + w * 0.34f, a.y + h * 0.25f),
                                                          ImVec2(a.x + w * 0.66f, a.y + h * 0.75f), white, 1.5f);
            else                  // play: triangle
                ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(a.x + w * 0.36f, a.y + h * 0.22f),
                                                              ImVec2(a.x + w * 0.36f, a.y + h * 0.78f),
                                                              ImVec2(a.x + w * 0.70f, a.y + h * 0.5f), white);
            if (btn_hov) ImGui::SetTooltip(f.spec.enabled ? "Stop the flow" : "Run the flow");
            ImGui::SetCursorPos(back);
        }
        if (is_pending) {
            ImGui::TextUnformatted(editor_.flow_name().c_str());
            ImGui::TextColored(ImVec4(0.85f, 0.5f, 0.05f, 1.0f), "not applied");
        } else {
            const auto& f = flows[i];
            ImGui::TextUnformatted(f.spec.name.c_str());
            err = f.state->log.error();
            if (!err.empty() || !f.loaded) ImGui::TextColored(COL_ERROR, "error");
            else if (f.running)            ImGui::TextColored(COL_ACTIVE, "running");
            else                           ImGui::TextDisabled("stopped");
            ImGui::Separator();
            // the blocks, as many as fit
            const auto& nodes = f.spec.nodes;
            if (nodes.empty()) {
                ImGui::TextDisabled("no blocks");
            } else {
                const float line = ImGui::GetTextLineHeightWithSpacing();
                const int   fit  = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().y / line));
                const int   cnt  = static_cast<int>(nodes.size());
                const int   show = cnt > fit ? fit - 1 : cnt;
                for (int k = 0; k < show; ++k) {
                    const auto& nd    = nodes[static_cast<std::size_t>(k)];
                    const char* label = FlowEditorWindow::block_label(nd.type);
                    ImGui::TextDisabled("%s", label);
                    ImGui::SameLine();
                    if (nd.type == "can_in" || nd.type == "can_out" || nd.type == "udp_in" || nd.type == "udp_out")
                        ImGui::TextUnformatted(nd.msg.empty() ? "?" : nd.msg.c_str());
                    else if (nd.name != label)
                        ImGui::TextUnformatted(nd.name.c_str());
                    else
                        ImGui::NewLine();
                }
                if (show < cnt) ImGui::TextDisabled("+%d more", cnt - show);
            }
        }

        const bool hov = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                         !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        if (hov && !btn_hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (is_pending) open_pending = true;
            else open = flows[i].idx;
        }
        if (hov && !is_pending && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##tile_ctx");
        if (ImGui::BeginPopup("##tile_ctx")) {
            const auto& f = flows[i];
            if (ImGui::MenuItem("Open")) open = f.idx;
            if (ImGui::MenuItem(f.spec.enabled ? "Stop" : "Run")) state_.flows().set_enabled(f.idx, !f.spec.enabled);
            if (ImGui::MenuItem("Duplicate")) duplicate = f.idx;
            ImGui::Separator();
            if (ImGui::MenuItem("Delete")) remove = f.idx;
            ImGui::EndPopup();
        }
        if (hov && !btn_hov) {
            if (!err.empty()) ImGui::SetTooltip("%s", err.c_str());
            else ImGui::SetTooltip(is_pending ? "Open (not applied yet)" : "Open in the editor (right-click: run / stop, duplicate, delete)");
        }
        ImGui::EndChild();
        ImGui::PopID();
        const bool selected = !is_pending && editor_.current_flow() == static_cast<int>(flows[i].idx);
        if (hov || selected) dl->AddRect(p0, p1, IM_COL32(40, 150, 220, hov ? 220 : 130), 4.0f, 0, 2.0f);
    }
    ImGui::EndChild();

    if (open) {
        open_editor(open);
    } else if (open_pending) {
        open_editor(std::nullopt);
    } else if (add) {
        editor_.start_new_flow();
        open_editor(std::nullopt);
    }
    if (duplicate && *duplicate < flows.size()) {
        FlowSpec copy = flows[*duplicate].spec;
        copy.name += " copy";
        state_.flows().add(copy);
    }
    if (remove) {
        state_.flows().remove(*remove);
        editor_.flow_removed(*remove);
    }
    ImGui::End();
}
