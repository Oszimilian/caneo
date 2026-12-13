#include "SendWindow.hpp"

#include "flow/Flow.hpp"

#include <dbcppp/Network.h>
#include <algorithm>
#include <format>
#include <cctype>
#include <imgui.h>
#include <imgui_stdlib.h>

SendWindow::SendWindow(const std::vector<InterfaceConfig>& iface_configs, AppState& state)
    : state_(state)
{
    // every channel: raw frames always, DBC messages when a DBC is set
    for (const auto& cfg : iface_configs) {
        IfaceData d;
        d.name     = cfg.name;
        d.fd       = cfg.fd;
        d.raw.type = cfg.fd ? 2 : 0;
        if (!cfg.dbc.empty()) {
            try {
                d.model.emplace(expand_path(cfg.dbc).string());
            } catch (const std::exception& e) {
                error_ += std::format("{}: {}\n", cfg.name, e.what());
            }
        }
        ifaces_.push_back(std::move(d));
    }
}

void SendWindow::open_message(IfaceData& iface, int msg_idx)
{
    iface.open_msg = msg_idx;
    iface.open_raw = false;
    iface.values.clear();
    for (const auto& sig : iface.model->messages()[static_cast<std::size_t>(msg_idx)].signals)
        iface.values.push_back(sig.value);
}

bool SendWindow::render_header(const std::string& title)
{
    const float h = ImGui::GetFrameHeight(), bw = h * 1.3f;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(title.c_str());
    ImGui::SameLine();
    const float x = ImGui::GetWindowContentRegionMax().x - bw;
    if (ImGui::GetCursorPosX() < x) ImGui::SetCursorPosX(x);
    const bool clicked = ImGui::Button("##home", ImVec2(bw, h));
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const ImU32  c = ImGui::GetColorU32(ImGuiCol_Text);
    const float  w = b.x - a.x, hh = b.y - a.y;
    const ImVec2 roof[] = {ImVec2(a.x + w * 0.2f, a.y + hh * 0.5f), ImVec2(a.x + w * 0.5f, a.y + hh * 0.18f),
                           ImVec2(a.x + w * 0.8f, a.y + hh * 0.5f)};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddPolyline(roof, 3, c, 0, 2.0f);
    dl->AddRect(ImVec2(a.x + w * 0.3f, a.y + hh * 0.48f), ImVec2(a.x + w * 0.7f, a.y + hh * 0.82f), c, 0, 0, 2.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the list");
    ImGui::Separator();
    return clicked || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape) &&
                       !ImGui::GetIO().WantTextInput);
}

