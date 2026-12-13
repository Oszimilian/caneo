#include "GraphWindow.hpp"
#include "SvgPlot.hpp"
#include "SvgViewer.hpp"
#include "compat/platform.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>
#include <tuple>
#include <imgui.h>
#include <implot.h>

// ─── RingBuffer ─────────────────────────────────────────────────────────────

void GraphWindow::RingBuffer::push(double t, double v)
{
    if (xs.size() < CAPACITY) {
        xs.push_back(t);
        ys.push_back(v);
    } else {
        xs[head] = t;
        ys[head] = v;
        head = (head + 1) % CAPACITY;
    }
}

size_t GraphWindow::RingBuffer::lower_bound(double t) const
{
    size_t lo = 0, hi = size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (x(mid) < t) lo = mid + 1;
        else            hi = mid;
    }
    return lo;
}

// ─── data input ─────────────────────────────────────────────────────────────

GraphWindow::GraphWindow(std::string title)
    : title_(std::move(title)), start_(std::chrono::system_clock::now())
{}

void GraphWindow::update(const CanFrame& frame)
{
    const double t = std::chrono::duration<double>(
        frame.timestamp() - start_).count();

    std::lock_guard lock(mutex_);
    for (auto& tab : graphs_) {
        for (auto& s : tab.series) {
            if (s.interface != frame.header().interface ||
                s.msg_id    != frame.header().id)
                continue;
            // ETH streams carry several message types (all with id 0): the type has to match too
            if (s.interface.starts_with("eth/") && s.msg_name != frame.msg_name())
                continue;
            for (const auto& sig : frame.decoded()) {
                if (sig.name == s.signal_name) {
                    s.data.push(t, sig.value);
                    break;
                }
            }
        }
    }
}

void GraphWindow::push_value(const std::string& interface,
                             const std::string& signal_name,
                             double             value)
{
    const double t = std::chrono::duration<double>(
        std::chrono::system_clock::now() - start_).count();

    std::lock_guard lock(mutex_);
    for (auto& tab : graphs_) {
        for (auto& s : tab.series) {
            if (s.interface   == interface   &&
                s.msg_id      == 0           &&
                s.signal_name == signal_name)
            {
                s.data.push(t, value);
                break;
            }
        }
    }
}

// ─── graph management ───────────────────────────────────────────────────────

size_t GraphWindow::add_graph(std::string name, double window_s, bool auto_y)
{
    std::lock_guard lock(mutex_);
    return add_graph_unlocked(std::move(name), window_s, auto_y);
}

size_t GraphWindow::add_graph_unlocked(std::string name, double window_s, bool auto_y)
{
    if (name.empty())
        name = std::format("Graph {}", graphs_.size() + 1);
    GraphTab tab;
    tab.name          = std::move(name);
    tab.x_range       = std::clamp(window_s, 0.1, 7200.0);
    tab.default_range = tab.x_range;
    tab.auto_y        = auto_y;
    graphs_.push_back(std::move(tab));
    return graphs_.size() - 1;
}

void GraphWindow::add_signal(size_t             graph_idx,
                             const std::string& interface,
                             uint32_t           msg_id,
                             const std::string& msg_name,
                             const std::string& signal_name,
                             double             y_min,
                             double             y_max,
                             int                y_axis,
                             std::optional<double> cfg_y_min,
                             std::optional<double> cfg_y_max)
{
    std::lock_guard lock(mutex_);
    if (graph_idx >= graphs_.size())
        return;
    auto& tab = graphs_[graph_idx];
    for (const auto& s : tab.series)
        if (s.interface   == interface &&
            s.msg_name    == msg_name  &&
            s.signal_name == signal_name)
            return;  // already present

    SignalSeries s;
    s.interface   = interface;
    s.msg_id      = msg_id;
    s.msg_name    = msg_name;
    s.signal_name = signal_name;
    s.label       = msg_name.empty() ? signal_name : msg_name + "/" + signal_name;
    s.y_min       = cfg_y_min.value_or(y_min);
    s.y_max       = cfg_y_max.value_or(y_max);
    s.y_axis      = std::clamp(y_axis, 0, 2);
    s.cfg_y_min   = cfg_y_min;
    s.cfg_y_max   = cfg_y_max;
    tab.series.push_back(std::move(s));
    tab.init_y = true;
}

std::vector<std::string> GraphWindow::graph_names() const
{
    std::lock_guard lock(mutex_);
    std::vector<std::string> names;
    names.reserve(graphs_.size());
    for (const auto& g : graphs_)
        names.push_back(g.name);
    return names;
}

void GraphWindow::clear()
{
    std::lock_guard lock(mutex_);
    graphs_.clear();
    pending_series_ctx_.reset();
}

std::vector<GraphConfig> GraphWindow::export_config() const
{
    std::lock_guard lock(mutex_);
    std::vector<GraphConfig> out;
    for (const auto& tab : graphs_) {
        GraphConfig gc;
        gc.name     = tab.name;
        gc.window_s = tab.default_range;
        gc.auto_y   = tab.auto_y;
        for (const auto& s : tab.series) {
            GraphSignalConfig sc;
            sc.interface = s.interface;
            sc.msg       = s.msg_name;
            sc.signal    = s.signal_name;
            sc.y_axis    = s.y_axis;
            sc.y_min     = s.cfg_y_min;
            sc.y_max     = s.cfg_y_max;
            gc.signals.push_back(std::move(sc));
        }
        out.push_back(std::move(gc));
    }
    return out;
}

// ─── view helpers ───────────────────────────────────────────────────────────

void GraphWindow::reset_view(GraphTab& tab)
{
    tab.follow  = true;
    tab.auto_y  = true;
    tab.x_range = tab.default_range;
}

