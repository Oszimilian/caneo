#pragma once

// Docking blocks while dragging them (Simulink-like), shared by every imnodes editor so they all feel the same.
// Both gestures work the same way: while the block is dragged a blue preview shows what will happen (plus a hint
// at the mouse) and releasing the mouse does it. A snapped block is moved so the new link runs straight.
//   - snap: a pin of the dragged block near a matching pin of another block -> that link (take_snap())
//   - insert: a block without links dropped onto a link A -> B -> A -> block -> B (take_insert(), insert_into())
// The editor opens its nodes with begin_node and its attributes through begin_in / end_in / begin_out / end_out,
// so the pin positions of the frame are known (node border, attribute row); after EndNodeEditor it calls
// update() and then takes the results. highlighted(i) -> draw link i in the preview colour.
// Only blocks with no links of their own and at least one input and one output are inserted (can_insert).

#include <imgui.h>
#include <imnodes.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

class ImNodesInsert {
public:
    struct Link {
        int from_node = 0, from_attr = 0;
        int to_node = 0, to_attr = 0;
    };
    // node id + link index -> may the node go there? (ports, the editor's link rules)
    using CanInsert = std::function<bool(int node, std::size_t link)>;
    // Snap-connect: may out_attr -> in_attr be linked (allowed by the editor's rules, input still free)?
    struct Snap {
        std::function<bool(int out_attr, int in_attr)> can_link;
    };

    static constexpr ImU32 COLOR = IM_COL32(40, 150, 220, 255);   // preview colour of every editor

    void begin_frame()
    {
        pins_.clear();
        outs_.clear();
        pin_node_.clear();
    }

    // ImNodes::BeginNode that remembers the node (the pins sit on its left / right edge)
    void begin_node(int id)
    {
        ImNodes::BeginNode(id);
        node_ = id;
    }

    void begin_in(int attr, ImNodesPinShape shape = ImNodesPinShape_CircleFilled)
    {
        ImNodes::BeginInputAttribute(attr, shape);
        current_ = attr;
    }
    void end_in()
    {
        ImNodes::EndInputAttribute();
        remember(false);
    }
    void begin_out(int attr, ImNodesPinShape shape = ImNodesPinShape_CircleFilled)
    {
        ImNodes::BeginOutputAttribute(attr, shape);
        current_ = attr;
    }
    void end_out()
    {
        ImNodes::EndOutputAttribute();
        remember(true);
    }

    // Link to draw highlighted this frame (the block being dragged is over it).
    bool highlighted(std::size_t link) const { return hover_link_ && *hover_link_ == link; }

