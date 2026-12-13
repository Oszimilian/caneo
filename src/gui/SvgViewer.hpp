#pragma once
// SVG viewer inside the app (floating window "SVG Viewer"): shows the pictures caneo exports (live graphs, Debug plots)
// and other simple SVGs. Drawn as vectors with ImDrawList, so it stays sharp at every zoom.
// Supported: svg (width / height / viewBox), rect (rx), line, polyline, polygon, circle, ellipse, path (M L H V C S Q T Z,
// absolute + relative; A as a line), text, clipPath with a rect, fill / stroke / opacity attributes, style="..." for
// those. Not supported: transforms, gradients, CSS classes, images.

#include "FileBrowser.hpp"

#include <imgui.h>

#include <filesystem>
#include <format>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

struct SvgShape {
    enum class Kind { Poly, Rect, Circle, Text };
    Kind                kind = Kind::Poly;
    std::vector<ImVec2> pts;                  // Poly: outline (document units)
    bool                closed = false;
    ImVec2              a, b;                 // Rect: corners; Circle: centre + (rx, ry)
    float               rx = 0.0f;            // Rect: corner radius
    ImU32               fill = 0, stroke = 0; // 0 = none
    float               stroke_w = 1.0f;
    std::string         text;                 // Text: content, a = baseline position
    float               font_size = 16.0f;
    int                 anchor = 0;           // Text: 0 start, 1 middle, 2 end
    bool                bold = false;         // Text: font-weight bold / >= 600
    int                 clip = -1;            // index into SvgDocument::clips
};
std::ostream& operator<<(std::ostream& os, const SvgShape& s);

struct SvgDocument {
    float                 width = 0.0f, height = 0.0f;   // view box size
    ImVec2                origin{};                      // view box origin
    ImU32                 background = 0;
    std::vector<SvgShape> shapes;
    std::vector<std::pair<ImVec2, ImVec2>> clips;        // clip rectangles (document units)
    std::string           error;

    static SvgDocument parse(const std::string& text);
    static SvgDocument load(const std::filesystem::path& path);
};
std::ostream& operator<<(std::ostream& os, const SvgDocument& d);

class SvgViewer {
public:
    // Shows the file (window comes to the front).
    void open(const std::filesystem::path& path);
    void open_dialog() { want_dialog_ = true; }
    // Every frame (any mode): the window while it is open, the file dialog.
    void render();

    friend std::ostream& operator<<(std::ostream& os, const SvgViewer& v);

private:
    void fit(ImVec2 canvas);

    std::vector<std::filesystem::path> files_;   // shown this session, newest first
    std::filesystem::path current_;
    SvgDocument           doc_;
    bool                  visible_ = false, focus_ = false, want_fit_ = true, want_dialog_ = false;
    float                 zoom_ = 1.0f;
    bool                  auto_fit_ = true;     // view is "fit" and follows the window size
    ImVec2                last_size_{};
    ImVec2                pan_{};               // screen offset of the document origin inside the canvas
    FileBrowser           browser_;
    std::filesystem::file_time_type mtime_{};
};

// The one viewer of the GUI (exports open it, File > Open SVG...).
SvgViewer& svg_viewer();

template <>
struct std::formatter<SvgShape> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SvgShape& s, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << s;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
template <>
struct std::formatter<SvgDocument> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SvgDocument& d, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << d;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
template <>
struct std::formatter<SvgViewer> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const SvgViewer& v, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << v;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