void GraphWindow::undo_view(GraphTab& tab)
{
    if (tab.undo.empty()) return;
    const View v = tab.undo.back();
    tab.undo.pop_back();
    tab.follow = v.follow;
    tab.auto_y = v.auto_y;
    if (v.follow) return;
    tab.set_x = std::make_pair(v.x0, v.x1);
    if (!v.auto_y)
        for (int a = 0; a < 3; ++a) tab.set_y[static_cast<std::size_t>(a)] = v.y[static_cast<std::size_t>(a)];
}

std::string GraphWindow::export_svg(const GraphTab& tab, const std::filesystem::path& path) const
{
    SvgPanel panel;
    panel.x0 = tab.view_x0;
    panel.x1 = tab.view_x1;
    panel.y  = tab.view_y;
    for (const auto& s : tab.series) {
        panel.has_y[static_cast<std::size_t>(std::clamp(s.y_axis, 0, 2))] = true;
        SvgSeries out;
        out.label = s.label;
        out.color = s.color;
        out.axis  = s.y_axis;
        if (!s.data.empty()) {   // visible range + one sample on each side
            size_t i0 = s.data.lower_bound(tab.view_x0), i1 = s.data.lower_bound(tab.view_x1);
            if (i0 > 0) --i0;
            if (i1 < s.data.size()) ++i1;
            out.x.reserve(i1 - i0);
            out.y.reserve(i1 - i0);
            for (size_t i = i0; i < i1; ++i) {
                out.x.push_back(s.data.x(i));
                out.y.push_back(s.data.y(i));
            }
        }
        panel.series.push_back(std::move(out));
    }
    return write_svg(path, svg_plot(tab.name, "Time (s)", {panel}));
}

void GraphWindow::fit_all(GraphTab& tab)
{
    double lo = std::numeric_limits<double>::max();
    double hi = std::numeric_limits<double>::lowest();
    for (const auto& s : tab.series) {
        if (s.data.empty()) continue;
        lo = std::min(lo, s.data.x(0));
        hi = std::max(hi, s.data.x(s.data.size() - 1));
    }
    if (lo > hi) return;
    if (hi - lo < 1e-3) { lo -= 0.5; hi += 0.5; }
    tab.follow = false;
    tab.set_x  = std::make_pair(lo, hi);
    tab.fit_y  = true;
}

// Copies the samples of s inside [x0, x1] into s.px/s.py. Long ranges are
// reduced to min/max per pixel column, which keeps peaks visible and the
// rendering cost independent of the sample rate.
// Extends y_lo/y_hi by the visible values.
static void decimate(const auto& data, double x0, double x1, int buckets,
                     std::vector<double>& px, std::vector<double>& py,
                     double& y_lo, double& y_hi)
{
    px.clear();
    py.clear();
    if (data.empty() || x1 <= x0)
        return;

    // One sample beyond each edge so lines run to the plot border.
    size_t i0 = data.lower_bound(x0);
    size_t i1 = data.lower_bound(x1);
    if (i0 > 0) --i0;
    if (i1 < data.size()) ++i1;
    if (i0 >= i1)
        return;

    auto track = [&](double x, double y) {
        if (x >= x0 && x <= x1) {
            y_lo = std::min(y_lo, y);
            y_hi = std::max(y_hi, y);
        }
    };

    const size_t n = i1 - i0;
    if (n <= static_cast<size_t>(buckets) * 2) {
        px.reserve(n);
        py.reserve(n);
        for (size_t i = i0; i < i1; ++i) {
            px.push_back(data.x(i));
            py.push_back(data.y(i));
            track(data.x(i), data.y(i));
        }
        // Nothing inside the window (sparse signal): still scale to the
        // neighbouring samples so the line is visible.
        if (y_lo > y_hi)
            for (size_t k = 0; k < py.size(); ++k) {
                y_lo = std::min(y_lo, py[k]);
                y_hi = std::max(y_hi, py[k]);
            }
        return;
    }

    const double width = (x1 - x0) / buckets;
    px.reserve(buckets * 2 + 2);
    py.reserve(buckets * 2 + 2);
    size_t i = i0;
    while (i < i1) {
        const double bucket_end = x0 + (std::floor((data.x(i) - x0) / width) + 1.0) * width;
        size_t i_min = i, i_max = i;
        size_t j = i;
        for (; j < i1 && data.x(j) < bucket_end; ++j) {
            if (data.y(j) < data.y(i_min)) i_min = j;
            if (data.y(j) > data.y(i_max)) i_max = j;
        }
        if (j == i) ++j;  // guard against NaN timestamps
        const size_t a = std::min(i_min, i_max);
        const size_t b = std::max(i_min, i_max);
        px.push_back(data.x(a)); py.push_back(data.y(a)); track(data.x(a), data.y(a));
        if (b != a) {
            px.push_back(data.x(b)); py.push_back(data.y(b)); track(data.x(b), data.y(b));
        }
        i = j;
    }
}

// ─── rendering ──────────────────────────────────────────────────────────────

static const std::array<std::pair<const char*, double>, 10> WINDOW_PRESETS = {{
    {"1 s", 1}, {"2 s", 2}, {"5 s", 5}, {"10 s", 10}, {"30 s", 30},
    {"1 min", 60}, {"2 min", 120}, {"5 min", 300}, {"10 min", 600}, {"30 min", 1800},
}};

static std::string format_window(double s)
{
    if (s >= 60.0) return std::format("{:.3g} min", s / 60.0);
    return std::format("{:.3g} s", s);
}