    // After ImNodes::EndNodeEditor(). `links` = the editor's links in its order (index = link id).
    void update(const std::vector<Link>& links, const CanInsert& can_insert, const Snap* snap = nullptr)
    {
        links_ = links;
        hover_link_.reset();
        // pin x = left (input) / right (output) border of its node, known after EndNodeEditor
        for (auto& [attr, pos] : pins_) {
            const int node = pin_node_[attr];
            pos.x = ImNodes::GetNodeScreenSpacePos(node).x + (outs_[attr] ? ImNodes::GetNodeDimensions(node).x : 0.0f);
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            press_node_ = -1;
            int id = -1;
            // only a press on the block itself (not on a pin: that draws a link)
            int pin = -1;
            if (ImNodes::IsNodeHovered(&id) && !ImNodes::IsPinHovered(&pin)) {
                press_node_ = id;
                press_pos_  = ImNodes::GetNodeGridSpacePos(id);
                held_.reset();
            }
        }
        if (press_node_ < 0) return;
        if (!std::ranges::any_of(pin_node_, [&](const auto& p) { return p.second == press_node_; })) {
            press_node_ = -1;   // deleted (or a block without pins: nothing to dock)
            return;
        }
        const bool moved = dist(ImNodes::GetNodeGridSpacePos(press_node_), press_pos_) > 3.0f;
        // Hysteresis: a proposed link stays while the button is held until its pins are RELEASE_FACTOR times the
        // snap distance apart; only then a new pair (or a link to insert into) is looked for.
        if (held_ && !(pins_.contains(held_->first) && pins_.contains(held_->second) &&
                       dist(pins_[held_->first], pins_[held_->second]) <= snap_distance() * RELEASE_FACTOR))
            held_.reset();
        if (!held_ && moved && snap) held_ = snap_pair(press_node_, *snap);
        const auto pair  = held_;
        const auto under = moved && !pair ? link_under(press_node_, can_insert) : std::nullopt;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {   // preview while dragging
            hover_link_ = under;
            if (pair) draw_snap(*pair);
            if (pair || under) {
                ImGui::BeginTooltip();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR), pair ? "release to connect" : "release to insert here");
                ImGui::EndTooltip();
            }
            return;
        }
        // released: do it and line the block up with the new connection
        if (pair) {
            snapped_ = pair;
            dock(press_node_, *pair);
        } else if (under) {   // stays where it was dropped (moving it could cover other blocks)
            inserted_ = std::make_pair(press_node_, *under);
        }
        press_node_ = -1;
        held_.reset();
    }

    // Snap distance (pin to pin) and how much further the pins may part before a proposed link is dropped.
    static float snap_distance() { return ImGui::GetFontSize() * 3.0f; }
    static constexpr float RELEASE_FACTOR = 3.0f;

    // After update(): the link a snap made on release, (out attr, in attr), once.
    std::optional<std::pair<int, int>> take_snap() { return std::exchange(snapped_, std::nullopt); }
    // After update(): a block dropped on a link, (node, link index), once -> the editor calls insert_into().
    std::optional<std::pair<int, std::size_t>> take_insert() { return std::exchange(inserted_, std::nullopt); }

    // Rewires links[idx] = A -> B into A -> node (input 0) and node (output 0) -> B. L: {from_node, from_port, to_node, to_port}.
    template <class L>
    static void insert_into(std::vector<L>& links, std::size_t idx, int node)
    {
        if (idx >= links.size()) return;
        const L old = links[idx];
        links.erase(links.begin() + static_cast<std::ptrdiff_t>(idx));
        L a = old, b = old;
        a.to_node   = node;
        a.to_port   = 0;
        b.from_node = node;
        b.from_port = 0;
        links.push_back(a);
        links.push_back(b);
    }

    // Does a block have any link? (blocks that are already wired are not inserted)
    template <class L>
    static bool has_links(const std::vector<L>& links, int node)
    {
        return std::ranges::any_of(links, [&](const L& l) { return l.from_node == node || l.to_node == node; });
    }

