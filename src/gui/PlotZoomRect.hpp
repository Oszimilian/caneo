#pragma once
// Right-drag zoom rectangle for ImPlot plots (like VSignalizer), shared by the Debug plots and the live graphs:
// a narrow rectangle zooms Y only, a flat one X only, otherwise both axes. Esc or a left click cancels.
//
//   PlotZoomRect::Input input;              // for the whole function that draws the plots: ImPlot's own
//                                           // box selection is off, its menu moves to the middle button
//   ... BeginPlot ...
//   if (auto r = zoom_.update(plot_index)) { r->x / r->y, pixel corners r->a / r->b -> PixelsToPlot }
//   ... EndPlot ...

#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <ostream>
#include <sstream>

class PlotZoomRect {
public:
    struct Result {
        bool   x = false, y = false;   // which axes to zoom
        ImVec2 a, b;                   // pixel corners (a = top left)

        friend std::ostream& operator<<(std::ostream& os, const Result& r)
        {
            return os << "Result{x " << r.x << ", y " << r.y << ", " << r.a.x << "," << r.a.y << " - " << r.b.x << ","
                      << r.b.y << "}";
        }
    };

    // Swaps ImPlot's input map while alive (restored on destruction, so other plots keep the default).
    class Input {
    public:
        Input()
        {
            if (!ImPlot::GetCurrentContext()) return;
            saved_     = ImPlot::GetInputMap();
            active_    = true;
            auto& im   = ImPlot::GetInputMap();
            im.Select    = ImGuiMouseButton_Middle;
            im.SelectMod = ImGuiMod_Alt | ImGuiMod_Shift | ImGuiMod_Super;   // unreachable: our rectangle instead
            im.Menu      = ImGuiMouseButton_Middle;
        }
        ~Input()
        {
            if (active_) ImPlot::GetInputMap() = saved_;
        }
        Input(const Input&)            = delete;
        Input& operator=(const Input&) = delete;

        friend std::ostream& operator<<(std::ostream& os, const Input& i)
        {
            return os << "PlotZoomRect::Input{" << (i.active_ ? "active" : "inactive") << "}";
        }

    private:
        ImPlotInputMap saved_{};
        bool           active_ = false;
    };

    // Between BeginPlot and EndPlot (after the setup) of plot `id`. Draws the rectangle while dragging; returns it
    // once the right button is released.
    std::optional<Result> update(int id)
    {
        const ImGuiIO& io = ImGui::GetIO();
        if (ImPlot::IsPlotHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            plot_  = id;
            start_ = io.MousePos;
        }
        if (plot_ != id) return std::nullopt;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            plot_ = -1;
            return std::nullopt;
        }
        constexpr float SMALL = 14.0f, MIN_DRAG = 4.0f;   // px
        const float dx = std::abs(io.MousePos.x - start_.x), dy = std::abs(io.MousePos.y - start_.y);
        const bool  narrow = dx < SMALL, flat = dy < SMALL;
        const bool  y_only = narrow && !flat && dy >= MIN_DRAG, x_only = flat && !narrow && dx >= MIN_DRAG;
        const bool  both   = !narrow && !flat;

        const ImVec2 pp = ImPlot::GetPlotPos(), ps = ImPlot::GetPlotSize();
        ImVec2       a(std::min(start_.x, io.MousePos.x), std::min(start_.y, io.MousePos.y));
        ImVec2       b(std::max(start_.x, io.MousePos.x), std::max(start_.y, io.MousePos.y));
        a = ImVec2(std::clamp(a.x, pp.x, pp.x + ps.x), std::clamp(a.y, pp.y, pp.y + ps.y));
        b = ImVec2(std::clamp(b.x, pp.x, pp.x + ps.x), std::clamp(b.y, pp.y, pp.y + ps.y));
        if (y_only) { a.x = pp.x; b.x = pp.x + ps.x; }
        if (x_only) { a.y = pp.y; b.y = pp.y + ps.y; }
        if (y_only || x_only || both) {
            ImDrawList* dl = ImPlot::GetPlotDrawList();
            ImPlot::PushPlotClipRect();
            dl->AddRectFilled(a, b, IM_COL32(60, 130, 230, 50));
            dl->AddRect(a, b, IM_COL32(60, 130, 230, 220));
            ImPlot::PopPlotClipRect();
        }
        if (!ImGui::IsMouseReleased(ImGuiMouseButton_Right)) return std::nullopt;
        plot_ = -1;
        if (!(y_only || x_only || both) || b.x - a.x < 1.0f || b.y - a.y < 1.0f) return std::nullopt;
        return Result{x_only || both, y_only || both, a, b};
    }

    bool active() const { return plot_ >= 0; }

    friend std::ostream& operator<<(std::ostream& os, const PlotZoomRect& z)
    {
        return os << "PlotZoomRect{plot " << z.plot_ << "}";
    }

private:
    int    plot_ = -1;
    ImVec2 start_{};
};

template <>
struct std::formatter<PlotZoomRect> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const PlotZoomRect& z, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << z;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
