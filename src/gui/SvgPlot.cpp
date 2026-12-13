#include "SvgPlot.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>

namespace {

std::string xml_escape(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

std::string rgb(std::uint32_t c)   // ImGui ABGR -> #rrggbb
{
    return std::format("#{:02x}{:02x}{:02x}", c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
}

// "Nice" tick positions (1 / 2 / 5 x 10^n) inside [lo, hi]; step returned for the label precision.
std::vector<double> nice_ticks(double lo, double hi, int target, double& step)
{
    std::vector<double> out;
    step = 0.0;
    if (!(hi > lo) || !std::isfinite(lo) || !std::isfinite(hi)) return out;
    const double raw  = (hi - lo) / std::max(target, 1);
    const double mag  = std::pow(10.0, std::floor(std::log10(raw)));
    const double norm = raw / mag;
    step = (norm < 1.5 ? 1.0 : norm < 3.5 ? 2.0 : norm < 7.5 ? 5.0 : 10.0) * mag;
    for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-9 && out.size() < 200; v += step)
        out.push_back(std::abs(v) < step * 1e-9 ? 0.0 : v);
    return out;
}

std::string tick_label(double v, double step)
{
    const double a = std::max(std::abs(v), step);
    if (a >= 1e6 || (a > 0.0 && a < 1e-4)) return std::format("{:.3g}", v);
    const int dec = std::clamp(static_cast<int>(-std::floor(std::log10(step) + 1e-9)), 0, 8);
    return std::format("{:.{}f}", v, dec);
}

} // namespace

std::ostream& operator<<(std::ostream& os, const SvgSeries& s)
{
    return os << "SvgSeries{" << s.label << ", axis " << s.axis << ", " << s.x.size() << " samples}";
}

std::ostream& operator<<(std::ostream& os, const SvgPanel& p)
{
    return os << "SvgPanel{x " << p.x0 << ".." << p.x1 << ", " << p.series.size() << " series}";
}

std::string svg_plot(const std::string& title, const std::string& x_label, const std::vector<SvgPanel>& panels,
                     int width, int panel_h)
{
    int extra_axes = 0;
    for (const auto& p : panels) extra_axes = std::max(extra_axes, (p.has_y[1] ? 1 : 0) + (p.has_y[2] ? 1 : 0));
    const double W = width, PH = panel_h, GAP = 22.0;
    const double L = 84.0, R = 28.0 + 76.0 * extra_axes;
    const double TOP = title.empty() ? 18.0 : 50.0, BOTTOM = 58.0;
    const double n = static_cast<double>(std::max<std::size_t>(panels.size(), 1));
    const double H = TOP + n * PH + (n - 1.0) * GAP + BOTTOM;
    const double pw = W - L - R;

    std::string s;
    s.reserve(1 << 16);
    s += std::format(R"(<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" viewBox="0 0 {0} {1}" )"
                     R"(font-family="Segoe UI, Helvetica, Arial, sans-serif" font-size="13">)" "\n",
                     W, H);
    s += std::format(R"(<rect width="{}" height="{}" fill="#ffffff"/>)" "\n", W, H);
    if (!title.empty())
        s += std::format(R"(<text x="{}" y="32" font-size="18" font-weight="600" fill="#222">{}</text>)" "\n", L,
                         xml_escape(title));

    for (std::size_t pi = 0; pi < panels.size(); ++pi) {
        const auto&  p   = panels[pi];
        const double top = TOP + static_cast<double>(pi) * (PH + GAP);
        const double bot = top + PH;
        const double x0 = p.x0, x1 = p.x1 > p.x0 ? p.x1 : p.x0 + 1.0;
        const auto   X  = [&](double x) { return L + (x - x0) / (x1 - x0) * pw; };
        std::array<std::pair<double, double>, 3> yl = p.y;
        for (auto& [lo, hi] : yl)
            if (!(hi > lo)) { lo -= 0.5; hi = lo + 1.0; }
        const auto Y = [&](int a, double y) {
            const auto [lo, hi] = yl[static_cast<std::size_t>(a)];
            return bot - (y - lo) / (hi - lo) * PH;
        };

        // first series colour per axis (axis labels in that colour when there is more than one axis)
        std::array<std::string, 3> axis_col{"#444", "#444", "#444"};
        const bool multi = p.has_y[1] || p.has_y[2];
        if (multi)
            for (int a = 0; a < 3; ++a)
                for (const auto& se : p.series)
                    if (se.axis == a) { axis_col[static_cast<std::size_t>(a)] = rgb(se.color); break; }

        s += std::format(R"(<clipPath id="c{}"><rect x="{:.1f}" y="{:.1f}" width="{:.1f}" height="{:.1f}"/></clipPath>)" "\n",
                         pi, L, top, pw, PH);
        s += std::format(R"(<rect x="{:.1f}" y="{:.1f}" width="{:.1f}" height="{:.1f}" fill="#fbfbfc" stroke="none"/>)" "\n",
                         L, top, pw, PH);

        // grid + tick labels
        double step = 0.0;
        for (const double v : nice_ticks(x0, x1, static_cast<int>(pw / 110.0), step)) {
            const double x = X(v);
            s += std::format(R"(<line x1="{0:.1f}" y1="{1:.1f}" x2="{0:.1f}" y2="{2:.1f}" stroke="#e3e5e8"/>)" "\n", x, top, bot);
            if (pi + 1 == panels.size())
                s += std::format(R"(<text x="{:.1f}" y="{:.1f}" text-anchor="middle" fill="#444">{}</text>)" "\n", x,
                                 bot + 18.0, tick_label(v, step));
        }
        for (int a = 0; a < 3; ++a) {
            if (!p.has_y[static_cast<std::size_t>(a)]) continue;
            const auto [lo, hi] = yl[static_cast<std::size_t>(a)];
            const double ax = a == 0 ? L : L + pw + 76.0 * (a - 1);
            for (const double v : nice_ticks(lo, hi, static_cast<int>(PH / 55.0), step)) {
                const double y = Y(a, v);
                if (a == 0)
                    s += std::format(R"(<line x1="{0:.1f}" y1="{2:.1f}" x2="{1:.1f}" y2="{2:.1f}" stroke="#e3e5e8"/>)" "\n",
                                     L, L + pw, y);
                s += std::format(R"(<text x="{:.1f}" y="{:.1f}" text-anchor="{}" fill="{}">{}</text>)" "\n",
                                 a == 0 ? ax - 8.0 : ax + 8.0, y + 4.5, a == 0 ? "end" : "start",
                                 axis_col[static_cast<std::size_t>(a)], tick_label(v, step));
            }
            if (a > 0)
                s += std::format(R"(<line x1="{0:.1f}" y1="{1:.1f}" x2="{0:.1f}" y2="{2:.1f}" stroke="{3}"/>)" "\n", ax,
                                 top, bot, axis_col[static_cast<std::size_t>(a)]);
        }
        if (p.has_y[0] && yl[0].first < 0.0 && yl[0].second > 0.0)   // zero line
            s += std::format(R"(<line x1="{0:.1f}" y1="{2:.1f}" x2="{1:.1f}" y2="{2:.1f}" stroke="#b8bcc2"/>)" "\n", L,
                             L + pw, Y(0, 0.0));

        // series: min/max per pixel column once there are far more samples than pixels
        for (const auto& se : p.series) {
            const std::size_t cnt = std::min(se.x.size(), se.y.size());
            if (cnt == 0) continue;
            const int a = std::clamp(se.axis, 0, 2);
            std::size_t i0 = static_cast<std::size_t>(std::lower_bound(se.x.begin(), se.x.begin() + static_cast<std::ptrdiff_t>(cnt), x0) - se.x.begin());
            std::size_t i1 = static_cast<std::size_t>(std::upper_bound(se.x.begin(), se.x.begin() + static_cast<std::ptrdiff_t>(cnt), x1) - se.x.begin());
            if (i0 > 0) --i0;
            if (i1 < cnt) ++i1;
            if (i0 >= i1) continue;

            std::vector<std::pair<double, double>> pts;
            const std::size_t cols = static_cast<std::size_t>(std::max(pw, 1.0));
            if (!p.stairs && i1 - i0 > cols * 4) {
                pts.reserve(cols * 2 + 2);
                for (std::size_t b = 0; b < cols; ++b) {
                    const std::size_t a0 = i0 + (i1 - i0) * b / cols, e = i0 + (i1 - i0) * (b + 1) / cols;
                    if (a0 >= e) continue;
                    std::size_t imin = a0, imax = a0;
                    for (std::size_t i = a0; i < e; ++i) {
                        if (se.y[i] < se.y[imin]) imin = i;
                        if (se.y[i] > se.y[imax]) imax = i;
                    }
                    const std::size_t f = std::min(imin, imax), g = std::max(imin, imax);
                    pts.emplace_back(se.x[f], se.y[f]);
                    if (g != f) pts.emplace_back(se.x[g], se.y[g]);
                }
            } else {
                for (std::size_t i = i0; i < i1; ++i) {
                    if (p.stairs && !pts.empty()) pts.emplace_back(se.x[i], pts.back().second);
                    pts.emplace_back(se.x[i], se.y[i]);
                }
            }
            std::string d;
            d.reserve(pts.size() * 16);
            bool pen = false;
            for (const auto& [x, y] : pts) {
                if (!std::isfinite(x) || !std::isfinite(y)) { pen = false; continue; }
                d += std::format("{}{:.1f} {:.1f}", pen ? " L" : (d.empty() ? "M" : " M"), X(x),
                                 std::clamp(Y(a, y), top - 1e5, bot + 1e5));
                pen = true;
            }
            if (d.empty()) continue;
            s += std::format(R"svg(<path d="{}" fill="none" stroke="{}" stroke-width="1.8" stroke-linejoin="round" clip-path="url(#c{})"/>)svg" "\n",
                             d, rgb(se.color), pi);
        }
        s += std::format(R"(<rect x="{:.1f}" y="{:.1f}" width="{:.1f}" height="{:.1f}" fill="none" stroke="#9aa0a6"/>)" "\n",
                         L, top, pw, PH);

        // legend, top left inside the panel
        if (!p.series.empty()) {
            std::size_t longest = 0;
            for (const auto& se : p.series) longest = std::max(longest, se.label.size() + (se.axis > 0 ? 5 : 0));
            const double lw = 44.0 + 7.2 * static_cast<double>(longest), lh = 8.0 + 19.0 * static_cast<double>(p.series.size());
            s += std::format(R"(<rect x="{:.1f}" y="{:.1f}" width="{:.1f}" height="{:.1f}" rx="4" fill="#ffffff" fill-opacity="0.88" stroke="#d0d3d8"/>)" "\n",
                             L + 10.0, top + 10.0, lw, lh);
            for (std::size_t k = 0; k < p.series.size(); ++k) {
                const auto&  se = p.series[k];
                const double y  = top + 10.0 + 4.0 + 19.0 * static_cast<double>(k) + 10.0;
                s += std::format(R"(<line x1="{0:.1f}" y1="{2:.1f}" x2="{1:.1f}" y2="{2:.1f}" stroke="{3}" stroke-width="3"/>)" "\n",
                                 L + 18.0, L + 38.0, y, rgb(se.color));
                const std::string axis = se.axis > 0 ? std::format(" (Y{})", se.axis + 1) : std::string{};
                s += std::format(R"(<text x="{:.1f}" y="{:.1f}" fill="#222">{}{}</text>)" "\n", L + 46.0, y + 4.5,
                                 xml_escape(se.label), axis);
            }
        }
    }
    if (!x_label.empty())
        s += std::format(R"(<text x="{:.1f}" y="{:.1f}" text-anchor="middle" fill="#444">{}</text>)" "\n", L + pw * 0.5,
                         H - 12.0, xml_escape(x_label));
    s += "</svg>\n";
    return s;
}

std::string write_svg(const std::filesystem::path& path, const std::string& svg)
{
    std::ofstream f(path, std::ios::binary);
    if (!f) return std::format("Cannot write {}", path.string());
    f << svg;
    return f ? std::string{} : std::format("Error writing {}", path.string());
}