private:
    static float dist(ImVec2 a, ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
    static float gap() { return ImGui::GetFontSize() * 2.0f; }   // length of a docked link

    void remember(bool out)
    {
        // y of the attribute row; x is set in update() from the node rectangle (pins sit on the node border)
        pins_[current_]     = ImVec2(0, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
        outs_[current_]     = out;
        pin_node_[current_] = node_;
    }

    static void move_node(int node, ImVec2 delta)
    {
        const ImVec2 p = ImNodes::GetNodeScreenSpacePos(node);
        ImNodes::SetNodeScreenSpacePos(node, ImVec2(p.x + delta.x, p.y + delta.y));
    }

    // Snapped: the dragged pin moves level with the other one, a short straight link apart.
    void dock(int node, std::pair<int, int> link) const
    {
        const auto a = pins_.find(link.first), b = pins_.find(link.second);   // output, input
        if (a == pins_.end() || b == pins_.end()) return;
        const bool   dragged_out = pin_node_.at(link.first) == node;
        const ImVec2 mine  = dragged_out ? a->second : b->second;
        const ImVec2 other = dragged_out ? b->second : a->second;
        // output on the left of the input, `gap` apart
        const float want_x = dragged_out ? other.x - gap() : other.x + gap();
        move_node(node, ImVec2(want_x - mine.x, other.y - mine.y));
    }

    void draw_snap(std::pair<int, int> link) const
    {
        const auto a = pins_.find(link.first), b = pins_.find(link.second);
        if (a == pins_.end() || b == pins_.end()) return;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(a->second, b->second, COLOR, 3.0f);
        dl->AddCircle(a->second, ImGui::GetFontSize() * 0.45f, COLOR, 0, 2.0f);
        dl->AddCircle(b->second, ImGui::GetFontSize() * 0.45f, COLOR, 0, 2.0f);
    }

    // Closest pair (pin of the dragged node, opposite pin of another node) within snap distance.
    std::optional<std::pair<int, int>> snap_pair(int node, const Snap& snap) const
    {
        const float max_d = snap_distance();
        std::optional<std::pair<int, int>> best;
        float best_d = max_d;
        for (const auto& [a, pa] : pins_) {
            if (pin_node_.at(a) != node) continue;
            const bool a_out = outs_.at(a);
            for (const auto& [b, pb] : pins_) {
                if (outs_.at(b) == a_out || pin_node_.at(b) == node) continue;
                // an output docks to an input on its right (not behind the other block)
                if (a_out ? pb.x < pa.x - max_d * 0.5f : pa.x < pb.x - max_d * 0.5f) continue;
                const float d = dist(pa, pb);
                if (d >= best_d) continue;
                const int out_attr = a_out ? a : b, in_attr = a_out ? b : a;
                if (!snap.can_link(out_attr, in_attr)) continue;
                best   = std::make_pair(out_attr, in_attr);
                best_d = d;
            }
        }
        return best;
    }

    // The link whose curve runs through the block's rectangle (the one with the most samples inside).
    std::optional<std::size_t> link_under(int node, const CanInsert& can_insert) const
    {
        const ImVec2 pos = ImNodes::GetNodeScreenSpacePos(node), size = ImNodes::GetNodeDimensions(node);
        const ImVec2 lo(pos.x - 4, pos.y - 4), hi(pos.x + size.x + 4, pos.y + size.y + 4);
        std::optional<std::size_t> best;
        int best_hits = 0;
        for (std::size_t i = 0; i < links_.size(); ++i) {
            const auto& l = links_[i];
            if (l.from_node == node || l.to_node == node) continue;
            const auto a = pins_.find(l.from_attr), b = pins_.find(l.to_attr);
            if (a == pins_.end() || b == pins_.end()) continue;
            // the cubic bezier imnodes draws: control points a quarter of the length to the side
            const ImVec2 p0 = a->second, p3 = b->second;
            const float  off = 0.25f * dist(p0, p3);
            const ImVec2 p1(p0.x + off, p0.y), p2(p3.x - off, p3.y);
            int hits = 0;
            for (int k = 1; k < 32; ++k) {
                const float t = k / 32.0f, u = 1 - t;
                const float x = u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x;
                const float y = u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y;
                if (x >= lo.x && x <= hi.x && y >= lo.y && y <= hi.y) ++hits;
            }
            if (hits > best_hits && can_insert(node, i)) {
                best      = i;
                best_hits = hits;
            }
        }
        return best;
    }

    std::map<int, ImVec2>                       pins_;       // attribute id -> pin position (this frame)
    std::map<int, bool>                         outs_;       // attribute id -> output pin
    std::map<int, int>                          pin_node_;   // attribute id -> node
    int                                         node_ = 0;   // node between begin_node and the next one
    std::optional<std::pair<int, int>>          held_;       // proposed link while dragging (hysteresis)
    std::optional<std::pair<int, int>>          snapped_;    // released next to a pin: the link to make
    std::optional<std::pair<int, std::size_t>>  inserted_;   // released on a link: (node, link)
    std::vector<Link>                           links_;
    int                                         current_ = 0;
    int                                         press_node_ = -1;
    ImVec2                                      press_pos_{};
    std::optional<std::size_t>                  hover_link_;
};
