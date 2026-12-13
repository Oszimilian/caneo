#pragma once

// Drop a block onto a link to insert it there (Simulink-like), shared by every imnodes editor:
//   - the editor opens its nodes with begin_node and its attributes through begin_in / end_in / begin_out /
//     end_out, so the pin positions of the frame are known (node border, attribute row);
//   - after EndNodeEditor it calls update(): while a block is dragged the link under it is highlighted
//     (highlighted(i) -> push a link colour), when it is dropped there the block remembers that link;
//   - inside the block (after the title bar) node_button() draws a connect symbol; a click opens the question
//     "insert ... between A and B?" (popup(), called outside the editor) -> the editor rewires: insert_into().
// Only blocks with no links of their own and at least one input and one output are offered (can_insert).

#include <imgui.h>
#include <imnodes.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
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
    using NameOf    = std::function<std::string(int node)>;
    // Snap-connect: may out_attr -> in_attr be linked (e.g. input still free)?
    struct Snap {
        std::function<bool(int out_attr, int in_attr)> can_link;
    };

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
        // y of the attribute row; x is set in update() from the node rectangle (pins sit on the node border)
        pins_[current_]     = ImVec2(0, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
        outs_[current_]     = false;
        pin_node_[current_] = node_;
    }
    void begin_out(int attr, ImNodesPinShape shape = ImNodesPinShape_CircleFilled)
    {
        ImNodes::BeginOutputAttribute(attr, shape);
        current_ = attr;
    }
    void end_out()
    {
        ImNodes::EndOutputAttribute();
        pins_[current_]     = ImVec2(0, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
        outs_[current_]     = true;
        pin_node_[current_] = node_;
    }

    // Link to draw highlighted this frame (the block being dragged is over it).
    bool highlighted(std::size_t link) const { return hover_link_ && *hover_link_ == link; }

    // After ImNodes::EndNodeEditor(). `links` = the editor's links in its order (index = link id).
    // With `snap`: while a block is dragged, a pin near a matching pin of another block shows a preview line;
    // released there, take_snap() returns (out attr, in attr) = the link to create.
    void update(const std::vector<Link>& links, const CanInsert& can_insert,
                                              const Snap* snap = nullptr)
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
            if (ImNodes::IsNodeHovered(&id)) {
                press_node_ = id;
                press_pos_  = ImNodes::GetNodeGridSpacePos(id);
            }
        }
        if (press_node_ < 0) return;
        const bool moved = dist(ImNodes::GetNodeGridSpacePos(press_node_), press_pos_) > 3.0f;
        const auto pair  = moved && snap ? snap_pair(press_node_, *snap) : std::nullopt;
        const auto under = moved && !pair ? link_under(press_node_, can_insert) : std::nullopt;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            hover_link_ = under;
            if (pair) draw_snap(*pair);   // preview of the link that would be made
            return;
        }
        // released: snap -> link; else remember the link under the block (or forget an old offer)
        if (pair) {
            snapped_ = pair;
            offer_.erase(press_node_);
        } else if (moved) {
            if (under) offer_[press_node_] = endpoints(*under);
            else offer_.erase(press_node_);
        }
        press_node_ = -1;
    }

    // After update(): the link a snap made on release, (out attr, in attr), once.
    std::optional<std::pair<int, int>> take_snap() { return std::exchange(snapped_, std::nullopt); }

    // Inside the node, after EndNodeTitleBar(): the connect symbol when the block was dropped on a link.
    void node_button(int node)
    {
        const auto it = offer_.find(node);
        if (it == offer_.end()) return;
        if (!find_link(it->second)) {   // the link is gone
            offer_.erase(it);
            return;
        }
        const float  h  = ImGui::GetFrameHeight();
        const ImVec2 p  = ImGui::GetCursorScreenPos();
        ImGui::PushID(node);
        const bool clicked = ImGui::InvisibleButton("##insert", ImVec2(h * 4.2f, h));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        ImDrawList* dl  = ImGui::GetWindowDrawList();
        const ImU32 col = IM_COL32(40, 150, 220, 255);
        dl->AddRectFilled(p, ImVec2(p.x + h * 4.2f, p.y + h), hovered ? IM_COL32(40, 150, 220, 70) : IM_COL32(40, 150, 220, 35),
                          h * 0.25f);
        // connect symbol: o--o with an arrow into a box
        const float cy = p.y + h * 0.5f, r = h * 0.16f;
        dl->AddCircleFilled(ImVec2(p.x + h * 0.35f, cy), r, col);
        dl->AddLine(ImVec2(p.x + h * 0.35f, cy), ImVec2(p.x + h * 0.75f, cy), col, 2.0f);
        dl->AddRect(ImVec2(p.x + h * 0.75f, cy - h * 0.22f), ImVec2(p.x + h * 1.15f, cy + h * 0.22f), col, 2.0f, 0, 2.0f);
        dl->AddLine(ImVec2(p.x + h * 1.15f, cy), ImVec2(p.x + h * 1.55f, cy), col, 2.0f);
        dl->AddCircleFilled(ImVec2(p.x + h * 1.55f, cy), r, col);
        dl->AddText(ImVec2(p.x + h * 1.85f, p.y + (h - ImGui::GetFontSize()) * 0.5f), col, "insert?");
        if (hovered) ImGui::SetTooltip("Dropped on a connection: click to insert this block there");
        if (clicked) {
            ask_node_ = node;
            open_     = true;
        }
    }

    // Outside the editor (same ID scope as the editor window). Returns (node, link index) once confirmed.
    std::optional<std::pair<int, std::size_t>> popup(const NameOf& name_of)
    {
        constexpr const char* ID = "Insert block##imnodes_insert";
        if (open_) {
            ImGui::OpenPopup(ID);
            open_ = false;
        }
        std::optional<std::pair<int, std::size_t>> result;
        if (!ImGui::BeginPopup(ID)) return result;
        const auto it = offer_.find(ask_node_);
        const auto li = it != offer_.end() ? find_link(it->second) : std::nullopt;
        if (!li) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return result;
        }
        const auto& l = links_[*li];
        ImGui::Text("Insert \"%s\" between", name_of(ask_node_).c_str());
        ImGui::Text("  %s  ->  %s ?", name_of(l.from_node).c_str(), name_of(l.to_node).c_str());
        ImGui::Spacing();
        if (ImGui::Button("Insert")) {
            result = std::make_pair(ask_node_, *li);
            offer_.erase(ask_node_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("No")) {
            offer_.erase(ask_node_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return result;
    }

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

    // Does a block have any link? (blocks that are already wired are not offered)
    template <class L>
    static bool has_links(const std::vector<L>& links, int node)
    {
        return std::ranges::any_of(links, [&](const L& l) { return l.from_node == node || l.to_node == node; });
    }

private:
    static float dist(ImVec2 a, ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

    void draw_snap(std::pair<int, int> link) const
    {
        const auto a = pins_.find(link.first), b = pins_.find(link.second);
        if (a == pins_.end() || b == pins_.end()) return;
        ImDrawList* dl  = ImGui::GetWindowDrawList();
        const ImU32 col = IM_COL32(40, 150, 220, 255);
        dl->AddLine(a->second, b->second, col, 3.0f);
        dl->AddCircle(a->second, ImGui::GetFontSize() * 0.45f, col, 0, 2.0f);
        dl->AddCircle(b->second, ImGui::GetFontSize() * 0.45f, col, 0, 2.0f);
    }

    // Closest pair (pin of the dragged node, opposite pin of another node) within snap distance.
    std::optional<std::pair<int, int>> snap_pair(int node, const Snap& snap) const
    {
        const float max_d = ImGui::GetFontSize() * 1.5f;
        std::optional<std::pair<int, int>> best;
        float best_d = max_d;
        for (const auto& [a, pa] : pins_) {
            if (pin_node_.at(a) != node) continue;
            const bool a_out = outs_.at(a);
            for (const auto& [b, pb] : pins_) {
                if (outs_.at(b) == a_out || pin_node_.at(b) == node) continue;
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

    std::pair<int, int> endpoints(std::size_t i) const { return {links_[i].from_attr, links_[i].to_attr}; }
    std::optional<std::size_t> find_link(std::pair<int, int> ends) const
    {
        for (std::size_t i = 0; i < links_.size(); ++i)
            if (links_[i].from_attr == ends.first && links_[i].to_attr == ends.second) return i;
        return std::nullopt;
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

    std::map<int, ImVec2>              pins_;          // attribute id -> pin position (this frame)
    std::map<int, bool>                outs_;          // attribute id -> output pin
    std::map<int, int>                 pin_node_;      // attribute id -> node
    int                                node_ = 0;      // node between begin_node and the next one
    std::optional<std::pair<int, int>> snapped_;  // released next to a pin: the link to make
    std::vector<Link>                  links_;
    int                                current_ = 0;
    int                                press_node_ = -1;
    ImVec2                             press_pos_{};
    std::optional<std::size_t>         hover_link_;
    std::map<int, std::pair<int, int>> offer_;         // node -> link (from attr, to attr) it was dropped on
    int                                ask_node_ = -1;
    bool                               open_ = false;
};