void SendWindow::render()
{
    if (!ImGui::Begin(title(), &visible)) {
        ImGui::End();
        return;
    }

    if (!error_.empty())
        ImGui::TextColored(ImVec4(0.85f, 0.2f, 0.1f, 1.0f), "%s", error_.c_str());

    if (ifaces_.empty()) {
        ImGui::TextDisabled("No channels configured (Settings > Channels).");
        ImGui::End();
        return;
    }

    if (ImGui::BeginTabBar("##send_ifaces")) {
        for (int i = 0; i < (int)ifaces_.size(); ++i) {
            auto& iface = ifaces_[i];
            if (!ImGui::BeginTabItem(iface.name.c_str()))
                continue;
            ImGui::PushID(i);
            // the list; a click replaces it with the raw editor / the message (home button -> list)
            if (iface.open_raw) {
                if (render_header(std::format("Raw frame on {}", iface.name))) iface.open_raw = false;
                else render_raw(iface);
            } else if (iface.open_msg >= 0 && iface.model &&
                       iface.open_msg < static_cast<int>(iface.model->messages().size())) {
                const auto& m = iface.model->messages()[static_cast<std::size_t>(iface.open_msg)];
                if (render_header(std::format("{} (0x{:03X}) on {}", m.name, m.id, iface.name))) iface.open_msg = -1;
                else render_message(iface);
            } else {
                iface.open_msg = -1;
                render_list(i, iface);
            }
            ImGui::PopID();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
}

namespace {

// "11 22 aa" / "1122AA" / "11,22" -> bytes; nullopt on a non-hex character or an odd digit count
std::optional<std::vector<uint8_t>> parse_hex_bytes(const std::string& s)
{
    std::string digits;
    for (const char c : s) {
        if (std::isxdigit(static_cast<unsigned char>(c))) digits += c;
        else if (c != ' ' && c != ',' && c != ':' && c != '-' && c != '\t') return std::nullopt;
    }
    if (digits.size() % 2) return std::nullopt;
    std::vector<uint8_t> out;
    for (std::size_t i = 0; i < digits.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoul(digits.substr(i, 2), nullptr, 16)));
    return out;
}

std::size_t fd_length(std::size_t n)
{
    constexpr std::size_t LENS[] = {12, 16, 20, 24, 32, 48, 64};
    if (n <= 8) return n;
    for (auto l : LENS)
        if (n <= l) return l;
    return 64;
}

const ImVec4 COL_ERR = ImVec4(0.85f, 0.2f, 0.1f, 1.0f);

}   // namespace

void SendWindow::render_raw(IfaceData& iface)
{
    auto& r = iface.raw;
    const float em = ImGui::GetFontSize();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("ID 0x");
    ImGui::SameLine(0, 2);
    ImGui::SetNextItemWidth(em * 6);
    ImGui::InputText("##rawid", &r.id, ImGuiInputTextFlags_CharsHexadecimal);
    ImGui::SameLine();
    ImGui::Checkbox("29-bit", &r.ext);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Extended identifier (IDs above 0x7FF are always sent as 29-bit)");
    ImGui::SameLine();
    const char* types[] = {"CAN 2.0", "CAN FD", "CAN FD + BRS"};
    ImGui::SetNextItemWidth(em * 8);
    ImGui::Combo("##rawtype", &r.type, types, 3);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("CAN 2.0: up to 8 bytes. CAN FD: up to 64 bytes (needs a channel in CAN FD mode);\n"
                          "BRS = data phase at the data bit rate.%s", iface.fd ? "" : "\nThis channel is not configured for CAN FD.");

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##rawdata", "data bytes in hex, e.g. 01 02 0A FF", &r.data,
                             ImGuiInputTextFlags_CharsUppercase);

    // validate
    std::string problem;
    uint64_t    id = 0;
    try {
        if (r.id.empty()) throw std::invalid_argument("");
        id = std::stoull(r.id, nullptr, 16);
    } catch (...) {
        problem = "ID is not a hex number";
    }
    const uint64_t max_id = r.ext ? 0x1FFFFFFF : 0x7FF;
    if (problem.empty() && id > 0x1FFFFFFF) problem = "ID larger than 0x1FFFFFFF";
    else if (problem.empty() && id > max_id) r.ext = true;   // does not fit 11 bit: 29-bit
    const auto bytes = parse_hex_bytes(r.data);
    const bool fd = r.type > 0;
    if (!bytes) problem = "data: hex bytes only (two digits each)";
    else if (!fd && bytes->size() > 8) problem = std::format("CAN 2.0 carries at most 8 bytes ({} given) - choose CAN FD", bytes->size());
    else if (fd && bytes->size() > 64) problem = std::format("CAN FD carries at most 64 bytes ({} given)", bytes->size());

    ImGui::BeginDisabled(!problem.empty());
    const bool send = ImGui::Button("Send", ImVec2(em * 5, 0));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!problem.empty()) {
        ImGui::TextColored(COL_ERR, "%s", problem.c_str());
    } else {
        const std::size_t n = bytes->size(), len = fd ? fd_length(n) : n;
        ImGui::TextDisabled("%s, %s ID, %zu byte%s%s", types[r.type], r.ext ? "29-bit" : "11-bit", n, n == 1 ? "" : "s",
                            len != n ? std::format(" (padded to {} with 00)", len).c_str() : "");
    }
    if (send && problem.empty()) {
        state_.send_raw(iface.name, id | (r.ext ? 0x80000000ull : 0), *bytes, fd, r.type == 2);
        std::string hex;
        for (const uint8_t b : *bytes) hex += std::format("{:02X} ", b);
        std::string entry = std::format("{}  {}  {}", r.ext ? std::format("{:08X}", id) : std::format("{:03X}", id),
                                        types[r.type], hex);
        std::erase(r.history, entry);
        r.history.insert(r.history.begin(), std::move(entry));
        if (r.history.size() > 10) r.history.pop_back();
        info_ = std::format("Sent 0x{:X} on {}", id, iface.name);
    }

    if (!r.history.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("Sent (click = load into the editor):");
        for (std::size_t k = 0; k < r.history.size(); ++k) {
            if (ImGui::Selectable(std::format("{}##h{}", r.history[k], k).c_str())) {
                // "ID  TYPE  DATA"
                const auto& h = r.history[k];
                const auto  a = h.find("  "), b = h.find("  ", a + 2);
                r.id  = h.substr(0, a);
                r.ext = r.id.size() > 3;
                const std::string t = h.substr(a + 2, b - a - 2);
                for (int ti = 0; ti < 3; ++ti) if (t == types[ti]) r.type = ti;
                r.data = h.substr(b + 2);
            }
        }
    }
    if (!info_.empty()) ImGui::TextDisabled("%s", info_.c_str());
    ImGui::Separator();
}

