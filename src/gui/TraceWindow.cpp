#include "TraceWindow.hpp"

#include "compat/platform.hpp"
#include "socket/BusStatus.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>

// ─── helpers ──────────────────────────────────────────────────────────────────

static std::string to_lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

static bool matches(uint32_t id, const CanFrame& frame, const std::string& q) {
    if (q.empty()) return true;
    const std::string lq = to_lower(q);
    auto ci = [&](const std::string& s) {
        return to_lower(s).find(lq) != std::string::npos;
    };
    if (ci(std::format("0x{:03X}", id))) return true;
    if (ci(frame.msg_name()))             return true;
    for (const auto& sig : frame.decoded())
        if (ci(sig.name) || ci(sig.unit)) return true;
    return false;
}

namespace {
constexpr auto RECENT = std::chrono::seconds(10);   // an error stays red this long
const ImVec4   COL_BUS_ERROR = ImVec4(0.92f, 0.22f, 0.16f, 1.0f);

bool recent(const bus::Status& s)
{
    return s.last_time.time_since_epoch().count() != 0 && std::chrono::system_clock::now() - s.last_time < RECENT;
}
}   // namespace

// ─── TraceWindow ──────────────────────────────────────────────────────────────

TraceWindow::TraceWindow(std::string interface_name, GraphWindow& graph_window)
    : set_(std::move(interface_name)), graph_window_(&graph_window)
    , title_(std::format("Trace - {}", set_.interface()))
{}

void TraceWindow::update(const CanFrame& frame)
{
    if (frame.header().interface != set_.interface())
        return;
    std::lock_guard lock(mutex_);
    set_.update(frame);
}

const std::string& TraceWindow::interface_name() const { return set_.interface(); }

bool TraceWindow::bus_alarm() const
{
    const auto s = bus::get(set_.interface());
    return s && (s->problem() || recent(*s));
}

void TraceWindow::render_bus_footer()
{
    using namespace std::chrono;
    const auto st = bus::get(set_.interface());
    if (!st || !st->any()) return;
    const bus::Status& s = *st;
    const bool red = s.problem() || recent(s);

    std::string text;
    if (s.problem()) {
        std::string state = bus::state_text(s.state);
        std::ranges::transform(state, state.begin(), [](unsigned char c) { return std::toupper(c); });
        text = state;
    } else {
        text = "Bus errors";
    }
    if (s.error_frames > 0) text += std::format("  |  {} error frame(s)", s.error_frames);
    if (!s.last_error.empty()) {
        const auto age = duration_cast<seconds>(system_clock::now() - s.last_time).count();
        if (age < 60) {
            text += std::format("  |  last: {} ({} s ago)", s.last_error, age);
        } else {
            const std::tm tm = platform::local_time(system_clock::to_time_t(s.last_time));
            text += std::format("  |  last: {} at {:02}:{:02}:{:02}", s.last_error, tm.tm_hour, tm.tm_min, tm.tm_sec);
        }
    }
    if (s.tx_errors >= 0 || s.rx_errors >= 0)
        text += std::format("  |  TEC {} REC {}", std::max(s.tx_errors, 0), std::max(s.rx_errors, 0));

    // red bar over the full width while there is a problem, grey text afterwards
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float  h  = ImGui::GetFrameHeight();
    const float  w  = ImGui::GetContentRegionAvail().x;
    if (red) {
        ImGui::GetWindowDrawList()->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h),
                                                  ImGui::GetColorU32(ImVec4(COL_BUS_ERROR.x, COL_BUS_ERROR.y, COL_BUS_ERROR.z, 0.18f)),
                                                  ImGui::GetStyle().FrameRounding);
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p0.x + h * 0.5f, p0.y + h * 0.5f), h * 0.22f,
                                                    ImGui::GetColorU32(COL_BUS_ERROR));
    }
    ImGui::SetCursorScreenPos(ImVec2(p0.x + h, p0.y + ImGui::GetStyle().FramePadding.y));
    if (red) ImGui::TextColored(COL_BUS_ERROR, "%s", text.c_str());
    else     ImGui::TextDisabled("%s", text.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("error active = normal, warning = an error counter >= 96, passive >= 128, bus off = no longer on the bus\n"
                          "(Reset HW in the menu bar restarts the controller). Typical causes: wrong bit rate, missing\n"
                          "termination (120 Ohm at both ends), no other node acknowledging (no ACK), wiring.");
    const float bw = ImGui::CalcTextSize("Clear").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetCursorScreenPos(ImVec2(std::max(ImGui::GetItemRectMax().x + h, p0.x + w - bw), p0.y + ImGui::GetStyle().FramePadding.y));
    if (ImGui::SmallButton("Clear")) bus::clear_errors(set_.interface());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget the counted errors (the controller state stays)");
}

void TraceWindow::render()
{
    if (ImGui::Begin(title(), &visible))
        render_content();
    ImGui::End();
}

