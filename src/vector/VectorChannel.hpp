#pragma once

// Vector interfaces (VN1610, VN1630, VN1640, ...) on Windows through the XL Driver Library. vxlapi64.dll (installed
// by the Vector Driver Setup, free of charge for Vector hardware - no CANoe license needed) is loaded at runtime:
// caneo.exe stays a single file and runs without it, only Vector channels need it.
// On other platforms (Vector has no Linux driver) available() is false and open() throws.
//
// caneo channel names: <device>_<serial>_ch<n>, e.g. vn1630_571234_ch1; the driver's virtual channels are
// vector_virtual_ch1 / _ch2 (for tests without hardware).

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

namespace vxl {

// Where the Vector driver package (with the XL Driver Library, vxlapi64.dll) is downloaded; shown when it is missing.
inline constexpr const char* DRIVER_URL = "https://www.vector.com/int/en/products/products-a-z/libraries-drivers/xl-driver-library/";

struct Settings {
    uint32_t baudrate      = 500'000;     // nominal bit/s
    bool     fd            = false;
    uint32_t data_baudrate = 2'000'000;   // CAN FD data phase bit/s

    bool operator==(const Settings&) const = default;
};

// A CAN channel the driver currently sees.
struct ChannelInfo {
    std::string name;          // caneo interface name, see above
    std::string device;        // driver name, e.g. "VN1630A Channel 1"
    std::string transceiver;   // e.g. "On board CAN 1051cap(Highspeed)"
    uint32_t    serial     = 0;
    bool        fd_capable = false;
    bool        on_bus     = false;   // activated (by any application)
};

struct Frame {
    uint32_t                              id  = 0;       // without flags, like received SocketCAN frames
    bool                                  fd  = false;
    bool                                  brs = false;
    std::vector<uint8_t>                  data;
    std::chrono::system_clock::time_point time;
};

// XL hardware type -> name part ("vn1630"; "vector_virtual" for the virtual channels, "vector<type>" for others).
std::string device_prefix(int hw_type);
// caneo name of a channel: device_prefix + serial + channel (hw_channel counts from 0, the name from 1).
std::string channel_name(int hw_type, uint32_t serial, int hw_channel);
// Looks like a Vector channel name (for interface names given on the command line).
bool        is_channel_name(const std::string& name);

bool                     available(std::string* error = nullptr);   // vxlapi64.dll loaded + driver opened
std::vector<ChannelInfo> list_channels();

// One open channel, shared by all users in this process (live socket and XCP master both listen on it).
// A reader thread calls the listeners.
class Channel {
public:
    using Listener = std::function<void(const Frame&)>;

    // The open channel of that name, or a new one. Throws std::runtime_error (no driver, not connected,
    // already open with other settings, ...). If another application (CANoe) holds the init access, the channel
    // still opens and runs with that application's bit rate (a warning is printed).
    static std::shared_ptr<Channel> open(const std::string& name, const Settings& settings);

    ~Channel();
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    const std::string& name() const;
    const Settings&    settings() const;

    // Listeners run on the reader thread; sent frames come back as TX receipts of the hardware (with its
    // timestamp), like SocketCAN's CAN_RAW_RECV_OWN_MSGS. They must not add / remove listeners.
    int  add_listener(Listener fn);
    void remove_listener(int id);   // no calls of it any more after this returns

    // More than 8 bytes or fd = true -> CAN FD frame with BRS (padded to a valid length), if the channel is FD.
    // Returns an error text, empty on success.
    std::string send(uint32_t id, const std::vector<uint8_t>& data, bool fd = false, bool brs = true);

    // "Reset HW": deactivate and activate the channel again (restarts the controller, e.g. after bus off).
    // Chip state and error frames go to bus::report_* (socket/BusStatus.hpp) under the channel name.
    std::string reset();

    friend std::ostream& operator<<(std::ostream& os, const Channel& c);

private:
    struct Impl;
    explicit Channel(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// reset() of the channel if it is open in this process (otherwise there is nothing to reset). Error text or empty.
std::string reset_channel(const std::string& name);

}   // namespace vxl

template <>
struct std::formatter<vxl::Channel> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const vxl::Channel& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