void GraphWindow::render_toolbar(GraphTab& tab)
{
    // Follow / pause toggle, colored so the state is obvious at a glance.
    const ImVec4 follow_col = tab.follow ? ImVec4(0.20f, 0.60f, 0.25f, 1.0f)
                                         : ImVec4(0.80f, 0.50f, 0.10f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Button,        follow_col);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(follow_col.x + 0.1f, follow_col.y + 0.1f, follow_col.z + 0.1f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  follow_col);
    ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(1, 1, 1, 1));
    if (ImGui::Button(tab.follow ? "Live" : "Paused", ImVec2(ImGui::GetFontSize() * 5.0f, 0)))
        tab.follow = !tab.follow;
    ImGui::PopStyleColor(4);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(tab.follow ? "Following the newest data - click to pause"
                                     : "View is frozen - click to follow the newest data again");

    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    const std::string current = format_window(tab.x_range);
    if (ImGui::BeginCombo("##window", current.c_str())) {
        for (const auto& [label, secs] : WINDOW_PRESETS) {
            if (ImGui::Selectable(label, std::abs(tab.x_range - secs) < 1e-9)) {
                tab.x_range = secs;
                tab.follow  = true;
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Visible time window (also: mouse wheel in the plot)");

    ImGui::SameLine();
    ImGui::Checkbox("Auto Y", &tab.auto_y);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Scale the Y axes to the visible data.\n"
                          "Zooming/dragging a Y axis switches to manual.");

    ImGui::SameLine();
    if (ImGui::Button("Fit"))
        fit_all(tab);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Show all recorded data  [Space]");

    ImGui::SameLine();
    if (ImGui::Button("Default"))
        reset_view(tab);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Back to the default view: live, %s window, Auto Y\n(also: double-click the plot)",
                          format_window(tab.default_range).c_str());

    ImGui::SameLine();
    if (ImGui::Button("Clear"))
        for (auto& s : tab.series) s.data.clear();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Discard the recorded samples of this graph");

    ImGui::SameLine();
    if (ImGui::Button("SVG"))
        svg_request_ = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Export the graph as shown (visible time range and Y axes) as an SVG picture");

    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "Mouse wheel        zoom time window\n"
            "Left drag          pan (pauses)\n"
            "Right drag         zoom rectangle (narrow: Y only, flat: X only; pauses)\n"
            "Ctrl+Z / Backspace undo the last zoom / Space\n"
            "Space              zoom out to all recorded data\n"
            "Middle click       plot menu\n"
            "Wheel on Y axis    zoom Y (switches Auto Y off)\n"
            "Double-click       default view\n"
            "Right-click legend change axis / remove signal\n"
            "Right-click tab    rename / delete graph");

    if (!svg_status_.empty() && std::chrono::steady_clock::now() < svg_status_until_) {
        ImGui::SameLine();
        if (svg_error_) ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.2f, 1.0f), "%s", svg_status_.c_str());
        else            ImGui::TextDisabled("%s", svg_status_.c_str());
    }

    size_t unresolved = 0;
    for (const auto& s : tab.series)
        if (s.msg_id == UNRESOLVED) ++unresolved;
    if (unresolved > 0) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.85f, 0.45f, 0.1f, 1.0f), "%zu signal(s) not found in DBC", unresolved);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            for (const auto& s : tab.series)
                if (s.msg_id == UNRESOLVED)
                    ImGui::Text("%s: %s", s.interface.empty() ? "?" : s.interface.c_str(), s.label.c_str());
            ImGui::EndTooltip();
        }
    }
}

