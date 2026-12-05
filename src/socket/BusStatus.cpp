#include "BusStatus.hpp"

#include "compat/print.hpp"

#include <atomic>
#include <map>
#include <mutex>

namespace bus {

namespace {

struct Entry {
    Status                                status;
    std::chrono::steady_clock::time_point last_print{};
};

std::mutex                   mutex;
std::map<std::string, Entry> entries;
Listener                     listener;   // guarded by mutex (copied before the call)
std::atomic<bool>            verbose{true};

void notify(const std::string& iface, const Status& s, const std::string& what)
{
    Listener fn;
    {
        std::lock_guard lock(mutex);
        fn = listener;
    }
    if (fn) fn(iface, s, what);
}

void set_counters(Status& s, int tx, int rx)
{
    if (tx >= 0) s.tx_errors = tx;
    if (rx >= 0) s.rx_errors = rx;
}

}   // namespace

const char* state_text(State s)
{
    switch (s) {
    case State::active:  return "error active";
    case State::warning: return "error warning";
    case State::passive: return "error passive";
    case State::bus_off: return "bus off";
    default:             return "unknown";
    }
}

std::ostream& operator<<(std::ostream& os, State s) { return os << state_text(s); }

std::ostream& operator<<(std::ostream& os, const Status& s)
{
    os << "bus::Status [" << s.state << ", " << s.error_frames << " error(s)";
    if (s.tx_errors >= 0) os << ", TEC " << s.tx_errors;
    if (s.rx_errors >= 0) os << ", REC " << s.rx_errors;
    if (!s.last_error.empty()) os << ", last: " << s.last_error;
    return os << "]";
}

void report_state(const std::string& iface, State st, int tx, int rx)
{
    Status copy;
    bool   changed = false;
    {
        std::lock_guard lock(mutex);
        Status& s = entries[iface].status;
        const bool counters = (tx >= 0 && tx != s.tx_errors) || (rx >= 0 && rx != s.rx_errors);
        set_counters(s, tx, rx);
        changed = st != s.state;
        if (changed) {
            s.state = st;
            if (s.problem()) {   // entering a bad state is an error of its own
                s.last_error = state_text(st);
                s.last_time  = std::chrono::system_clock::now();
            }
        }
        if (!changed && !counters) return;
        copy = s;
    }
    if (changed && verbose)
        std::println(stderr, "{}: {}{}", iface, state_text(st),
                     copy.tx_errors >= 0 ? std::format(" (TEC {}, REC {})", copy.tx_errors, copy.rx_errors) : "");
    notify(iface, copy, {});
}

void report_error(const std::string& iface, const std::string& what, int tx, int rx)
{
    Status copy;
    bool   print = false;
    {
        std::lock_guard lock(mutex);
        Entry&  e = entries[iface];
        Status& s = e.status;
        set_counters(s, tx, rx);
        ++s.error_frames;
        s.last_error = what;
        s.last_time  = std::chrono::system_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (verbose && now - e.last_print >= std::chrono::seconds(1)) {   // an error storm must not flood stderr
            print        = true;
            e.last_print = now;
        }
        copy = s;
    }
    if (print) std::println(stderr, "{}: bus error: {} ({} so far)", iface, what, copy.error_frames);
    notify(iface, copy, what);
}

void reset(const std::string& iface)
{
    {
        std::lock_guard lock(mutex);
        if (!entries.erase(iface)) return;
    }
    notify(iface, Status{}, {});
}

void clear_errors(const std::string& iface)
{
    std::lock_guard lock(mutex);
    const auto it = entries.find(iface);
    if (it == entries.end()) return;
    Status& s = it->second.status;
    s.error_frames = 0;
    s.last_error.clear();
    s.last_time = {};
}

std::optional<Status> get(const std::string& iface)
{
    std::lock_guard lock(mutex);
    const auto it = entries.find(iface);
    if (it == entries.end()) return std::nullopt;
    return it->second.status;
}

void set_listener(Listener fn)
{
    std::lock_guard lock(mutex);
    listener = std::move(fn);
}

void set_verbose(bool on) { verbose = on; }

}   // namespace bus
