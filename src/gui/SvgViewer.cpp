#include "SvgViewer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>

namespace {

using Attrs = std::map<std::string, std::string>;

// Inherited presentation attributes (svg / g -> children).
struct Style {
    ImU32       fill        = IM_COL32(0, 0, 0, 255);
    ImU32       stroke      = 0;
    float       stroke_w    = 1.0f;
    float       font_size   = 16.0f;
    int         anchor      = 0;
    bool        bold        = false;
    float       opacity     = 1.0f;
    int         clip        = -1;

    friend std::ostream& operator<<(std::ostream& os, const Style& s)
    {
        return os << "Style{fill " << s.fill << ", stroke " << s.stroke << "}";
    }
};

std::string unescape(const std::string& s)
{
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const auto semi = s.find(';', i);
        if (semi == std::string::npos) { out += s[i]; continue; }
        const std::string e = s.substr(i + 1, semi - i - 1);
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (!e.empty() && e[0] == '#') {
            const long c = e.size() > 1 && (e[1] == 'x' || e[1] == 'X') ? std::strtol(e.c_str() + 2, nullptr, 16)
                                                                       : std::strtol(e.c_str() + 1, nullptr, 10);
            if (c < 0x80) out += static_cast<char>(c);
            else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 0x3F)); }
            else { out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
                   out += static_cast<char>(0x80 | (c & 0x3F)); }
        } else {
            out += '&' + e + ';';
        }
        i = semi;
    }
    return out;
}