void GraphWindow::render_plot(size_t ti, GraphTab& tab, bool inputs)
{
    ImGuiIO& io = ImGui::GetIO();

    // ── X range for this frame ──
    double t_max = 0.0;
    bool   any   = false;
    for (const auto& s : tab.series)
        if (!s.data.empty()) {
            t_max = any ? std::max(t_max, s.data.x(s.data.size() - 1)) : s.data.x(s.data.size() - 1);
            any   = true;
        }

    double x0 = tab.view_x0, x1 = tab.view_x1;
    if (tab.set_x) {
        std::tie(x0, x1) = *tab.set_x;
    } else if (tab.follow) {
        // Until the window is full, keep t=0 at the left edge.
        x1 = std::max(t_max, tab.x_range);
        x0 = x1 - tab.x_range;
    }

    // ── decimate visible data, collect Y ranges per axis ──
    const int buckets = std::max(64, static_cast<int>(ImGui::GetContentRegionAvail().x));
    std::array<double, 3> y_lo, y_hi;
    y_lo.fill(std::numeric_limits<double>::max());
    y_hi.fill(std::numeric_limits<double>::lowest());
    bool has_y[3] = { true, false, false };
    for (auto& s : tab.series) {
        has_y[s.y_axis] = true;
        decimate(s.data, x0, x1, buckets, s.px, s.py, y_lo[s.y_axis], y_hi[s.y_axis]);
    }

    // While following, the mouse wheel inside the plot changes the time
    // window instead of letting ImPlot zoom both axes.
    const ImVec2 mouse = io.MousePos;
    const bool   wheel_in_plot = inputs && tab.follow && io.MouseWheel != 0.0f &&
                                 ImGui::IsWindowHovered() &&
                                 mouse.x >= tab.plot_rect[0] && mouse.y >= tab.plot_rect[1] &&
                                 mouse.x <= tab.plot_rect[2] && mouse.y <= tab.plot_rect[3];
    float saved_wheel = 0.0f;
    if (wheel_in_plot) {
        tab.x_range = std::clamp(tab.x_range * std::pow(0.85, static_cast<double>(io.MouseWheel)), 0.1, 7200.0);
        saved_wheel   = io.MouseWheel;
        io.MouseWheel = 0.0f;
    }

    const std::string plot_id = std::format("##plot{}", ti);
    if (ImPlot::BeginPlot(plot_id.c_str(), ImVec2(-1, -1), ImPlotFlags_NoTitle | (inputs ? 0 : ImPlotFlags_NoInputs))) {
        ImPlot::SetupAxes("Time (s)", nullptr);
        if (has_y[1]) ImPlot::SetupAxis(ImAxis_Y2, nullptr, ImPlotAxisFlags_AuxDefault);
        if (has_y[2]) ImPlot::SetupAxis(ImAxis_Y3, nullptr, ImPlotAxisFlags_AuxDefault);
        ImPlot::SetupLegend(ImPlotLocation_NorthWest);

        if (tab.follow || tab.set_x)
            ImPlot::SetupAxisLimits(ImAxis_X1, x0, x1, ImGuiCond_Always);
        tab.set_x.reset();

        for (int a = 0; a < 3; ++a) {
            if (!has_y[a]) continue;
            const ImAxis axis = ImAxis_Y1 + a;
            if (auto& sy = tab.set_y[static_cast<std::size_t>(a)]) {   // zoom rectangle / undo
                ImPlot::SetupAxisLimits(axis, sy->first, sy->second, ImGuiCond_Always);
                sy.reset();
            } else if (tab.auto_y || tab.fit_y) {
                double lo = y_lo[a], hi = y_hi[a];
                if (lo > hi) continue;                 // no data on this axis
                const double span = hi - lo;
                const double pad  = span > 0.0 ? span * 0.06 : std::max(std::abs(hi) * 0.1, 1.0);
                ImPlot::SetupAxisLimits(axis, lo - pad, hi + pad, ImGuiCond_Always);
            } else if (tab.init_y) {
                // Manual mode: start from the DBC ranges.
                double lo = std::numeric_limits<double>::max();
                double hi = std::numeric_limits<double>::lowest();
                for (const auto& s : tab.series) {
                    if (s.y_axis != a || (s.y_min == 0.0 && s.y_max == 0.0)) continue;
                    lo = std::min(lo, s.y_min);
                    hi = std::max(hi, s.y_max);
                }
                if (lo < hi)
                    ImPlot::SetupAxisLimits(axis, lo, hi, ImGuiCond_Always);
            }
        }
        tab.init_y = false;
        tab.fit_y  = false;

        // ── interaction ──
        if (inputs && ImPlot::IsPlotHovered() && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                                        ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
            tab.drag_in_plot = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
            tab.drag_in_plot = false;
        if (tab.drag_in_plot && (ImGui::IsMouseDragging(ImGuiMouseButton_Left) ||
                                 ImGui::IsMouseDragging(ImGuiMouseButton_Right)))
            tab.follow = false;

        if (ImPlot::IsPlotHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            reset_view(tab);

        // Right-drag zoom rectangle (like the Debug plots): narrow = Y only, flat = X only, else both; pauses
        if (inputs)
            if (const auto r = zoom_rect_.update(static_cast<int>(ti))) {
                tab.undo.push_back(View{tab.follow, tab.auto_y, tab.view_x0, tab.view_x1, tab.view_y});
                if (tab.undo.size() > 50) tab.undo.erase(tab.undo.begin());
                tab.follow = false;
                const ImPlotRect lim = ImPlot::GetPlotLimits(ImAxis_X1, ImAxis_Y1);
                if (r->x) {
                    const double xa = ImPlot::PixelsToPlot(r->a, ImAxis_X1, ImAxis_Y1).x;
                    const double xb = ImPlot::PixelsToPlot(r->b, ImAxis_X1, ImAxis_Y1).x;
                    tab.set_x = std::make_pair(std::min(xa, xb), std::max(xa, xb));
                } else {
                    tab.set_x = std::make_pair(lim.X.Min, lim.X.Max);
                }
                if (r->y) {
                    tab.auto_y = false;
                    for (int a = 0; a < 3; ++a) {
                        if (!has_y[a]) continue;
                        const double ya = ImPlot::PixelsToPlot(r->a, ImAxis_X1, ImAxis_Y1 + a).y;
                        const double yb = ImPlot::PixelsToPlot(r->b, ImAxis_X1, ImAxis_Y1 + a).y;
                        tab.set_y[static_cast<std::size_t>(a)] = std::make_pair(std::min(ya, yb), std::max(ya, yb));
                    }
                }
            }
        if (inputs && ImPlot::IsPlotHovered() && !io.WantTextInput &&
            (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
            undo_view(tab);
        // Space = zoom out to everything recorded (like Space in the Debug plots); stays paused
        if (inputs && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !io.WantTextInput &&
            !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            tab.undo.push_back(View{tab.follow, tab.auto_y, tab.view_x0, tab.view_x1, tab.view_y});
            fit_all(tab);
        }

        if (tab.follow && ImPlot::IsAxisHovered(ImAxis_X1) && io.MouseWheel != 0.0f)
            tab.x_range = std::clamp(tab.x_range * std::pow(0.85, static_cast<double>(io.MouseWheel)), 0.1, 7200.0);

        for (int a = 0; a < 3; ++a) {
            if (!has_y[a]) continue;
            if (ImPlot::IsAxisHovered(ImAxis_Y1 + a) &&
                (saved_wheel != 0.0f || io.MouseWheel != 0.0f || ImGui::IsMouseDragging(ImGuiMouseButton_Left)))
                tab.auto_y = false;
        }

        // ── series ──
        for (size_t si = 0; si < tab.series.size(); ++si) {
            auto& s = tab.series[si];
            ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1 + s.y_axis);
            ImPlot::SetNextLineStyle(IMPLOT_AUTO_COL, 2.0f);
            ImPlot::PlotLine(s.label.c_str(), s.px.data(), s.py.data(), static_cast<int>(s.px.size()));
            s.color = ImGui::ColorConvertFloat4ToU32(ImPlot::GetLastItemColor());
            if (inputs && ImPlot::IsLegendEntryHovered(s.label.c_str()) &&
                ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            {
                pending_series_ctx_ = { ti, si, s.label, s.y_axis };
                open_series_ctx_    = true;
            }
        }
        ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);

        // ── cursor read-out ──
        if (inputs && ImPlot::IsPlotHovered() && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
            !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !tab.series.empty())
        {
            const double t = ImPlot::GetPlotMousePos(ImAxis_X1, ImAxis_Y1).x;
            ImDrawList* dl = ImPlot::GetPlotDrawList();
            ImPlot::PushPlotClipRect();
            const float px = ImPlot::PlotToPixels(t, 0.0, ImAxis_X1, ImAxis_Y1).x;
            dl->AddLine(ImVec2(px, ImPlot::GetPlotPos().y),
                        ImVec2(px, ImPlot::GetPlotPos().y + ImPlot::GetPlotSize().y),
                        IM_COL32(128, 128, 128, 160));
            ImPlot::PopPlotClipRect();

            ImGui::BeginTooltip();
            ImGui::Text("t = %.3f s", t);
            ImGui::Separator();
            for (const auto& s : tab.series) {
                if (s.data.empty()) {
                    ImGui::TextDisabled("%s: -", s.label.c_str());
                    continue;
                }
                size_t i = s.data.lower_bound(t);
                if (i >= s.data.size()) i = s.data.size() - 1;
                if (i > 0 && std::abs(s.data.x(i - 1) - t) < std::abs(s.data.x(i) - t)) --i;
                ImGui::PushStyleColor(ImGuiCol_Text, s.color);
                ImGui::Bullet();
                ImGui::PopStyleColor();
                ImGui::SameLine();
                ImGui::Text("%s: %.6g", s.label.c_str(), s.data.y(i));
            }
            ImGui::EndTooltip();
        }

        for (int a = 0; a < 3; ++a)
            if (has_y[a]) {
                const ImPlotRect ly = ImPlot::GetPlotLimits(ImAxis_X1, ImAxis_Y1 + a);
                tab.view_y[static_cast<std::size_t>(a)] = {ly.Y.Min, ly.Y.Max};
            }
        const ImPlotRect lim = ImPlot::GetPlotLimits(ImAxis_X1, ImAxis_Y1);
        tab.view_x0  = lim.X.Min;
        tab.view_x1  = lim.X.Max;
        const ImVec2 pos  = ImPlot::GetPlotPos();
        const ImVec2 size = ImPlot::GetPlotSize();
        tab.plot_rect[0] = pos.x;
        tab.plot_rect[1] = pos.y;
        tab.plot_rect[2] = pos.x + size.x;
        tab.plot_rect[3] = pos.y + size.y;
        ImPlot::EndPlot();
    }

    if (saved_wheel != 0.0f)
        io.MouseWheel = saved_wheel;
}

void GraphWindow::render_series_popup()
{
    if (open_series_ctx_) {
        ImGui::OpenPopup("##series_ctx");
        open_series_ctx_ = false;
    }
    if (!ImGui::BeginPopup("##series_ctx"))
        return;
    if (pending_series_ctx_) {
        ImGui::Text("%s", pending_series_ctx_->label.c_str());
        ImGui::Separator();
        const char* axis_labels[] = { "Y1 (left)", "Y2 (right)", "Y3 (right)" };
        bool changed_axis = false;
        int  new_axis     = pending_series_ctx_->current_axis;
        for (int a = 0; a < 3; ++a) {
            const bool active = (pending_series_ctx_->current_axis == a);
            if (ImGui::MenuItem(axis_labels[a], nullptr, active) && !active) {
                new_axis     = a;
                changed_axis = true;
            }
        }
        ImGui::Separator();
        const bool do_clear  = ImGui::MenuItem("Clear data");
        const bool do_remove = ImGui::MenuItem("Remove");

        if (changed_axis || do_remove || do_clear) {
            const size_t ti = pending_series_ctx_->tab_idx;
            const size_t si = pending_series_ctx_->series_idx;
            if (ti < graphs_.size() && si < graphs_[ti].series.size()) {
                auto& tab = graphs_[ti];
                if (do_remove)
                    tab.series.erase(tab.series.begin() + si);
                else if (do_clear)
                    tab.series[si].data.clear();
                else
                    tab.series[si].y_axis = new_axis;
                tab.init_y = true;
            }
            pending_series_ctx_.reset();
        }
    }
    ImGui::EndPopup();
}

void GraphWindow::request_add(SignalRef ref)
{
    std::lock_guard lock(mutex_);
    pick_   = std::move(ref);
    pick_graph_.reset();
    visible = true;   // render() shows the tiles while pick_ is set
    focus_  = true;
}

std::map<std::string, std::vector<size_t>> GraphWindow::membership() const
{
    std::lock_guard lock(mutex_);
    std::map<std::string, std::vector<size_t>> out;
    for (size_t i = 0; i < graphs_.size(); ++i)
        for (const auto& s : graphs_[i].series) out[key(s.interface, s.msg_name, s.signal_name)].push_back(i);
    return out;
}

void GraphWindow::show_graph(size_t idx)
{
    std::lock_guard lock(mutex_);
    visible      = true;
    focus_       = true;
    open_graph_  = idx;   // big view of that graph
    pick_.reset();
}

// Right-click menu of a graph (tile or big view): rename / clear / delete.
void GraphWindow::graph_menu(size_t ti, GraphTab& tab)
{
    if (ImGui::MenuItem("Rename...")) {
        rename_idx_ = ti;
        std::snprintf(rename_buf_, sizeof(rename_buf_), "%s", tab.name.c_str());
    }
    if (ImGui::MenuItem("Clear data"))
        for (auto& s : tab.series) s.data.clear();
    ImGui::Separator();
    if (ImGui::MenuItem("Delete graph")) delete_idx_ = ti;
}

// One tile of the overview: name + the names of its signals. Click = open the graph big (pick mode: add the
// signal here -> axis popup), right-click = rename / clear / delete.
void GraphWindow::render_tile(size_t ti, GraphTab& tab, ImVec2 size)
{
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::PushID(static_cast<int>(ti));
    if (scroll_to_ && *scroll_to_ == ti) {   // scrolls the tile list (this tile's top)
        ImGui::SetScrollHereY(0.0f);
        scroll_to_.reset();
    }
    ImGui::BeginChild("##tile", size, ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::TextUnformatted(tab.name.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("(%zu signal%s)", tab.series.size(), tab.series.size() == 1 ? "" : "s");
    ImGui::Separator();
    if (tab.series.empty()) {
        ImGui::TextDisabled(pick_ ? "empty - click to add the signal" : "empty");
    } else {
        // colours as ImPlot assigns them in the big view (in series order) until the big view has drawn them
        for (size_t k = 0; k < tab.series.size(); ++k)
            if (tab.series[k].color == 0)
                tab.series[k].color = ImGui::ColorConvertFloat4ToU32(ImPlot::GetColormapColor(static_cast<int>(k)));

        // the signal names with a colour swatch (and axis if there is more than one), at most half of the tile
        ImDrawList* tdl  = ImGui::GetWindowDrawList();
        const float line = ImGui::GetTextLineHeightWithSpacing();
        const float em   = ImGui::GetFontSize();
        const int   fit  = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().y * 0.5f / line));
        const int   n    = static_cast<int>(tab.series.size());
        const int   show = n > fit ? std::max(fit - 1, 1) : n;
        const bool  multi_axis = std::ranges::any_of(tab.series, [](const SignalSeries& sr) { return sr.y_axis > 0; });
        const char* axis[] = {"Y1", "Y2", "Y3"};
        for (int k = 0; k < show; ++k) {
            const auto&  sr = tab.series[static_cast<size_t>(k)];
            const ImVec2 c  = ImGui::GetCursorScreenPos();
            const float  cy = c.y + ImGui::GetTextLineHeight() * 0.5f;
            tdl->AddLine(ImVec2(c.x, cy), ImVec2(c.x + em * 0.9f, cy), sr.color, 3.0f);
            ImGui::SetCursorScreenPos(ImVec2(c.x + em * 1.3f, c.y));
            if (multi_axis) {
                ImGui::TextDisabled("%s", axis[std::clamp(sr.y_axis, 0, 2)]);
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(sr.label.c_str());
        }
        if (show < n) ImGui::TextDisabled("+%d more", n - show);

        // preview: the current window of every signal (live: the newest x_range seconds, paused: the frozen view),
        // each Y axis scaled to its own data, min/max per pixel column
        const ImVec2 a  = ImGui::GetCursorScreenPos();
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        const ImVec2 b(wp.x + ws.x - ImGui::GetStyle().WindowPadding.x, wp.y + ws.y - ImGui::GetStyle().WindowPadding.y);
        if (b.y - a.y > em * 2.0f && b.x - a.x > em * 3.0f) {
            tdl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.55f), 4.0f);
            double t_max = 0.0;
            bool   any   = false;
            for (const auto& sr : tab.series)
                if (!sr.data.empty()) {
                    const double t = sr.data.x(sr.data.size() - 1);
                    t_max = any ? std::max(t_max, t) : t;
                    any   = true;
                }
            const double x1 = tab.follow ? std::max(t_max, tab.x_range) : tab.view_x1;
            const double x0 = tab.follow ? x1 - tab.x_range : tab.view_x0;
            const float  pad = 4.0f;
            const ImVec2 q0(a.x + pad, a.y + pad), q1(b.x - pad, b.y - pad);
            const int    buckets = std::max(16, static_cast<int>(q1.x - q0.x));
            std::array<double, 3> lo, hi;
            lo.fill(std::numeric_limits<double>::max());
            hi.fill(std::numeric_limits<double>::lowest());
            std::vector<std::vector<double>> xs(tab.series.size()), ys(tab.series.size());
            for (size_t k = 0; k < tab.series.size(); ++k) {
                const auto& sr = tab.series[k];
                const size_t ax = static_cast<size_t>(std::clamp(sr.y_axis, 0, 2));
                decimate(sr.data, x0, x1, buckets, xs[k], ys[k], lo[ax], hi[ax]);
            }
            if (any && x1 > x0) {
                tdl->PushClipRect(a, b, true);
                std::vector<ImVec2> pts;
                for (size_t k = 0; k < tab.series.size(); ++k) {
                    const size_t ax = static_cast<size_t>(std::clamp(tab.series[k].y_axis, 0, 2));
                    if (xs[k].size() < 2 || lo[ax] > hi[ax]) continue;
                    double ylo = lo[ax], yhi = hi[ax];
                    if (yhi - ylo < 1e-12) { ylo -= 1.0; yhi += 1.0; }
                    pts.clear();
                    for (size_t i = 0; i < xs[k].size(); ++i)
                        pts.emplace_back(q0.x + static_cast<float>((xs[k][i] - x0) / (x1 - x0)) * (q1.x - q0.x),
                                         q1.y - static_cast<float>((ys[k][i] - ylo) / (yhi - ylo)) * (q1.y - q0.y));
                    tdl->AddPolyline(pts.data(), static_cast<int>(pts.size()), tab.series[k].color, 0, 1.6f);
                }
                tdl->PopClipRect();
            } else {
                const char*  msg = "no data yet";
                const ImVec2 ts  = ImGui::CalcTextSize(msg);
                tdl->AddText(ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), msg);
            }
            // window / state at the bottom right
            const std::string tag = tab.follow ? format_window(tab.x_range) : std::string("paused");
            const ImVec2      ts  = ImGui::CalcTextSize(tag.c_str());
            tdl->AddRectFilled(ImVec2(b.x - ts.x - 10.0f, b.y - ts.y - 5.0f), ImVec2(b.x - 2.0f, b.y - 1.0f),
                               ImGui::GetColorU32(ImGuiCol_WindowBg, 0.85f), 3.0f);
            tdl->AddText(ImVec2(b.x - ts.x - 6.0f, b.y - ts.y - 3.0f),
                         tab.follow ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : IM_COL32(205, 130, 30, 255), tag.c_str());
        }
    }

    const bool hov = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                     !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (pick_) {
            pick_graph_      = ti;
            open_pick_popup_ = true;
        } else {
            open_graph_ = ti;
        }
    }
    if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##tile_ctx");
    if (ImGui::BeginPopup("##tile_ctx")) {
        graph_menu(ti, tab);
        ImGui::EndPopup();
    }
    if (hov) ImGui::SetTooltip(pick_ ? "Add the signal to \"%s\"" : "Open \"%s\" (right-click: rename / clear / delete)", tab.name.c_str());
    ImGui::EndChild();
    ImGui::PopID();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    const bool flashing = flash_graph_ && *flash_graph_ == ti && std::chrono::steady_clock::now() < flash_until_;
    if (pick_) {
        dl->AddRectFilled(p0, p1, hov ? IM_COL32(40, 150, 220, 60) : IM_COL32(40, 150, 220, 22), 4.0f);
        dl->AddRect(p0, p1, IM_COL32(40, 150, 220, hov ? 255 : 140), 4.0f, 0, hov ? 3.0f : 1.5f);
    } else if (flashing) {
        dl->AddRect(p0, p1, IM_COL32(40, 150, 220, 255), 4.0f, 0, 3.0f);
    } else if (hov) {
        dl->AddRect(p0, p1, IM_COL32(40, 150, 220, 200), 4.0f, 0, 2.0f);
    }
}

