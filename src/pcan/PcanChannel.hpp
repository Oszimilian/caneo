#pragma once

// PEAK PCAN adapters on Windows through the PCAN-Basic API. PCANBasic.dll (installed by the PEAK device driver
// setup) is loaded at runtime: caneo.exe stays a single file and runs without it, only PCAN channels need it.
// On other platforms (Linux: peak_usb + SocketCAN) available() is false and open() throws.

#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace pcan {

// Where the PEAK device driver setup (with PCAN-Basic) is downloaded; shown when PCANBasic.dll is missing.
inline constexpr const char* DRIVER_URL = "https://www.peak-system.com/support/software-information/software/device-driver-setup/";

struct Settings {
    uint32_t baudrate      = 500'000;     // nominal bit/s
    bool     fd            = false;
    uint32_t data_baudrate = 2'000'000;   // CAN FD data phase bit/s

    bool operator==(const Settings&) const = default;
};

// A channel the driver currently sees.
struct ChannelInfo {
    std::string name;          // caneo interface name: pcan_usb1, pcan_pci2, pcan_lan1
    std::string device;        // hardware name, e.g. "PCAN-USB Pro FD"
    bool        fd_capable = false;
    bool        occupied   = false;   // in use by another application
};

struct Frame {
    uint32_t                              id  = 0;       // without flags, like received SocketCAN frames
    bool                                  fd  = false;
    bool                                  brs = false;
    std::vector<uint8_t>                  data;
    std::chrono::system_clock::time_point time;
};

// Channel name <-> PCAN-Basic handle (nullopt: not a PCAN channel name).
std::optional<uint16_t> parse_channel(const std::string& name);
std::string             channel_name(uint16_t handle);

// "f_clock=80000000,nom_brp=..." for CAN_InitializeFD; nullopt if a rate cannot be made from the 80 MHz clock.
std::optional<std::string> fd_bitrate_string(uint32_t nominal, uint32_t data);
// BTR0BTR1 code of a classic CAN bit rate for CAN_Initialize.
std::optional<uint16_t>    classic_btr(uint32_t baudrate);

bool                     available(std::string* error = nullptr);   // PCANBasic.dll loaded (tries again if it was missing)
std::vector<ChannelInfo> list_channels();

// One initialised channel, shared by all users in this process (PCAN-Basic allows only one initialisation):
// live socket and XCP master both listen on it. A reader thread calls the listeners.
class Channel {
public:
    using Listener = std::function<void(const Frame&)>;

    // The open channel of that name, or a new one. Throws std::runtime_error (no driver, not connected, occupied,
    // already open with other settings, ...).
    static std::shared_ptr<Channel> open(const std::string& name, const Settings& settings);

    ~Channel();
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    const std::string& name() const;
    const Settings&    settings() const;

    // Listeners run on the reader thread, or on the sender's thread for own frames (like SocketCAN's
    // CAN_RAW_RECV_OWN_MSGS, send() hands every sent frame to all listeners). They must not add / remove listeners.
    int  add_listener(Listener fn);
    void remove_listener(int id);   // no calls of it any more after this returns

    // More than 8 bytes or fd = true -> CAN FD frame with BRS (padded to a valid length), if the channel is FD.
    // Returns an error text, empty on success.
    std::string send(uint32_t id, const std::vector<uint8_t>& data, bool fd = false, bool brs = true);

    // "Reset HW": uninitialise and initialise again (restarts the controller, e.g. after bus off).
    // Bus state and error frames go to bus::report_* (socket/BusStatus.hpp) under the channel name.
    std::string reset();

    friend std::ostream& operator<<(std::ostream& os, const Channel& c);

private:
    struct Impl;
    explicit Channel(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// reset() of the channel if it is open in this process (otherwise there is nothing to reset). Error text or empty.
std::string reset_channel(const std::string& name);

}   // namespace pcan

template <>
struct std::formatter<pcan::Channel> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const pcan::Channel& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
