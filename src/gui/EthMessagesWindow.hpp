#pragma once

#include "Window.hpp"

#include <format>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>

class AppState;
class GraphWindow;

// ETH live view, laid out like the CAN trace: search bar, one row per stream and message type that was received / sent
// (a datagram shows up under every type of the .proto file it fits) with its fields as sub-rows.
// Right-click a field: plot it in an ETH graph (like the trace), double-click: plot it in the first graph.
// Hovering the message type shows the whole message as text.
class EthMessagesWindow : public Window {
public:
    EthMessagesWindow(AppState& state, GraphWindow& graphs) : state_(state), graphs_(graphs) {}

    const char* title() const override { return "ETH Messages"; }
    void        render() override;

    friend std::ostream& operator<<(std::ostream& os, const EthMessagesWindow& w)
    {
        return os << "EthMessagesWindow(" << w.search_ << ")";
    }

private:
    struct CtxSignal {
        std::string stream;
        std::string message;   // short type name (= CanFrame::msg_name of the stream's frames)
        std::string field;
    };

    void plot(const CtxSignal& s, std::optional<std::size_t> graph, int axis);
    void render_ctx_popup();

    AppState&                 state_;
    GraphWindow&              graphs_;
    std::string               search_;
    std::optional<CtxSignal>  ctx_;
    bool                      open_ctx_ = false;
};

template <>
struct std::formatter<EthMessagesWindow> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const EthMessagesWindow& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