std::string trim(std::string s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

float num(const std::string& s, float def = 0.0f)
{
    if (s.empty()) return def;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    return end == s.c_str() ? def : v;
}

// "#rgb", "#rrggbb", "rgb(r,g,b)", a few names; nullopt = not a colour (e.g. url(...)), 0 = none
std::optional<ImU32> color(std::string v)
{
    v = trim(v);
    for (auto& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (v.empty()) return std::nullopt;
    if (v == "none" || v == "transparent") return 0u;
    if (v[0] == '#') {
        const auto hex = [&](std::size_t i, std::size_t n) { return std::strtoul(v.substr(i, n).c_str(), nullptr, 16); };
        if (v.size() == 4) return IM_COL32(hex(1, 1) * 17, hex(2, 1) * 17, hex(3, 1) * 17, 255);
        if (v.size() >= 7) return IM_COL32(hex(1, 2), hex(3, 2), hex(5, 2), 255);
        return std::nullopt;
    }
    if (v.starts_with("rgb")) {
        const auto open = v.find('(');
        if (open == std::string::npos) return std::nullopt;
        int c[3] = {0, 0, 0};
        const char* p = v.c_str() + open + 1;
        for (int i = 0; i < 3; ++i) {
            char* end = nullptr;
            float x   = std::strtof(p, &end);
            if (end && *end == '%') { x *= 2.55f; ++end; }
            c[i] = std::clamp(static_cast<int>(x), 0, 255);
            p    = end;
            while (*p == ',' || *p == ' ') ++p;
        }
        return IM_COL32(c[0], c[1], c[2], 255);
    }
    static const std::map<std::string, ImU32> names{
        {"black", IM_COL32(0, 0, 0, 255)},       {"white", IM_COL32(255, 255, 255, 255)},
        {"red", IM_COL32(255, 0, 0, 255)},       {"green", IM_COL32(0, 128, 0, 255)},
        {"blue", IM_COL32(0, 0, 255, 255)},      {"gray", IM_COL32(128, 128, 128, 255)},
        {"grey", IM_COL32(128, 128, 128, 255)},  {"orange", IM_COL32(255, 165, 0, 255)},
        {"yellow", IM_COL32(255, 255, 0, 255)},  {"silver", IM_COL32(192, 192, 192, 255)},
        {"lightgray", IM_COL32(211, 211, 211, 255)}, {"darkgray", IM_COL32(169, 169, 169, 255)}};
    if (const auto it = names.find(v); it != names.end()) return it->second;
    return std::nullopt;
}

ImU32 with_alpha(ImU32 c, float a)
{
    if (c == 0) return 0;
    const auto alpha = static_cast<ImU32>(std::clamp(a, 0.0f, 1.0f) * static_cast<float>((c >> IM_COL32_A_SHIFT) & 0xFF));
    return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

// style="a: b; c: d" merged into the attributes (style wins)
void merge_style(Attrs& a)
{
    const auto it = a.find("style");
    if (it == a.end()) return;
    const std::string st = it->second;
    std::size_t pos = 0;
    while (pos < st.size()) {
        const auto semi = st.find(';', pos);
        const std::string decl = st.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
        if (const auto colon = decl.find(':'); colon != std::string::npos)
            a[trim(decl.substr(0, colon))] = trim(decl.substr(colon + 1));
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
}

// Applies the presentation attributes of an element to the inherited style.
Style apply(Style s, const Attrs& a, const std::map<std::string, int>& clip_ids)
{
    const auto get = [&](const char* k) -> const std::string* {
        const auto it = a.find(k);
        return it == a.end() ? nullptr : &it->second;
    };
    if (const auto* v = get("fill")) if (const auto c = color(*v)) s.fill = *c;
    if (const auto* v = get("stroke")) if (const auto c = color(*v)) s.stroke = *c;
    if (const auto* v = get("stroke-width")) s.stroke_w = num(*v, s.stroke_w);
    if (const auto* v = get("font-size")) s.font_size = num(*v, s.font_size);
    if (const auto* v = get("text-anchor")) s.anchor = *v == "middle" ? 1 : *v == "end" ? 2 : 0;
    if (const auto* v = get("font-weight")) s.bold = *v == "bold" || *v == "bolder" || num(*v) >= 600.0f;
    if (const auto* v = get("opacity")) s.opacity *= num(*v, 1.0f);
    if (const auto* v = get("clip-path")) {
        const auto hash = v->find('#'), close = v->find(')');
        if (hash != std::string::npos) {
            const std::string id = v->substr(hash + 1, close == std::string::npos ? std::string::npos : close - hash - 1);
            if (const auto it = clip_ids.find(id); it != clip_ids.end()) s.clip = it->second;
        }
    }
    return s;
}

// Path data -> sub paths (beziers flattened, arcs as a line to the end point).
void parse_path(const std::string& d, std::vector<std::pair<std::vector<ImVec2>, bool>>& out)
{
    const char* p   = d.c_str();
    const auto  skip = [&] { while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ',')) ++p; };
    const auto  number = [&](float& v) {
        skip();
        char* end = nullptr;
        v = std::strtof(p, &end);
        if (end == p) return false;
        p = end;
        return true;
    };
    std::vector<ImVec2> cur;
    ImVec2 pos{}, start{}, last_ctrl{};
    char   cmd = 0, prev = 0;
    const auto flush = [&](bool closed) {
        if (cur.size() >= 2) out.emplace_back(std::move(cur), closed);
        cur.clear();
    };
    const auto cubic = [&](ImVec2 c1, ImVec2 c2, ImVec2 e) {
        for (int i = 1; i <= 12; ++i) {
            const float t = i / 12.0f, u = 1 - t;
            cur.emplace_back(u * u * u * pos.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * e.x,
                             u * u * u * pos.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * e.y);
        }
        last_ctrl = c2;
        pos       = e;
    };
    const auto quad = [&](ImVec2 c, ImVec2 e) {
        for (int i = 1; i <= 10; ++i) {
            const float t = i / 10.0f, u = 1 - t;
            cur.emplace_back(u * u * pos.x + 2 * u * t * c.x + t * t * e.x, u * u * pos.y + 2 * u * t * c.y + t * t * e.y);
        }
        last_ctrl = c;
        pos       = e;
    };
    for (;;) {
        skip();
        if (!*p) break;
        if (std::isalpha(static_cast<unsigned char>(*p))) cmd = *p++;
        else if (!cmd) break;
        const bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
        const ImVec2 base = rel ? pos : ImVec2(0, 0);
        const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));
        float v[7];
        const auto read = [&](int n) { for (int i = 0; i < n; ++i) if (!number(v[i])) return false; return true; };
        const bool smooth_prev = prev == 'C' || prev == 'S' || prev == 'Q' || prev == 'T';
        if (up == 'Z') {
            if (!cur.empty()) cur.push_back(start);
            flush(true);
            pos  = start;
            prev = 'Z';
            cmd  = 0;
            continue;
        }
        bool ok = true;
        switch (up) {
        case 'M':
            if ((ok = read(2))) {
                flush(false);
                pos = start = ImVec2(base.x + v[0], base.y + v[1]);
                cur.push_back(pos);
                cmd = rel ? 'l' : 'L';   // following pairs are line-tos
            }
            break;
        case 'L':
            if ((ok = read(2))) { pos = ImVec2(base.x + v[0], base.y + v[1]); cur.push_back(pos); }
            break;
        case 'H':
            if ((ok = read(1))) { pos.x = (rel ? pos.x : 0.0f) + v[0]; cur.push_back(pos); }
            break;
        case 'V':
            if ((ok = read(1))) { pos.y = (rel ? pos.y : 0.0f) + v[0]; cur.push_back(pos); }
            break;
        case 'C':
            if ((ok = read(6)))
                cubic(ImVec2(base.x + v[0], base.y + v[1]), ImVec2(base.x + v[2], base.y + v[3]), ImVec2(base.x + v[4], base.y + v[5]));
            break;
        case 'S':
            if ((ok = read(4))) {
                const ImVec2 c1 = smooth_prev ? ImVec2(2 * pos.x - last_ctrl.x, 2 * pos.y - last_ctrl.y) : pos;
                cubic(c1, ImVec2(base.x + v[0], base.y + v[1]), ImVec2(base.x + v[2], base.y + v[3]));
            }
            break;
        case 'Q':
            if ((ok = read(4))) quad(ImVec2(base.x + v[0], base.y + v[1]), ImVec2(base.x + v[2], base.y + v[3]));
            break;
        case 'T':
            if ((ok = read(2))) {
                const ImVec2 c = smooth_prev ? ImVec2(2 * pos.x - last_ctrl.x, 2 * pos.y - last_ctrl.y) : pos;
                quad(c, ImVec2(base.x + v[0], base.y + v[1]));
            }
            break;
        case 'A':
            if ((ok = read(7))) { pos = ImVec2(base.x + v[5], base.y + v[6]); cur.push_back(pos); }
            break;
        default: ok = false;
        }
        if (!ok) break;
        if (cur.empty()) cur.push_back(pos);
        prev = up;
    }
    flush(false);
}

