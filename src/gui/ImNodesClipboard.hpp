#pragma once
// Ctrl+C / Ctrl+V of blocks in an imnodes editor. Node = struct with id, x, y (unscaled editor position);
// Link = struct with from_node, from_port, to_node, to_port. Links between copied blocks are copied too.

#include <imgui.h>
#include <imnodes.h>

#include <algorithm>
#include <optional>
#include <ostream>
#include <sstream>
#include <format>
#include <string>
#include <vector>

template <class Node, class Link>
class ImNodesClipboard {
public:
    // After EndNodeEditor(): Ctrl+C / Ctrl+V while the editor window has focus and no text field is active.
    bool want_copy() const { return keys_ok() && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C); }
    bool want_paste() const { return keys_ok() && !nodes_.empty() && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V); }
    bool empty() const { return nodes_.empty(); }

    // Copies the selected blocks (and the links between them). Returns the number of blocks.
    std::size_t copy_selected(const std::vector<Node>& nodes, const std::vector<Link>& links)
    {
        std::vector<int> ids(static_cast<std::size_t>(ImNodes::NumSelectedNodes()));
        if (ids.empty()) return 0;
        ImNodes::GetSelectedNodes(ids.data());
        nodes_.clear();
        links_.clear();
        for (const auto& n : nodes)
            if (std::ranges::contains(ids, n.id)) nodes_.push_back(n);
        for (const auto& l : links)
            if (std::ranges::contains(ids, l.from_node) && std::ranges::contains(ids, l.to_node)) links_.push_back(l);
        pastes_ = 0;
        return nodes_.size();
    }

    // Adds a copy of the clipboard: new ids from next_id, top-left block at `at` (editor position, e.g. the mouse),
    // else shifted against the original. fix(copy, original) adjusts a copy (unique names, free channels ...);
    // keep_link(link) drops links the copies cannot carry. The new blocks get selected in the next frame.
    template <class Fix, class KeepLink>
    void paste(std::vector<Node>& nodes, std::vector<Link>& links, int& next_id, std::optional<ImVec2> at, Fix fix,
               KeepLink keep_link)
    {
        for (const auto& n : nodes) next_id = std::max(next_id, n.id + 1);
        float min_x = nodes_.front().x, min_y = nodes_.front().y;
        for (const auto& n : nodes_) {
            min_x = std::min(min_x, n.x);
            min_y = std::min(min_y, n.y);
        }
        ++pastes_;
        const float dx = at ? at->x - min_x : 30.0f * pastes_;
        const float dy = at ? at->y - min_y : 30.0f * pastes_;
        std::vector<std::pair<int, int>> map;   // old id -> new id
        select_.clear();
        for (const auto& o : nodes_) {
            Node n = o;
            n.id   = next_id++;
            n.x    = o.x + dx;
            n.y    = o.y + dy;
            fix(n, o);
            map.emplace_back(o.id, n.id);
            select_.push_back(n.id);
            nodes.push_back(std::move(n));
        }
        const auto new_id = [&](int old) {
            for (const auto& [a, b] : map) if (a == old) return b;
            return -1;
        };
        for (auto l : links_) {
            l.from_node = new_id(l.from_node);
            l.to_node   = new_id(l.to_node);
            if (keep_link(l)) links.push_back(l);
        }
    }

    // After EndNodeEditor(), before handling a new paste: selects the blocks pasted in the previous frame
    // (imnodes knows them only once they were drawn).
    void select_pasted(const std::vector<Node>& nodes)
    {
        if (select_.empty()) return;
        if (std::ranges::all_of(select_, [&](int id) { return std::ranges::contains(nodes, id, &Node::id); })) {
            ImNodes::ClearNodeSelection();
            ImNodes::ClearLinkSelection();
            for (int id : select_) ImNodes::SelectNode(id);
        }
        select_.clear();
    }

    // "name" -> "name 2", "name 3" ... (first one not in `taken`); empty stays empty.
    template <class Taken>
    static std::string unique_name(const std::string& name, Taken taken)
    {
        if (name.empty() || !taken(name)) return name;
        std::string base = name;   // "scope 2" -> base "scope"
        if (const auto sp = base.find_last_of(' '); sp != std::string::npos && sp + 1 < base.size() &&
                                                    std::ranges::all_of(base.substr(sp + 1), [](char c) { return c >= '0' && c <= '9'; }))
            base.resize(sp);
        for (int i = 2;; ++i)
            if (std::string c = std::format("{} {}", base, i); !taken(c)) return c;
    }

    friend std::ostream& operator<<(std::ostream& os, const ImNodesClipboard& c)
    {
        return os << "ImNodesClipboard{" << c.nodes_.size() << " blocks, " << c.links_.size() << " links}";
    }

private:
    static bool keys_ok()
    {
        return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
    }

    std::vector<Node> nodes_;
    std::vector<Link> links_;
    std::vector<int>  select_;
    int               pastes_       = 0;
};

template <class Node, class Link>
struct std::formatter<ImNodesClipboard<Node, Link>> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ImNodesClipboard<Node, Link>& c, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << c;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
