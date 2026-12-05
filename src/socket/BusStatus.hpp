#pragma once

// Bus errors of the CAN channels, by caneo interface name. Written by the channel implementations (SocketCAN
// error frames, PCAN-Basic status / error frames, Vector chip state / error events, and remote channels through
// gRPC) from their own threads, read by the GUI (trace footer) - all functions are thread-safe.

#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>

namespace bus {

// Error state of the CAN controller (ISO 11898): active = normal, warning = an error counter >= 96,
// passive = >= 128, bus off = TX counter > 255 (the controller no longer takes part in the bus).
enum class State : uint8_t { unknown = 0, active = 1, warning = 2, passive = 3, bus_off = 4 };

const char* state_text(State s);
std::ostream& operator<<(std::ostream& os, State s);

struct Status {
    State    state        = State::unknown;
    uint64_t error_frames = 0;    // error events (error frames, protocol errors) since the channel was opened
    int      tx_errors    = -1;   // controller error counters, -1 = not reported
    int      rx_errors    = -1;
    std::string                           last_error;   // e.g. "stuff error", "no ACK", "bus off"
    std::chrono::system_clock::time_point last_time{};  // of last_error (epoch = never)

    bool problem() const { return state == State::warning || state == State::passive || state == State::bus_off; }
    bool any() const { return problem() || error_frames > 0 || last_time.time_since_epoch().count() != 0; }

    friend std::ostream& operator<<(std::ostream& os, const Status& s);
};

// The controller state changed (or was reported again; only changes are recorded). Counters -1 = keep.
void report_state(const std::string& iface, State s, int tx_errors = -1, int rx_errors = -1);
// One error event (error frame, protocol error, ...). `what` = short English description.
void report_error(const std::string& iface, const std::string& what, int tx_errors = -1, int rx_errors = -1);
// Channel (re)opened / reset: forget everything about it.
void reset(const std::string& iface);
// Forget the recorded errors but keep the current state ("Clear" in the trace).
void clear_errors(const std::string& iface);

std::optional<Status> get(const std::string& iface);

// Called (on the reporting thread) after every change: `what` is the error of a report_error(), empty for a
// state change. Used by the gRPC server to forward the bus errors of its channels. One listener; {} removes it.
using Listener = std::function<void(const std::string& iface, const Status& status, const std::string& what)>;
void set_listener(Listener fn);

// Prints state changes and (at most once per second and channel) error events to stderr. On by default;
// the TUI turns it off (the terminal belongs to ftxui).
void set_verbose(bool on);

}   // namespace bus

template <>
struct std::formatter<bus::Status> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const bus::Status& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};

template <>
struct std::formatter<bus::State> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const bus::State& obj, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{}", bus::state_text(obj));
    }
};
