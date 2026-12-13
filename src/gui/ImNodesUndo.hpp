#pragma once
// Ctrl+Z / Ctrl+Y (Ctrl+Shift+Z) for an imnodes editor. Spec = struct with `nodes` (id, x, y, operator==) and
// `links` (operator==). update() is called once per frame after all edits of the frame; it compares the spec with
// the last committed state and records one undo step per finished change: a drag, a typed value or a slider
// becomes one step once the mouse is up and no widget is active. Node positions within half a pixel count as equal
// (the editor reads them back from imnodes every frame).

#include <imgui.h>
#include <imnodes.h>

#include <cmath>
#include <cstddef>
#include <format>
#include <ostream>
#include <sstream>
#include <vector>

template <class Spec>
class ImNodesUndo {
public:
    static constexpr std::size_t MAX_STEPS = 100;

    // Returns true when the spec was replaced (undo / redo): the caller pushes the node positions into imnodes again.
    // keys: the editor has focus (Ctrl+Z / Ctrl+Y are only read then).
    bool update(Spec& spec, bool keys)
    {
        if (!valid_ || skip_ > 0) {   // first frame, after reset() or right after an undo: adopt
            last_  = spec;
            valid_ = true;
            if (skip_ > 0) --skip_;
            return false;
        }
        const ImGuiIO& io = ImGui::GetIO();
        if (keys && !io.WantTextInput) {
            const bool redo_key = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
                                  ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z);
            const bool undo_key = !redo_key && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z);
            if (undo_key || redo_key) {
                commit(spec);   // a change still in progress becomes its own step first
                auto& from = undo_key ? undo_ : redo_;
                auto& to   = undo_key ? redo_ : undo_;
                if (from.empty()) return false;
                to.push_back(spec);
                spec = std::move(from.back());
                from.pop_back();
                last_ = spec;
                skip_ = 2;   // positions come back from imnodes rounded
                ImNodes::ClearNodeSelection();
                ImNodes::ClearLinkSelection();
                return true;
            }
        }
        // still dragging / typing: one step when it is finished
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsAnyItemActive()) return false;
        commit(spec);
        return false;
    }

    // Another document is shown (other flow, config loaded): history is dropped.
    void reset()
    {
        undo_.clear();
        redo_.clear();
        valid_ = false;
    }

    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }

    friend std::ostream& operator<<(std::ostream& os, const ImNodesUndo& u)
    {
        return os << "ImNodesUndo{" << u.undo_.size() << " undo, " << u.redo_.size() << " redo}";
    }

private:
    static bool same(const Spec& a, const Spec& b)
    {
        if (a.links != b.links || a.nodes.size() != b.nodes.size()) return false;
        for (std::size_t i = 0; i < a.nodes.size(); ++i) {
            auto n = b.nodes[i];
            if (std::abs(n.x - a.nodes[i].x) < 0.5f && std::abs(n.y - a.nodes[i].y) < 0.5f) {
                n.x = a.nodes[i].x;
                n.y = a.nodes[i].y;
            }
            if (!(n == a.nodes[i])) return false;
        }
        // the rest of the spec (name, step ...): compare with the nodes / links of `a`
        Spec rest = b;
        rest.nodes = a.nodes;
        rest.links = a.links;
        return rest == a;
    }

    void commit(const Spec& spec)
    {
        if (same(last_, spec)) return;
        undo_.push_back(last_);
        if (undo_.size() > MAX_STEPS) undo_.erase(undo_.begin());
        redo_.clear();
        last_ = spec;
    }

    std::vector<Spec> undo_, redo_;
    Spec              last_{};
    bool              valid_ = false;
    int               skip_  = 0;
};

template <class Spec>
struct std::formatter<ImNodesUndo<Spec>> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ImNodesUndo<Spec>& u, std::format_context& ctx) const
    {
        std::ostringstream os;
        os << u;
        return std::format_to(ctx.out(), "{}", os.str());
    }
};