std::vector<ImVec2> parse_points(const std::string& s)
{
    std::vector<ImVec2> pts;
    const char* p = s.c_str();
    for (;;) {
        char* end = nullptr;
        while (*p == ',' || std::isspace(static_cast<unsigned char>(*p))) ++p;
        const float x = std::strtof(p, &end);
        if (end == p) break;
        p = end;
        while (*p == ',' || std::isspace(static_cast<unsigned char>(*p))) ++p;
        const float y = std::strtof(p, &end);
        if (end == p) break;
        p = end;
        pts.emplace_back(x, y);
    }
    return pts;
}

} // namespace

std::ostream& operator<<(std::ostream& os, const SvgShape& s)
{
    return os << "SvgShape{kind " << static_cast<int>(s.kind) << ", " << s.pts.size() << " pts}";
}

std::ostream& operator<<(std::ostream& os, const SvgDocument& d)
{
    return os << "SvgDocument{" << d.width << "x" << d.height << ", " << d.shapes.size() << " shapes"
              << (d.error.empty() ? "" : ", error " + d.error) << "}";
}

SvgDocument SvgDocument::parse(const std::string& text)
{
    SvgDocument doc;
    std::map<std::string, int> clip_ids;
    // pass 0: clip paths (may be used before they are defined), pass 1: shapes
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<Style> stack{Style{}};
        std::string        in_clip;   // id of the open <clipPath>
        bool               seen_svg = false;
        std::size_t        pos = 0;
        while ((pos = text.find('<', pos)) != std::string::npos) {
            if (text.compare(pos, 4, "<!--") == 0) {
                const auto e = text.find("-->", pos);
                pos = e == std::string::npos ? text.size() : e + 3;
                continue;
            }
            if (text.compare(pos, 2, "<?") == 0 || text.compare(pos, 2, "<!") == 0) {
                const auto e = text.find('>', pos);
                pos = e == std::string::npos ? text.size() : e + 1;
                continue;
            }
            if (text.compare(pos, 2, "</") == 0) {
                const auto e    = text.find('>', pos);
                const std::string name = trim(text.substr(pos + 2, e == std::string::npos ? 0 : e - pos - 2));
                if (name == "clipPath") in_clip.clear();
                if (stack.size() > 1) stack.pop_back();
                pos = e == std::string::npos ? text.size() : e + 1;
                continue;
            }
            // <name attr="v" ...> or />
            std::size_t i = pos + 1;
            while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])) && text[i] != '>' && text[i] != '/') ++i;
            const std::string name = text.substr(pos + 1, i - pos - 1);
            Attrs attrs;
            bool  self_close = false;
            while (i < text.size() && text[i] != '>') {
                if (text[i] == '/') { self_close = true; ++i; continue; }
                if (std::isspace(static_cast<unsigned char>(text[i]))) { ++i; continue; }
                const std::size_t k0 = i;
                while (i < text.size() && text[i] != '=' && text[i] != '>' && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
                const std::string key = text.substr(k0, i - k0);
                while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
                if (i < text.size() && text[i] == '=') {
                    ++i;
                    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
                    const char q = i < text.size() ? text[i] : '"';
                    if (q == '"' || q == '\'') {
                        const auto e = text.find(q, i + 1);
                        attrs[key] = unescape(text.substr(i + 1, e == std::string::npos ? std::string::npos : e - i - 1));
                        i = e == std::string::npos ? text.size() : e + 1;
                    }
                } else if (!key.empty()) {
                    attrs[key] = "";
                }
            }
            pos = i < text.size() ? i + 1 : text.size();
            merge_style(attrs);
            const auto at = [&](const char* k) { const auto it = attrs.find(k); return it == attrs.end() ? std::string{} : it->second; };
            const Style st = apply(stack.back(), attrs, clip_ids);

            // text content up to </text> (inner tags like <tspan> are dropped)
            std::string content;
            if (name == "text" && !self_close) {
                const auto e = text.find("</text>", pos);
                std::string raw = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
                for (std::size_t t = 0; t < raw.size();) {
                    if (raw[t] == '<') { const auto c = raw.find('>', t); t = c == std::string::npos ? raw.size() : c + 1; }
                    else content += raw[t++];
                }
                content    = trim(unescape(content));
                pos        = e == std::string::npos ? text.size() : e + 7;
                self_close = true;   // closing tag consumed
            }

            if (name == "svg" && !seen_svg) {
                seen_svg = true;
                if (pass == 1) {
                    doc.width  = num(at("width"));
                    doc.height = num(at("height"));
                    const auto vb = parse_points(at("viewBox"));
                    if (vb.size() == 2) {
                        doc.origin = vb[0];
                        doc.width  = vb[1].x;
                        doc.height = vb[1].y;
                    }
                }
            } else if (name == "clipPath") {
                if (!self_close) in_clip = at("id");
            } else if (!in_clip.empty()) {
                if (pass == 0 && name == "rect" && !clip_ids.contains(in_clip)) {
                    const float x = num(at("x")), y = num(at("y"));
                    clip_ids[in_clip] = static_cast<int>(doc.clips.size());
                    doc.clips.emplace_back(ImVec2(x, y), ImVec2(x + num(at("width")), y + num(at("height"))));
                }
            } else if (pass == 1 && name != "defs" && name != "g" && name != "title" && name != "desc") {
                SvgShape s;
                const float op = st.opacity;
                s.fill     = with_alpha(st.fill, op * num(at("fill-opacity"), 1.0f));
                s.stroke   = with_alpha(st.stroke, op * num(at("stroke-opacity"), 1.0f));
                s.stroke_w = st.stroke_w;
                s.clip     = st.clip;
                bool add   = true;
                if (name == "rect") {
                    s.kind = SvgShape::Kind::Rect;
                    const float x = num(at("x")), y = num(at("y"));
                    s.a  = ImVec2(x, y);
                    s.b  = ImVec2(x + num(at("width")), y + num(at("height")));
                    s.rx = num(at("rx"), num(at("ry")));
                    // a rect covering the whole picture = background
                    if (doc.shapes.empty() && s.a.x <= doc.origin.x && s.a.y <= doc.origin.y &&
                        s.b.x >= doc.origin.x + doc.width && s.b.y >= doc.origin.y + doc.height && s.fill)
                        doc.background = s.fill;
                } else if (name == "line") {
                    s.pts  = {ImVec2(num(at("x1")), num(at("y1"))), ImVec2(num(at("x2")), num(at("y2")))};
                    s.fill = 0;
                } else if (name == "polyline" || name == "polygon") {
                    s.pts    = parse_points(at("points"));
                    s.closed = name == "polygon";
                    if (!s.closed) s.fill = 0;
                } else if (name == "circle" || name == "ellipse") {
                    s.kind = SvgShape::Kind::Circle;
                    s.a    = ImVec2(num(at("cx")), num(at("cy")));
                    const float r = num(at("r"));
                    s.b    = name == "circle" ? ImVec2(r, r) : ImVec2(num(at("rx")), num(at("ry")));
                } else if (name == "path") {
                    std::vector<std::pair<std::vector<ImVec2>, bool>> subs;
                    parse_path(at("d"), subs);
                    for (auto& [pts, closed] : subs) {
                        SvgShape sub = s;
                        sub.pts      = std::move(pts);
                        sub.closed   = closed;
                        doc.shapes.push_back(std::move(sub));
                    }
                    add = false;
                } else if (name == "text") {
                    s.kind      = SvgShape::Kind::Text;
                    s.a         = ImVec2(num(at("x")), num(at("y")));
                    s.text      = content;
                    s.font_size = st.font_size;
                    s.anchor    = st.anchor;
                    s.bold      = st.bold;
                    add         = !content.empty();
                } else {
                    add = false;   // unknown element (image, use, ...)
                }
                if (add) doc.shapes.push_back(std::move(s));
            }
            if (!self_close) stack.push_back(st);
        }
        if (pass == 1 && !seen_svg) doc.error = "not an SVG file";
    }
    if (doc.error.empty() && (doc.width <= 0.0f || doc.height <= 0.0f)) {   // no size: bounding box of the shapes
        ImVec2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
        const auto grow = [&](ImVec2 p) { lo = ImVec2(std::min(lo.x, p.x), std::min(lo.y, p.y)); hi = ImVec2(std::max(hi.x, p.x), std::max(hi.y, p.y)); };
        for (const auto& s : doc.shapes) {
            for (const auto& p : s.pts) grow(p);
            if (s.kind != SvgShape::Kind::Poly) { grow(s.a); grow(s.kind == SvgShape::Kind::Rect ? s.b : s.a); }
        }
        if (lo.x < hi.x && lo.y < hi.y) { doc.origin = lo; doc.width = hi.x - lo.x; doc.height = hi.y - lo.y; }
        else { doc.width = doc.height = 100.0f; }
    }
    return doc;
}