void TraceWindow::render_content()
{
    // Search bar
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##search", "Search (ID, name, signal, unit)...", search_buf_, sizeof(search_buf_));
    const std::string query(search_buf_);
    ImGui::Separator();

    constexpr ImGuiTableFlags table_flags =
        ImGuiTableFlags_ScrollY      |
        ImGuiTableFlags_RowBg        |
        ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_BordersV     |
        ImGuiTableFlags_Resizable    |
        ImGuiTableFlags_SizingStretchProp;

    // bus errors: one line at the bottom, the table above it
    const auto  bus_st   = bus::get(set_.interface());
    const float footer_h = bus_st && bus_st->any() ? ImGui::GetFrameHeightWithSpacing() : 0.0f;
    if (ImGui::BeginTable("trace", 5, table_flags, ImVec2(0.0f, -footer_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("ID",     ImGuiTableColumnFlags_WidthFixed,   80.f);
        ImGui::TableSetupColumn("Name",   ImGuiTableColumnFlags_WidthStretch, 2.f);
        ImGui::TableSetupColumn("DLC",    ImGuiTableColumnFlags_WidthFixed,   40.f);
        ImGui::TableSetupColumn("\xce\x94 (ms)", ImGuiTableColumnFlags_WidthFixed, 80.f); // Δ
        ImGui::TableSetupColumn("Signals / Raw", ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableHeadersRow();

        std::lock_guard lock(mutex_);
        for (const auto& [id, frame] : set_.frames()) {
            if (!matches(id, frame, query))
                continue;

            // ── frame row ──
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("0x%03X", id);

            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(frame.msg_name().c_str());

            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%u", frame.header().dlc);

            ImGui::TableSetColumnIndex(3);
            if (const auto d = set_.delta(id)) {
                const double ms = std::chrono::duration<double, std::milli>(*d).count();
                ImGui::Text("%6.1f", ms);
            } else {
                ImGui::TextDisabled("---");
            }

            ImGui::TableSetColumnIndex(4);
            if (frame.decoded().empty()) {
                // Raw hex bytes
                std::string raw;
                for (uint8_t b : frame.payload())
                    raw += std::format("{:02X} ", b);
                ImGui::TextDisabled("%s", raw.c_str());
            } else {
                // First signal on the frame row itself
                const auto& sigs = frame.decoded();
                const auto& s0   = sigs[0];
                const auto  lbl0 = std::format("{}: {:.2f} {}##{}_0", s0.name, s0.value, s0.unit, id);
                ImGui::Selectable(lbl0.c_str(), false, ImGuiSelectableFlags_AllowOverlap);
                if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                    ctx_signal_     = { id, frame.msg_name(), s0.name, s0.min_val, s0.max_val };
                    open_ctx_popup_ = true;
                }

                // Remaining signals as sub-rows
                for (size_t i = 1; i < sigs.size(); ++i) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(4);
                    ImGui::Indent(12.f);
                    const auto& s   = sigs[i];
                    const auto  lbl = std::format("{}: {:.2f} {}##{}_{}", s.name, s.value, s.unit, id, i);
                    ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_AllowOverlap);
                    if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                        ctx_signal_     = { id, frame.msg_name(), s.name, s.min_val, s.max_val };
                        open_ctx_popup_ = true;
                    }
                    ImGui::Unindent(12.f);
                }
            }
        }

        ImGui::EndTable();
    }
    if (footer_h > 0.0f) render_bus_footer();

    if (open_ctx_popup_) {
        ImGui::OpenPopup("##sig_ctx");
        open_ctx_popup_ = false;
    }

    if (ImGui::BeginPopup("##sig_ctx")) {
        if (ctx_signal_) {
            ImGui::Text("Signal: %s", ctx_signal_->signal_name.c_str());
            ImGui::Separator();
            const auto names = graph_window_->graph_names();
            for (size_t i = 0; i < names.size(); ++i) {
                if (ImGui::BeginMenu(names[i].c_str())) {
                    for (int a = 0; a < 3; ++a) {
                        const char* lbl[] = { "Y1", "Y2", "Y3" };
                        if (ImGui::MenuItem(lbl[a])) {
                            graph_window_->add_signal(i, set_.interface(),
                                                      ctx_signal_->msg_id,
                                                      ctx_signal_->msg_name,
                                                      ctx_signal_->signal_name,
                                                      ctx_signal_->y_min,
                                                      ctx_signal_->y_max, a);
                            ctx_signal_.reset();
                        }
                    }
                    ImGui::EndMenu();
                }
            }
            if (!names.empty())
                ImGui::Separator();
            if (ImGui::BeginMenu("+ New Graph")) {
                for (int a = 0; a < 3; ++a) {
                    const char* lbl[] = { "Y1", "Y2", "Y3" };
                    if (ImGui::MenuItem(lbl[a])) {
                        const size_t idx = graph_window_->add_graph();
                        graph_window_->add_signal(idx, set_.interface(),
                                                  ctx_signal_->msg_id,
                                                  ctx_signal_->msg_name,
                                                  ctx_signal_->signal_name,
                                                  ctx_signal_->y_min,
                                                  ctx_signal_->y_max, a);
                        ctx_signal_.reset();
                    }
                }
                ImGui::EndMenu();
            }
            if (ctx_signal_ && add_guard_cb_) {
                ImGui::Separator();
                if (ImGui::MenuItem("Add guard...")) {
                    add_guard_cb_(set_.interface(), ctx_signal_->msg_name, ctx_signal_->signal_name);
                    ctx_signal_.reset();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Watch this signal with a Lua script");
            }
        }
        ImGui::EndPopup();
    }
}