void SendWindow::render_list(int i, IfaceData& iface)
{
    constexpr ImGuiTableFlags tflags =
        ImGuiTableFlags_ScrollY      |
        ImGuiTableFlags_RowBg        |
        ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_BordersV     |
        ImGuiTableFlags_Resizable    |
        ImGuiTableFlags_SizingStretchProp;

    if (ImGui::BeginTable("##msgs", 3, tflags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("ID",   ImGuiTableColumnFlags_WidthFixed,   80.f);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableSetupColumn("DLC",  ImGuiTableColumnFlags_WidthFixed,   40.f);
        ImGui::TableHeadersRow();

        // first row: raw frame (any ID, no DBC needed)
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (ImGui::Selectable(std::format("raw##raw{}", i).c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
            iface.open_raw = true;
            iface.open_msg = -1;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Any ID and data bytes, CAN 2.0 / CAN FD");
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted("Raw frame");
        ImGui::SameLine();
        ImGui::TextDisabled(iface.fd ? "(CAN 2.0 / FD)" : "(CAN 2.0)");
        ImGui::TableSetColumnIndex(2);
        ImGui::TextDisabled("-");

        if (iface.model) {
            const auto& msgs = iface.model->messages();
            for (int j = 0; j < (int)msgs.size(); ++j) {
                const auto& msg = msgs[j];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const auto sel_id = std::format("0x{:03X}##{}_{}", msg.id, i, j);
                if (ImGui::Selectable(sel_id.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
                    open_message(iface, j);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(msg.name.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%zu", msg.dlc);
            }
        }
        ImGui::EndTable();
    }
    if (!iface.model) ImGui::TextDisabled("No DBC on this channel - raw frames only.");
}

void SendWindow::render_message(IfaceData& iface)
{
    const auto& msgs = iface.model->messages();
    const auto& msg  = msgs[static_cast<std::size_t>(iface.open_msg)];
    auto&       editing_values_ = iface.values;

    constexpr ImGuiTableFlags tflags =
        ImGuiTableFlags_RowBg        |
        ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_BordersV     |
        ImGuiTableFlags_Resizable    |
        ImGuiTableFlags_SizingStretchProp;

    if (ImGui::BeginTable("##sigs", 3, tflags)) {
        ImGui::TableSetupColumn("Signal", ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableSetupColumn("Value",  ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableSetupColumn("Unit",   ImGuiTableColumnFlags_WidthFixed,   60.f);
        ImGui::TableHeadersRow();

        for (int k = 0; k < (int)msg.signals.size(); ++k) {
            const auto& sig = msg.signals[k];
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(sig.name.c_str());

            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.f);
            const auto input_id = std::format("##{}", k);
            if (sig.min_val < sig.max_val) {
                const float speed = (float)((sig.max_val - sig.min_val) / 200.0);
                ImGui::DragScalar(input_id.c_str(), ImGuiDataType_Double,
                                  &editing_values_[k], speed,
                                  &sig.min_val, &sig.max_val, "%.2f");
            } else {
                ImGui::InputDouble(input_id.c_str(), &editing_values_[k],
                                   0.0, 0.0, "%.2f");
            }

            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(sig.unit.c_str());
        }
        ImGui::EndTable();
    }

    ImGui::Separator();

    if (ImGui::Button("Send once")) {
        try {
            state_.send(iface.name, msg.id, iface.model->encode_values(static_cast<std::size_t>(iface.open_msg), editing_values_));
            info_  = std::format("Sent {} on {}", msg.name, iface.name);
            error_.clear();
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Sends the frame once with the values above");

    ImGui::SameLine();
    if (ImGui::Button("Periodic as flow")) {
        // CAN Out block with the values as constants; waveforms etc. are built in the flow editor
        FlowSpec f;
        f.name    = std::format("Send: {}", msg.name);
        f.step_ms = 10;
        FlowNodeSpec n;
        n.id        = 1;
        n.type      = "can_out";
        n.name      = "CAN Out";
        n.interface = iface.name;
        n.msg       = msg.name;
        n.period_ms = std::max(1, std::atoi(period_buf_));
        for (int k = 0; k < (int)msg.signals.size(); ++k) {
            n.signals.push_back(msg.signals[k].name);
            n.sig_values.push_back(editing_values_[k]);
        }
        f.nodes.push_back(std::move(n));
        state_.flows().add(f);
        info_ = std::format("Flow '{}' created (see Flows)", f.name);
        error_.clear();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Creates a flow with a CAN Out block that sends this message periodically");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.f);
    ImGui::InputText("ms##period", period_buf_, sizeof(period_buf_), ImGuiInputTextFlags_CharsDecimal);

    if (!error_.empty())
        ImGui::TextColored(ImVec4(0.85f, 0.2f, 0.1f, 1.0f), "%s", error_.c_str());
    else if (!info_.empty())
        ImGui::TextDisabled("%s", info_.c_str());
}