SvgDocument SvgDocument::load(const std::filesystem::path& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        SvgDocument d;
        d.error = "cannot open " + path.string();
        return d;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse(ss.str());
}

std::ostream& operator<<(std::ostream& os, const SvgViewer& v)
{
    return os << "SvgViewer{" << v.current_.string() << ", " << v.doc_ << "}";
}

SvgViewer& svg_viewer()
{
    static SvgViewer viewer;
    return viewer;
}

void SvgViewer::open(const std::filesystem::path& path)
{
    current_ = path;
    doc_     = SvgDocument::load(path);
    std::error_code ec;
    mtime_ = std::filesystem::last_write_time(path, ec);
    std::erase(files_, path);
    files_.insert(files_.begin(), path);
    if (files_.size() > 20) files_.pop_back();
    visible_  = true;
    focus_    = true;
    want_fit_ = true;
}

void SvgViewer::fit(ImVec2 canvas)
{
    if (doc_.width <= 0.0f || doc_.height <= 0.0f) return;
    const float pad = 16.0f;
    zoom_ = std::max(0.01f, std::min((canvas.x - 2 * pad) / doc_.width, (canvas.y - 2 * pad) / doc_.height));
    pan_  = ImVec2((canvas.x - doc_.width * zoom_) * 0.5f, (canvas.y - doc_.height * zoom_) * 0.5f);
}

