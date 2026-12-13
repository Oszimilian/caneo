#pragma once

#include "FileBrowser.hpp"
#include "PlotZoomRect.hpp"
#include "Window.hpp"
#include "config/Config.hpp"

#include <imgui.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

class GraphWindow : public Window {
public:
    // Interface name used for values pushed via push_value() (model outputs).
    static constexpr const char* MODEL_IFACE = "__model__";
    // Interface name for guard outputs ("<guard>/<output>").
    static constexpr const char* GUARD_IFACE = "__guards__";
    // msg_id of series whose message was not found in the DBC.
    static constexpr uint32_t    UNRESOLVED  = std::numeric_limits<uint32_t>::max();

    // title: ImGui window name ("Graphs" in the CAN live view, "ETH Graphs" in the Ethernet one)
    explicit GraphWindow(std::string title = "Graphs");

    const char* title() const override { return title_.c_str(); }

    void update(const CanFrame& frame) override;

    // Thread-safe: push a value directly (for non-CAN sources like model outputs).
    // Uses "interface" + msg_id=0 as the series key.
    void push_value(const std::string& interface,
                    const std::string& signal_name,
                    double             value);

    void render() override;

    // Called from render thread only:
    size_t add_graph(std::string name = {}, double window_s = DEFAULT_WINDOW_S, bool auto_y = true);
    void   add_signal(size_t             graph_idx,
                      const std::string& interface,
                      uint32_t           msg_id,
                      const std::string& msg_name,
                      const std::string& signal_name,
                      double             y_min,
                      double             y_max,
                      int                y_axis = 0,      // 0=Y1, 1=Y2, 2=Y3
                      std::optional<double> cfg_y_min = {},
                      std::optional<double> cfg_y_max = {});
    std::vector<std::string> graph_names() const;

    // A signal to plot (Trace window buttons).
    struct SignalRef {
        std::string interface;
        uint32_t    msg_id = 0;
        std::string msg_name;
        std::string signal_name;
        double      y_min = 0.0, y_max = 0.0;
    };
    // Graph button in the Trace: the window comes to the front with the tiles ("pick" mode) - a click on a tile
    // asks for the Y axis, the big "+" makes a new tile graph with the signal.
    void request_add(SignalRef ref);
    // Which graphs show which signal: key() -> graph indices (one snapshot per frame for the Trace buttons).
    static std::string key(const std::string& interface, const std::string& msg_name, const std::string& signal_name)
    {
        return interface + '\x1f' + msg_name + '\x1f' + signal_name;
    }
    std::map<std::string, std::vector<size_t>> membership() const;
    // Brings the window to the front and shows graph `idx` big.
    void show_graph(size_t idx);

    // Removes all graphs (used when a config is loaded).
    void clear();

    // Current graphs in config form, for saving to caneo.yaml.
    std::vector<GraphConfig> export_config() const;

    static constexpr double DEFAULT_WINDOW_S = 30.0;

private:
    // Fixed-capacity ring buffer of (t, value) samples, oldest first.
    struct RingBuffer {
        static constexpr size_t CAPACITY = 200'000;

        std::vector<double> xs, ys;
        size_t              head = 0;   // index of the oldest sample once full

        void   push(double t, double v);
        void   clear() { xs.clear(); ys.clear(); head = 0; }
        size_t size() const { return xs.size(); }
        bool   empty() const { return xs.empty(); }
        double x(size_t i) const { return xs[(head + i) % xs.size()]; }
        double y(size_t i) const { return ys[(head + i) % ys.size()]; }
        // First logical index with x(i) >= t.
        size_t lower_bound(double t) const;
    };

    struct SignalSeries {
        std::string interface;
        uint32_t    msg_id;
        std::string msg_name;
        std::string signal_name;
        std::string label;        // legend label
        double      y_min  = 0.0; // DBC range (0/0 = unknown)
        double      y_max  = 0.0;
        int         y_axis = 0;   // 0=Y1, 1=Y2, 2=Y3
        std::optional<double> cfg_y_min, cfg_y_max; // from config, kept for saving

        RingBuffer data;
        uint32_t   color = 0;     // line color of the last frame (for the tooltip)

