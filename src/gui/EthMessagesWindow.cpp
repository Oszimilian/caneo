#include "EthMessagesWindow.hpp"

#include "AppState.hpp"
#include "GraphWindow.hpp"
#include "eth/EthRuntime.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <set>

namespace {

const ImVec4 COL_ERROR = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);

std::string lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string short_name(const std::string& full)
{
    const auto dot = full.rfind('.');
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

}   // namespace

void EthMessagesWindow::plot(const CtxSignal& s, std::optional<std::size_t> graph, int axis)
{
    const std::size_t idx = graph ? *graph : graphs_.add_graph();
    graphs_.add_signal(idx, eth::iface(s.stream), 0, s.message, s.field, 0.0, 0.0, axis);
    graphs_.visible = true;
}

void EthMessagesWindow::render_ctx_popup()
{
    if (open_ctx_) {
        ImGui::OpenPopup("##eth_sig_ctx");
        open_ctx_ = false;
    }
    if (!ImGui::BeginPopup("##eth_sig_ctx")) return;
    if (ctx_) {
        ImGui::Text("Signal: %s", ctx_->field.c_str());
        ImGui::TextDisabled("%s / %s", ctx_->stream.c_str(), ctx_->message.c_str());
        ImGui::Separator();
        const char* axes[] = {"Y1", "Y2", "Y3"};
        const auto  names  = graphs_.graph_names();
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (!ImGui::BeginMenu(names[i].c_str())) continue;
            for (int a = 0; a < 3; ++a)
                if (ImGui::MenuItem(axes[a])) plot(*ctx_, i, a);
            ImGui::EndMenu();
        }
        if (!names.empty()) ImGui::Separator();
        if (ImGui::BeginMenu("+ New Graph")) {
            for (int a = 0; a < 3; ++a)
                if (ImGui::MenuItem(axes[a])) plot(*ctx_, std::nullopt, a);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Copy name")) ImGui::SetClipboardText(ctx_->field.c_str());
    }
    ImGui::EndPopup();
}

void EthMessagesWindow::render()
{
    if (!ImGui::Begin(title(), &visible)) {
        ImGui::End();
        return;
    }
    auto* rt = state_.eth_runtime();
    if (!rt) {
        ImGui::TextDisabled("Ethernet is not available in this mode.");
        ImGui::End();
        return;
    }
    const auto snap = rt->snapshot();

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##search", "Search (stream, message, field)...", &search_);
    ImGui::Separator();
    const std::string q = lower(search_);

    if (snap.streams.empty()) {
        ImGui::TextWrapped("No streams. Set up UDP In -> Decode blocks (and Encode -> UDP Out for sending) in ETH > Settings.");
        ImGui::End();
        return;
    }

    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
                                      ImGuiTableFlags_BordersV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("eth_trace", 5, flags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Stream", ImGuiTableColumnFlags_WidthFixed, 90.f);
        ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch, 2.f);
        ImGui::TableSetupColumn("Bytes", ImGuiTableColumnFlags_WidthFixed, 45.f);
        ImGui::TableSetupColumn("\xce\x94 (ms)", ImGuiTableColumnFlags_WidthFixed, 80.f);   // Δ
        ImGui::TableSetupColumn("Signals", ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableHeadersRow();

        // a stream has one entry per message type of its file: show the types that were received / sent, a stream
        // without any traffic once
        std::set<std::string> active, placeholder;
        for (const auto& s : snap.streams)
            if (s.count) active.insert(s.name);
        for (const auto& s : snap.streams) {
            const bool idle = !active.contains(s.name);
            if (!s.count && (!idle || !placeholder.insert(s.name).second)) continue;
            const std::string msg = idle ? std::string("-") : short_name(s.message);
            // search: stream / message match shows all fields, otherwise only the matching fields
            const bool head_match = q.empty() || lower(s.name).find(q) != std::string::npos || lower(msg).find(q) != std::string::npos;
            std::vector<const DecodedSignal*> fields;
            for (const auto& f : s.signals)
                if (head_match || lower(f.name).find(q) != std::string::npos) fields.push_back(&f);
            if (!head_match && fields.empty()) continue;

            ImGui::PushID(s.name.c_str());
            ImGui::PushID(s.message.c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (s.errors) {
                ImGui::TextColored(COL_ERROR, "%s", s.name.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%llu error(s), last: %s", static_cast<unsigned long long>(s.errors), s.error.c_str());
            } else {
                ImGui::TextUnformatted(s.name.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s, %llu message(s), %.1f/s", s.tx ? "sent (flows)" : "received",
                                      static_cast<unsigned long long>(s.count), s.rate);
            }

            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%s%s", msg.c_str(), s.tx ? "  (TX)" : "");
            if (ImGui::IsItemHovered() && !s.text.empty()) {
                ImGui::BeginTooltip();
                ImGui::TextDisabled("%s", s.message.c_str());
                ImGui::TextUnformatted(s.text.c_str());
                ImGui::EndTooltip();
            }

            ImGui::TableSetColumnIndex(2);
            if (s.count) ImGui::Text("%zu", s.bytes);
            else         ImGui::TextDisabled("-");

            ImGui::TableSetColumnIndex(3);
            if (s.delta_ms >= 0.0) ImGui::Text("%6.1f", s.delta_ms);
            else                   ImGui::TextDisabled("---");

            ImGui::TableSetColumnIndex(4);
            if (fields.empty())
                ImGui::TextDisabled(s.count ? "(no numeric fields)" : s.tx ? "(nothing sent yet)" : "(nothing received yet)");
            for (std::size_t i = 0; i < fields.size(); ++i) {
                if (i > 0) {   // first field on the stream row, the others as sub-rows
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(4);
                    ImGui::Indent(12.f);
                }
                const auto& f   = *fields[i];
                const auto  lbl = std::format("{}: {:.6g}##{}", f.name, f.value, i);
                ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick);
                if (ImGui::IsItemHovered()) {
                    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                        ctx_      = CtxSignal{s.name, msg, f.name};
                        open_ctx_ = true;
                    }
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {   // quick plot: first graph, Y1
                        const auto names = graphs_.graph_names();
                        plot({s.name, msg, f.name}, names.empty() ? std::nullopt : std::optional<std::size_t>(0), 0);
                    }
                    ImGui::SetTooltip("Right-click: plot ...  Double-click: plot in the first graph");
                }
                if (i > 0) ImGui::Unindent(12.f);
            }
            ImGui::PopID();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    render_ctx_popup();
    ImGui::End();
}