void SvgViewer::render()
{
    if (want_dialog_) {
        want_dialog_ = false;
        browser_.open("Open SVG", FileBrowser::Mode::Open, {".svg"}, current_);
    }
    if (const auto chosen = browser_.render()) open(*chosen);
    if (!visible_) return;

    // reload when the file changes (a new export to the same name)
    if (static double next = 0.0; ImGui::GetTime() > next && !current_.empty()) {
        next = ImGui::GetTime() + 1.0;
        std::error_code ec;
        if (const auto t = std::filesystem::last_write_time(current_, ec); !ec && t != mtime_) {
            mtime_ = t;
            doc_   = SvgDocument::load(current_);
        }
    }

    if (focus_) {
        ImGui::SetNextWindowFocus();
        focus_ = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x * 0.6f, vp->WorkSize.y * 0.6f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.2f, vp->WorkPos.y + vp->WorkSize.y * 0.2f),
                            ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("SVG Viewer###svg_viewer", &visible_, ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    // toolbar
    if (ImGui::Button("Open...")) want_dialog_ = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
    const std::string cur_name = current_.empty() ? std::string("-") : current_.filename().string();
    if (ImGui::BeginCombo("##svg_files", cur_name.c_str())) {
        std::optional<std::filesystem::path> pick;
        for (const auto& f : files_)
            if (ImGui::Selectable(f.filename().string().c_str(), f == current_)) pick = f;
            else if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.string().c_str());
        ImGui::EndCombo();
        if (pick) open(*pick);
    }
    if (ImGui::IsItemHovered() && !current_.empty()) ImGui::SetTooltip("%s", current_.string().c_str());
    ImGui::SameLine();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (ImGui::Button("Fit")) want_fit_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Whole picture  [Space / double-click]");
    ImGui::SameLine();
    if (ImGui::Button("100%")) {
        const float c = 0.5f;
        pan_  = ImVec2(pan_.x + (avail.x * c - pan_.x) * (1.0f - 1.0f / zoom_), pan_.y + (avail.y * c - pan_.y) * (1.0f - 1.0f / zoom_));
        zoom_     = 1.0f;
        auto_fit_ = false;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%.0f %%   wheel = zoom, drag = pan", zoom_ * 100.0f);
    if (!doc_.error.empty()) {
        ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.2f, 1.0f), "%s", doc_.error.c_str());
        ImGui::End();
        return;
    }

    // canvas
    const ImVec2 c0   = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    if (size.x < 20.0f || size.y < 20.0f) {
        ImGui::End();
        return;
    }
    ImGui::InvisibleButton("##svg_canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO&   io      = ImGui::GetIO();
    // fitted view follows the window size until the user zooms / pans (not in the first frame: no final size yet)
    if ((want_fit_ || (auto_fit_ && (size.x != last_size_.x || size.y != last_size_.y))) && !ImGui::IsWindowAppearing()) {
        fit(size);
        want_fit_ = false;
        auto_fit_ = true;
    }
    last_size_ = size;
    if (hovered && io.MouseWheel != 0.0f) {
        const float  nz = std::clamp(zoom_ * std::pow(1.15f, io.MouseWheel), 0.02f, 80.0f);
        const ImVec2 m(io.MousePos.x - c0.x, io.MousePos.y - c0.y);
        pan_  = ImVec2(m.x - (m.x - pan_.x) * nz / zoom_, m.y - (m.y - pan_.y) * nz / zoom_);
        zoom_ = nz;
        auto_fit_ = false;
    }
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) ||
                                  ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f) ||
                                  ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)))
    {
        pan_      = ImVec2(pan_.x + io.MouseDelta.x, pan_.y + io.MouseDelta.y);
        auto_fit_ = false;
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) want_fit_ = true;
    if (ImGui::IsWindowFocused() && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false)) want_fit_ = true;

    ImDrawList*  dl = ImGui::GetWindowDrawList();
    const ImVec2 c1(c0.x + size.x, c0.y + size.y);
    dl->PushClipRect(c0, c1, true);
    dl->AddRectFilled(c0, c1, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const auto map = [&](ImVec2 p) {
        return ImVec2(c0.x + pan_.x + (p.x - doc_.origin.x) * zoom_, c0.y + pan_.y + (p.y - doc_.origin.y) * zoom_);
    };
    {   // page shadow + page
        const ImVec2 p0 = map(doc_.origin), p1 = map(ImVec2(doc_.origin.x + doc_.width, doc_.origin.y + doc_.height));
        dl->AddRectFilled(ImVec2(p0.x + 4, p0.y + 4), ImVec2(p1.x + 4, p1.y + 4), IM_COL32(0, 0, 0, 50));
        dl->AddRectFilled(p0, p1, doc_.background ? doc_.background : IM_COL32(255, 255, 255, 255));
    }
    ImFont*             font = ImGui::GetFont();
    std::vector<ImVec2> buf;
    for (const auto& s : doc_.shapes) {
        const bool clipped = s.clip >= 0 && s.clip < static_cast<int>(doc_.clips.size());
        if (clipped) dl->PushClipRect(map(doc_.clips[static_cast<std::size_t>(s.clip)].first),
                                      map(doc_.clips[static_cast<std::size_t>(s.clip)].second), true);
        const float sw = std::max(1.0f, s.stroke_w * zoom_);
        switch (s.kind) {
        case SvgShape::Kind::Rect: {
            const ImVec2 a = map(s.a), b = map(s.b);
            if (s.fill) dl->AddRectFilled(a, b, s.fill, s.rx * zoom_);
            if (s.stroke) dl->AddRect(a, b, s.stroke, s.rx * zoom_, 0, sw);
            break;
        }
        case SvgShape::Kind::Circle: {
            buf.clear();
            for (int i = 0; i < 48; ++i) {
                const float t = static_cast<float>(i) / 48.0f * 6.2831853f;
                buf.push_back(map(ImVec2(s.a.x + s.b.x * std::cos(t), s.a.y + s.b.y * std::sin(t))));
            }
            if (s.fill) dl->AddConvexPolyFilled(buf.data(), static_cast<int>(buf.size()), s.fill);
            if (s.stroke) dl->AddPolyline(buf.data(), static_cast<int>(buf.size()), s.stroke, ImDrawFlags_Closed, sw);
            break;
        }
        case SvgShape::Kind::Poly: {
            buf.clear();
            for (std::size_t i = 0; i < s.pts.size(); ++i) {   // points under a pixel apart: spikes at thick joins
                const ImVec2 q = map(s.pts[i]);
                if (!buf.empty() && i + 1 < s.pts.size() && std::abs(q.x - buf.back().x) < 0.8f && std::abs(q.y - buf.back().y) < 0.8f)
                    continue;
                buf.push_back(q);
            }
            if (s.fill && s.closed && buf.size() >= 3) dl->AddConvexPolyFilled(buf.data(), static_cast<int>(buf.size()), s.fill);
            if (s.stroke) dl->AddPolyline(buf.data(), static_cast<int>(buf.size()), s.stroke, s.closed ? ImDrawFlags_Closed : 0, sw);
            break;
        }
        case SvgShape::Kind::Text: {
            const float fs = s.font_size * zoom_;
            if (fs < 3.0f || !s.fill) break;
            const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, s.text.c_str());
            ImVec2       p  = map(s.a);
            p.x -= s.anchor == 1 ? ts.x * 0.5f : s.anchor == 2 ? ts.x : 0.0f;
            p.y -= fs * (font->Ascent / std::max(font->FontSize, 1.0f));   // y is the baseline
            dl->AddText(font, fs, p, s.fill, s.text.c_str());
            if (s.bold) dl->AddText(font, fs, ImVec2(p.x + std::max(0.6f, fs * 0.04f), p.y), s.fill, s.text.c_str());
            break;
        }
        }
        if (clipped) dl->PopClipRect();
    }
    dl->PopClipRect();
    ImGui::End();
}