        // Per-frame decimated copy of the visible range (render thread only).
        std::vector<double> px, py;
    };

    // A view to go back to (zoom undo).
    struct View {
        bool   follow = true, auto_y = true;
        double x0 = 0.0, x1 = 0.0;
        std::array<std::pair<double, double>, 3> y{};

        friend std::ostream& operator<<(std::ostream& os, const View& v)
        {
            return os << "View{" << (v.follow ? "live" : "paused") << ", x " << v.x0 << ".." << v.x1 << "}";
        }
    };

    struct GraphTab {
        std::string               name;
        std::vector<SignalSeries> series;
        bool                      follow   = true;
        bool                      auto_y   = true;
        double                    x_range  = DEFAULT_WINDOW_S; // visible width while following
        double                    default_range = DEFAULT_WINDOW_S;
        double                    view_x0  = 0.0;  // X limits of the last frame
        double                    view_x1  = DEFAULT_WINDOW_S;
        bool                      init_y   = true; // apply DBC Y range once
        std::optional<std::pair<double, double>> set_x; // one-shot X limits (Fit)
        bool                      fit_y    = false;      // one-shot Y fit
        bool                      drag_in_plot = false;  // mouse pressed inside the plot area
        float                     plot_rect[4] = {};     // plot area of the last frame (x0,y0,x1,y1)
        std::array<std::optional<std::pair<double, double>>, 3> set_y;   // one-shot Y limits per axis (zoom rectangle)
        std::array<std::pair<double, double>, 3> view_y{};               // Y limits of the last frame
        std::vector<View>         undo;                  // views before each zoom rectangle (Ctrl+Z / Backspace)
    };

    struct PendingSeriesCtx {
        size_t      tab_idx;
        size_t      series_idx;
        std::string label;
        int         current_axis;
    };

    size_t add_graph_unlocked(std::string name, double window_s, bool auto_y);
    void render_toolbar(GraphTab& tab);
    void render_plot(size_t ti, GraphTab& tab, bool inputs = true);
    void render_tile(size_t ti, GraphTab& tab, ImVec2 size);   // overview tile (preview, click = open)
    void render_big(size_t ti, GraphTab& tab);                 // one graph big + home button
    void graph_menu(size_t ti, GraphTab& tab);                 // rename / clear / delete
    bool render_plus_tile(ImVec2 size);   // true = clicked
    std::optional<std::pair<size_t, int>> render_pick_popup();   // (graph, Y axis) once chosen
    void render_series_popup();
    void reset_view(GraphTab& tab);
    void fit_all(GraphTab& tab);
    void undo_view(GraphTab& tab);
    std::string export_svg(const GraphTab& tab, const std::filesystem::path& path) const;   // error text, empty = ok

    std::string                            title_;
    std::vector<GraphTab>                  graphs_;
    mutable std::mutex                     mutex_;
    std::chrono::system_clock::time_point  start_;

    // "SVG" button: export the big graph as shown
    FileBrowser                            svg_browser_;
    bool                                   svg_request_ = false;
    std::filesystem::path                  svg_dir_;     // folder of the last export
    std::string                            svg_status_;
    bool                                   svg_error_ = false;
    std::chrono::steady_clock::time_point  svg_status_until_{};
    PlotZoomRect                           zoom_rect_;   // right-drag zoom rectangle (like the Debug plots)
    std::optional<PendingSeriesCtx>        pending_series_ctx_;
    bool                                   open_series_ctx_ = false;

    // pick mode (request_add) and "show graph"
    std::optional<size_t>                  open_graph_;        // big view of this graph, empty = tiles
    std::optional<SignalRef>               pick_;
    std::optional<size_t>                  pick_graph_;        // graph clicked in pick mode -> axis popup
    bool                                   open_pick_popup_ = false;
    bool                                   focus_ = false;     // bring the window to the front next frame
    std::optional<size_t>                  scroll_to_;
    std::optional<size_t>                  flash_graph_;
    std::chrono::steady_clock::time_point  flash_until_{};

    // Tile context menu (rename / delete)
    std::optional<size_t>                  rename_idx_;
    char                                   rename_buf_[128] = {};
    std::optional<size_t>                  delete_idx_;
};
