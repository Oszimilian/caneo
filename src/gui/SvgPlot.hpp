#pragma once
// Writes plots as a stand-alone SVG (white background, axes, grid, legend): the live graphs and the Debug plots
// ("SVG" button). Panels are stacked and share the X axis; every panel has up to three Y axes (Y1 left, Y2 / Y3 right).

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

struct SvgSeries {
    std::string         label;
    std::uint32_t       color = 0xFF000000;   // ImGui colour (ABGR)
    int                 axis  = 0;            // 0 = Y1, 1 = Y2, 2 = Y3
    std::vector<double> x, y;                 // samples, x ascending (may reach beyond the panel's X range)
};
std::ostream& operator<<(std::ostream& os, const SvgSeries& s);

struct SvgPanel {
    double                                   x0 = 0.0, x1 = 1.0;
    std::array<std::pair<double, double>, 3> y{};          // limits per Y axis
    std::array<bool, 3>                      has_y{true, false, false};
    bool                                     stairs = false;
    std::vector<SvgSeries>                   series;
};
std::ostream& operator<<(std::ostream& os, const SvgPanel& p);

// The whole picture: title on top, x_label below the last panel. width in px, panel_h per panel.
std::string svg_plot(const std::string& title, const std::string& x_label, const std::vector<SvgPanel>& panels,
                     int width = 1400, int panel_h = 380);

// Writes the file; returns an error text, empty on success.
std::string write_svg(const std::filesystem::path& path, const std::string& svg);

template <>
struct std::formatter<SvgSeries> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SvgSeries& s, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << s;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};

template <>
struct std::formatter<SvgPanel> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SvgPanel& p, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << p;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
