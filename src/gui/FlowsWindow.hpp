#pragma once

#include "AppState.hpp"
#include "Window.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <ostream>
#include <sstream>

class FlowEditorWindow;

// "Flows" (tab next to Graphs): all live flows as tiles (play / stop, name, state, blocks) + a big "+".
// A click replaces the tiles with the flow editor of that flow; its home button brings the tiles back.
// The window id "###flows_tab" is new, so an old layout docks it next to Graphs once (see Gui).
// Guards and saved actions of older configs are converted to flows on load, so this is the one
// place for them.
class FlowsWindow : public Window {
public:
    FlowsWindow(AppState& state, FlowEditorWindow& editor) : state_(state), editor_(editor) {}

    const char* title() const override { return "Flows###flows_tab"; }
    void render() override;
    // Tiles instead of the editor (editor home button); front = also bring the window to the front.
    void show_tiles(bool front = false) { visible = true; editing_ = false; focus_ = focus_ || front; }
    // Shows the editor (its current flow: just opened / new / created) in this window and brings it to the front.
    void show_editor() { visible = true; editing_ = true; focus_ = true; }
    bool editing() const { return editing_; }

    // Diagram of a guard: CAN In (signal) -> Lua check -> Scopes.
    static FlowSpec guard_template(const std::string& iface, const std::string& msg, const std::string& signal);

    friend std::ostream& operator<<(std::ostream& os, const FlowsWindow&) { return os << "FlowsWindow"; }

private:
    AppState&         state_;
    FlowEditorWindow& editor_;
    bool              focus_   = false;
    bool              editing_ = false;   // editor instead of the tiles

    void open_editor(std::optional<std::size_t> idx);   // idx empty: the editor's current (new) flow
};

template <>
struct std::formatter<FlowsWindow> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const FlowsWindow& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