// One graph big: name (right-click menu), toolbar, home button top right, plot.
void GraphWindow::render_big(size_t ti, GraphTab& tab)
{
    ImGui::PushID(static_cast<int>(ti));
    // home button fixed at the top right, the toolbar gets the rest (clipped, never pushes it out)
    const float  h = ImGui::GetFrameHeight(), bw = h * 1.3f;
    const ImVec2 start = ImGui::GetCursorPos();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - bw);
    if (ImGui::Button("##home", ImVec2(bw, h))) open_graph_.reset();
    {
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const ImU32  c = ImGui::GetColorU32(ImGuiCol_Text);
        const float  w = b.x - a.x, hh = b.y - a.y;
        const ImVec2 roof[] = {ImVec2(a.x + w * 0.2f, a.y + hh * 0.5f), ImVec2(a.x + w * 0.5f, a.y + hh * 0.18f),
                               ImVec2(a.x + w * 0.8f, a.y + hh * 0.5f)};
        ImGui::GetWindowDrawList()->AddPolyline(roof, 3, c, 0, 2.0f);
        ImGui::GetWindowDrawList()->AddRect(ImVec2(a.x + w * 0.3f, a.y + hh * 0.48f), ImVec2(a.x + w * 0.7f, a.y + hh * 0.82f), c, 0, 0, 2.0f);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("All graphs (tiles)");
    ImGui::SetCursorPos(start);

    ImGui::BeginChild("##graph_toolbar", ImVec2(ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x, h),
                      ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tab.name.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Right-click: rename / clear / delete");
    if (ImGui::BeginPopupContextItem("##big_ctx")) {
        graph_menu(ti, tab);
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    render_toolbar(tab);
    ImGui::EndChild();

    if (tab.series.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("Empty graph - use the graph button next to a signal in the Trace window.");
    } else {
        render_plot(ti, tab, true);
    }
    ImGui::PopID();
}

// The big "+": a new graph (in pick mode: with the signal on Y1).
bool GraphWindow::render_plus_tile(ImVec2 size)
{
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool   clicked = ImGui::InvisibleButton("##plus_tile", size);
    const bool   hov = ImGui::IsItemHovered();
    ImDrawList*  dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    const ImU32  col = pick_ || hov ? IM_COL32(40, 150, 220, 255) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    dl->AddRectFilled(p0, p1, hov ? IM_COL32(40, 150, 220, 40) : ImGui::GetColorU32(ImGuiCol_FrameBg, 0.5f), 6.0f);
    dl->AddRect(p0, p1, col, 6.0f, 0, pick_ ? 2.5f : 1.5f);
    const ImVec2 c((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
    const float  r = std::min(size.x, size.y) * 0.18f, w = std::max(4.0f, r * 0.18f);
    dl->AddRectFilled(ImVec2(c.x - r, c.y - w * 0.5f), ImVec2(c.x + r, c.y + w * 0.5f), col, w * 0.5f);
    dl->AddRectFilled(ImVec2(c.x - w * 0.5f, c.y - r), ImVec2(c.x + w * 0.5f, c.y + r), col, w * 0.5f);
    const char* text = pick_ ? "new graph with this signal" : "new graph";
    const ImVec2 ts = ImGui::CalcTextSize(text);
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y + r + ImGui::GetFontSize() * 0.5f), col, text);
    return clicked;
}

std::optional<std::pair<size_t, int>> GraphWindow::render_pick_popup()
{
    if (open_pick_popup_) {
        ImGui::OpenPopup("##pick_axis");
        open_pick_popup_ = false;
    }
    std::optional<std::pair<size_t, int>> chosen;
    if (!ImGui::BeginPopup("##pick_axis")) return chosen;
    if (!pick_ || !pick_graph_ || *pick_graph_ >= graphs_.size()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return chosen;
    }
    auto& tab = graphs_[*pick_graph_];
    ImGui::Text("%s -> %s", pick_->signal_name.c_str(), tab.name.c_str());
    ImGui::Separator();
    const char* labels[] = {"Y1 (left)", "Y2 (right)", "Y3 (right)"};
    for (int a = 0; a < 3; ++a) {
        int on_axis = 0;
        for (const auto& s : tab.series) on_axis += s.y_axis == a;
        const std::string item = on_axis ? std::format("{}   ({} signal{})", labels[a], on_axis, on_axis == 1 ? "" : "s") : labels[a];
        if (ImGui::MenuItem(item.c_str())) chosen = std::make_pair(*pick_graph_, a);
    }
    ImGui::EndPopup();
    return chosen;
}

void GraphWindow::render()
{
    // right button = our zoom rectangle, ImPlot's box selection off (restored at the end for other plots)
    const PlotZoomRect::Input plot_input;
    {
        std::lock_guard lock(mutex_);
        if (focus_) {
            ImGui::SetNextWindowFocus();
            ImGui::SetNextWindowCollapsed(false);
            focus_ = false;
        }
    }
    if (!ImGui::Begin(title(), &visible)) {
        ImGui::End();
        return;
    }

    std::unique_lock lock(mutex_);
    const float em = ImGui::GetFontSize();

    if (pick_) {
        ImGui::TextColored(ImVec4(0.16f, 0.59f, 0.86f, 1.0f), "Add %s%s%s: click a graph (then choose the Y axis) or +",
                           pick_->msg_name.c_str(), pick_->msg_name.empty() ? "" : "/", pick_->signal_name.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel") || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                             ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsPopupOpen("##pick_axis")))
            pick_.reset();
    }

    bool add_requested = false;
    if (open_graph_ && *open_graph_ < graphs_.size() && !pick_) {
        render_big(*open_graph_, graphs_[*open_graph_]);
    } else {
        open_graph_.reset();
        // overview: 4 tiles per row, the last one is the big "+"
        constexpr size_t COLS  = 4;
        const ImVec2     avail = ImGui::GetContentRegionAvail();
        const float      gap   = ImGui::GetStyle().ItemSpacing.x;
        const float      tile_w = std::floor((avail.x - gap * (COLS - 1) - ImGui::GetStyle().ScrollbarSize) / COLS);
        const float      tile_h = std::max(em * 8, tile_w * 0.62f);
        const size_t     n = graphs_.size() + 1;
        ImGui::BeginChild("##tiles", ImVec2(0, 0));
        for (size_t i = 0; i < n; ++i) {
            if (i % COLS != 0) ImGui::SameLine(0, gap);
            if (i < graphs_.size()) {
                render_tile(i, graphs_[i], ImVec2(tile_w, tile_h));
            } else {
                if (render_plus_tile(ImVec2(tile_w, tile_h))) add_requested = true;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(pick_ ? "New graph with this signal (Y1)" : "New empty graph");
            }
        }
        if (graphs_.empty() && !pick_)
            ImGui::TextDisabled("Use the graph button next to a signal in the Trace window to plot it.");
        ImGui::EndChild();
    }

    render_series_popup();

    // SVG export of the big graph
    if (svg_request_) {
        svg_request_ = false;
        if (open_graph_ && *open_graph_ < graphs_.size()) {
            std::string file = graphs_[*open_graph_].name.empty() ? std::string("graph") : graphs_[*open_graph_].name;
            std::ranges::replace_if(file, [](char c) { return std::string_view("\\/:*?\"<>| ").find(c) != std::string_view::npos; }, '_');
            svg_browser_.open("Export graph as SVG", FileBrowser::Mode::Save, {".svg"},
                              (svg_dir_.empty() ? platform::home_dir() : svg_dir_) / (file + ".svg"));
        }
    }
    if (const auto chosen = svg_browser_.render(); chosen && open_graph_ && *open_graph_ < graphs_.size()) {
        auto path = *chosen;
        if (path.extension().empty()) path.replace_extension(".svg");
        svg_dir_ = path.parent_path();   // next export starts there
        const std::string err = export_svg(graphs_[*open_graph_], path);
        svg_error_        = !err.empty();
        svg_status_       = svg_error_ ? err : "saved " + path.filename().string();
        if (!svg_error_) svg_viewer().open(path);
        svg_status_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    }

    if (const auto c = render_pick_popup(); c && pick_) {
        const SignalRef r = *pick_;
        pick_.reset();
        pick_graph_.reset();
        lock.unlock();   // add_signal locks
        add_signal(c->first, r.interface, r.msg_id, r.msg_name, r.signal_name, r.y_min, r.y_max, c->second);
        lock.lock();
        flash_graph_ = c->first;
        flash_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    }

    // Rename dialog
    if (rename_idx_ && !ImGui::IsPopupOpen("Rename graph"))
        ImGui::OpenPopup("Rename graph");
    if (ImGui::BeginPopupModal("Rename graph", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##name", rename_buf_, sizeof(rename_buf_),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        if (enter || ImGui::Button("OK")) {
            if (rename_idx_ && *rename_idx_ < graphs_.size() && rename_buf_[0] != '\0')
                graphs_[*rename_idx_].name = rename_buf_;
            rename_idx_.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            rename_idx_.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (delete_idx_) {
        if (*delete_idx_ < graphs_.size())
            graphs_.erase(graphs_.begin() + static_cast<std::ptrdiff_t>(*delete_idx_));
        if (open_graph_ && *delete_idx_ <= *open_graph_) open_graph_.reset();
        delete_idx_.reset();
        pending_series_ctx_.reset();
        flash_graph_.reset();
    }

    if (add_requested) {
        const size_t idx = add_graph_unlocked({}, DEFAULT_WINDOW_S, true);
        if (pick_) {
            const SignalRef r = *pick_;
            pick_.reset();
            lock.unlock();
            add_signal(idx, r.interface, r.msg_id, r.msg_name, r.signal_name, r.y_min, r.y_max, 0);
            lock.lock();
        }
        scroll_to_   = idx;
        flash_graph_ = idx;
        flash_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    }

    ImGui::End();
}
