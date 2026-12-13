#include "VectorChannel.hpp"

#include "compat/print.hpp"
#include "setup/BitTiming.hpp"
#include "socket/BusStatus.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vxl {

namespace {
std::mutex                                    registry_mutex;
std::map<std::string, std::weak_ptr<Channel>> registry;   // entry present until the channel is closed
}   // namespace

#ifdef _WIN32

namespace {

// ── XL Driver Library (values and layouts of vxlapi.h, as python-can's xlclass.py / xldefine.py) ───────────

using XLstatus     = int16_t;
using XLaccess     = uint64_t;
using XLportHandle = long;
using XLhandle     = void*;

constexpr XLstatus XL_SUCCESS            = 0;
constexpr XLstatus XL_ERR_QUEUE_IS_EMPTY = 10;

constexpr unsigned XL_BUS_TYPE_CAN          = 1;
constexpr uint32_t XL_BUS_ACTIVE_CAP_CAN    = 1u << 16;
constexpr uint32_t XL_CHANNEL_FLAG_CANFD_ISO_SUPPORT = 0x80000000u;
constexpr unsigned XL_INTERFACE_VERSION_V3  = 3;   // classic CAN: xlReceive / xlCanTransmit
constexpr unsigned XL_INTERFACE_VERSION_V4  = 4;   // CAN FD: xlCanReceive / xlCanTransmitEx
constexpr XLportHandle XL_INVALID_PORTHANDLE = -1;
constexpr uint32_t XL_CAN_EXT_MSG_ID        = 0x80000000u;

// V3 events
constexpr uint8_t  XL_RECEIVE_MSG                = 1;
constexpr uint8_t  XL_CHIP_STATE                 = 4;
constexpr uint8_t  XL_TRANSMIT_MSG               = 10;
constexpr uint16_t XL_CAN_MSG_FLAG_ERROR_FRAME   = 0x01;
constexpr uint16_t XL_CAN_MSG_FLAG_OVERRUN       = 0x02;
constexpr uint16_t XL_CAN_MSG_FLAG_REMOTE_FRAME  = 0x10;
constexpr uint16_t XL_CAN_MSG_FLAG_TX_REQUEST    = 0x80;

// V4 (CAN FD) events
constexpr uint16_t XL_CAN_EV_TAG_RX_OK      = 0x0400;
constexpr uint16_t XL_CAN_EV_TAG_RX_ERROR   = 0x0401;
constexpr uint16_t XL_CAN_EV_TAG_TX_ERROR   = 0x0402;
constexpr uint16_t XL_CAN_EV_TAG_TX_OK      = 0x0404;
constexpr uint16_t XL_CAN_EV_TAG_CHIP_STATE = 0x0409;
constexpr uint16_t XL_CAN_EV_TAG_TX_MSG     = 0x0440;
constexpr uint32_t XL_CAN_RXMSG_FLAG_EDL    = 0x0001;
constexpr uint32_t XL_CAN_RXMSG_FLAG_BRS    = 0x0002;
constexpr uint32_t XL_CAN_RXMSG_FLAG_RTR    = 0x0010;
constexpr uint32_t XL_CAN_RXMSG_FLAG_EF     = 0x0200;
constexpr uint32_t XL_CAN_TXMSG_FLAG_EDL    = 0x0001;
constexpr uint32_t XL_CAN_TXMSG_FLAG_BRS    = 0x0002;

constexpr uint8_t XL_CHIPSTAT_BUSOFF        = 0x01;
constexpr uint8_t XL_CHIPSTAT_ERROR_PASSIVE = 0x02;
constexpr uint8_t XL_CHIPSTAT_ERROR_WARNING = 0x04;
constexpr uint8_t XL_CHIPSTAT_ERROR_ACTIVE  = 0x08;

struct CanMsg {
    uint32_t id;   // unsigned long (32 bit on Windows)
    uint16_t flags;
    uint16_t dlc;
    uint64_t res1;
    uint8_t  data[8];
    uint64_t res2;
};
struct Event {
    uint8_t  tag;
    uint8_t  chan_index;
    uint16_t trans_id;
    uint16_t port_handle;
    uint8_t  flags;
    uint8_t  reserved;
    uint64_t timestamp;   // ns
    union { CanMsg msg; uint8_t raw[32]; } data;   // chip state: raw[0] = busStatus
};
struct RxMsg {
    uint32_t can_id;
    uint32_t msg_flags;
    uint32_t crc;
    uint8_t  reserved1[12];
    uint16_t total_bit_cnt;
    uint8_t  dlc;
    uint8_t  reserved[5];
    uint8_t  data[64];
};
struct RxEvent {
    int32_t  size;
    uint16_t tag;
    uint8_t  chan_index;
    uint8_t  reserved;
    int32_t  user_handle;
    uint16_t flags_chip;
    uint16_t reserved0;
    uint64_t reserved1;
    uint64_t timestamp;   // ns
    union { RxMsg msg; uint8_t raw[96]; } data;   // chip state: raw[0] = busStatus
};
struct TxMsg {
    uint32_t can_id;
    uint32_t msg_flags;
    uint8_t  dlc;
    uint8_t  reserved[7];
    uint8_t  data[64];
};
struct TxEvent {
    uint16_t tag;
    uint16_t trans_id;
    uint8_t  chan_index;
    uint8_t  reserved[3];
    TxMsg    msg;
};
struct CanFdConf {
    uint32_t arbitration_bitrate, sjw_abr, tseg1_abr, tseg2_abr;
    uint32_t data_bitrate, sjw_dbr, tseg1_dbr, tseg2_dbr;
    uint8_t  reserved, options, reserved1[2];
    uint32_t reserved2;
};
static_assert(sizeof(Event) == 48 && sizeof(RxEvent) == 128 && sizeof(TxEvent) == 88 && sizeof(CanFdConf) == 40);

#pragma pack(push, 1)
struct ChannelConfig {
    char     name[32];
    uint8_t  hw_type, hw_index, hw_channel;
    uint16_t transceiver_type, transceiver_state, config_error;
    uint8_t  channel_index;
    uint64_t channel_mask;
    uint32_t channel_capabilities, channel_bus_capabilities;
    uint8_t  is_on_bus;
    uint32_t connected_bus_type;
    uint32_t bus_type;
    uint8_t  bus_params[28];
    uint32_t do_not_use, driver_version, interface_version, raw_data[10];
    uint32_t serial_number, article_number;
    char     transceiver_name[32];
    uint32_t special_cab_flags, dominant_timeout;
    uint8_t  dominant_recessive_delay, recessive_dominant_delay, connection_info, currently_available_timestamps;
    uint16_t minimal_supply_voltage, maximal_supply_voltage;
    uint32_t maximal_baudrate;
    uint8_t  fpga_core_capabilities, special_device_status;
    uint16_t channel_bus_active_capabilities, break_offset, delimiter_offset;
    uint32_t reserved[3];
};
struct DriverConfig {
    uint32_t      dll_version, channel_count, reserved[10];
    ChannelConfig channel[64];
};
#pragma pack(pop)
static_assert(sizeof(ChannelConfig) == 227 && sizeof(DriverConfig) == 48 + 64 * 227);

// The DLL reads / writes its own struct sizes: give every call some zeroed room beyond our definitions, so a
// newer driver with longer structs cannot overrun them.
template <typename T>
struct Padded {
    T       v{};
    uint8_t slack[256]{};
};

struct Api {
    XLstatus (__stdcall* open_driver)();
    XLstatus (__stdcall* get_driver_config)(DriverConfig*);
    const char* (__stdcall* get_error_string)(XLstatus);
    XLstatus (__stdcall* open_port)(XLportHandle*, char*, XLaccess, XLaccess*, unsigned, unsigned, unsigned);
    XLstatus (__stdcall* close_port)(XLportHandle);
    XLstatus (__stdcall* set_notification)(XLportHandle, XLhandle*, int);
    XLstatus (__stdcall* can_set_channel_mode)(XLportHandle, XLaccess, int, int);
    XLstatus (__stdcall* can_set_channel_bitrate)(XLportHandle, XLaccess, unsigned long);
    XLstatus (__stdcall* can_fd_set_configuration)(XLportHandle, XLaccess, CanFdConf*);
    XLstatus (__stdcall* activate_channel)(XLportHandle, XLaccess, unsigned, unsigned);
    XLstatus (__stdcall* deactivate_channel)(XLportHandle, XLaccess);
    XLstatus (__stdcall* receive)(XLportHandle, unsigned*, Event*);
    XLstatus (__stdcall* can_receive)(XLportHandle, RxEvent*);
    XLstatus (__stdcall* can_transmit)(XLportHandle, XLaccess, unsigned*, void*);
    XLstatus (__stdcall* can_transmit_ex)(XLportHandle, XLaccess, unsigned, unsigned*, TxEvent*);
    XLstatus (__stdcall* can_request_chip_state)(XLportHandle, XLaccess);   // optional (nullptr: not exported)
};

const Api* load_api(std::string* error)
{
    static std::mutex  mutex;
    static Api         api{};
    static bool        loaded = false;
    static std::string driver_error;   // the driver could not be opened: no point in retrying
    std::lock_guard lock(mutex);
    if (loaded) return &api;
    if (!driver_error.empty()) {
        if (error) *error = driver_error;
        return nullptr;
    }
    // only from System32 (Vector Driver Setup) or next to caneo.exe, never from the working directory
    const HMODULE dll = LoadLibraryExW(L"vxlapi64.dll", nullptr,
                                       LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!dll) {
        if (error) *error = std::format("vxlapi64.dll not found: install the Vector driver package (with the XL Driver Library) from {} "
                                        "(or put vxlapi64.dll next to caneo.exe)", DRIVER_URL);
        return nullptr;
    }
    bool ok = true;
    const auto get = [&](auto& fn, const char* symbol) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, symbol)));
        ok = ok && fn;
    };
    get(api.open_driver, "xlOpenDriver");
    get(api.get_driver_config, "xlGetDriverConfig");
    get(api.get_error_string, "xlGetErrorString");
    get(api.open_port, "xlOpenPort");
    get(api.close_port, "xlClosePort");
    get(api.set_notification, "xlSetNotification");
    get(api.can_set_channel_mode, "xlCanSetChannelMode");
    get(api.can_set_channel_bitrate, "xlCanSetChannelBitrate");
    get(api.can_fd_set_configuration, "xlCanFdSetConfiguration");
    get(api.activate_channel, "xlActivateChannel");
    get(api.deactivate_channel, "xlDeactivateChannel");
    get(api.receive, "xlReceive");
    get(api.can_receive, "xlCanReceive");
    get(api.can_transmit, "xlCanTransmit");
    get(api.can_transmit_ex, "xlCanTransmitEx");
    api.can_request_chip_state = reinterpret_cast<decltype(api.can_request_chip_state)>(
        reinterpret_cast<void*>(GetProcAddress(dll, "xlCanRequestChipState")));
    if (!ok) {
        FreeLibrary(dll);
        if (error) *error = std::format("vxlapi64.dll is too old (functions missing): update the Vector driver package from {}", DRIVER_URL);
        return nullptr;
    }
    if (const XLstatus s = api.open_driver(); s != XL_SUCCESS) {   // stays open for the whole process
        const char* t = api.get_error_string(s);
        driver_error  = std::format("cannot open the Vector driver: {}", t ? t : std::to_string(s));
        if (error) *error = driver_error;
        return nullptr;
    }
    loaded = true;
    return &api;
}

std::string error_text(const Api& api, XLstatus s)
{
    const char* t = api.get_error_string(s);
    return t && *t ? std::format("{} ({})", t, s) : std::format("XL error {}", s);
}

constexpr uint8_t FD_LENGTHS[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};

uint8_t len_to_dlc(std::size_t n)
{
    for (uint8_t dlc = 0; dlc < 16; ++dlc)
        if (n <= FD_LENGTHS[dlc]) return dlc;
    return 15;
}

std::string fixed(const char* s, std::size_t n) { return std::string(s, strnlen(s, n)); }

// The CAN channels of the driver configuration with their caneo name.
std::vector<std::pair<ChannelInfo, ChannelConfig>> driver_channels(const Api& api)
{
    std::vector<std::pair<ChannelInfo, ChannelConfig>> out;
    auto cfg = std::make_unique<Padded<DriverConfig>>();
    if (api.get_driver_config(&cfg->v) != XL_SUCCESS) return out;
    const auto count = std::min<uint32_t>(cfg->v.channel_count, 64);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& c = cfg->v.channel[i];
        if (!(c.channel_bus_capabilities & XL_BUS_ACTIVE_CAP_CAN)) continue;   // LIN / IO channel
        ChannelInfo info;
        info.name        = channel_name(c.hw_type, c.serial_number, c.hw_channel);
        info.device      = fixed(c.name, sizeof(c.name));
        info.transceiver = fixed(c.transceiver_name, sizeof(c.transceiver_name));
        info.serial      = c.serial_number;
        info.fd_capable  = (c.channel_capabilities & XL_CHANNEL_FLAG_CANFD_ISO_SUPPORT) != 0;
        info.on_bus      = c.is_on_bus != 0;
        out.emplace_back(std::move(info), c);
    }
    std::ranges::sort(out, {}, [](const auto& p) { return p.first.name; });
    return out;
}

bus::State bus_state(uint8_t s)
{
    if (s & XL_CHIPSTAT_BUSOFF) return bus::State::bus_off;
    if (s & XL_CHIPSTAT_ERROR_PASSIVE) return bus::State::passive;
    if (s & XL_CHIPSTAT_ERROR_WARNING) return bus::State::warning;
    if (s & XL_CHIPSTAT_ERROR_ACTIVE) return bus::State::active;
    return bus::State::unknown;
}

// XL_CAN_ERRC_* of an RX / TX error event (CAN FD interface)
const char* error_code_text(uint8_t code)
{
    switch (code) {
    case 1: return "bit error";
    case 2: return "form error";
    case 3: return "stuff error";
    case 4: return "other error";
    case 5: return "CRC error";
    case 6: return "no ACK";
    case 7: return "NACK error";
    case 8: return "overload";
    case 9: return "protocol exception";
    default: return "error frame";
    }
}

}   // namespace

// ── Channel ─────────────────────────────────────────────────────────────────

struct Channel::Impl {
    const Api&   api;
    std::string  name;
    Settings     settings;
    XLaccess     mask        = 0;
    XLportHandle port        = XL_INVALID_PORTHANDLE;
    bool         init_access = false;   // false: another application owns the bit rate
    bool         active      = false;
    bool         tx_receipts = false;   // sent frames come back from the hardware
    XLhandle     event       = nullptr;   // owned by the driver (closed with the port)

    std::mutex              listener_mutex;
    std::map<int, Listener> listeners;
    int                     next_listener = 1;
    std::mutex              io_mutex;   // receive / transmit / reset
    std::optional<std::chrono::microseconds> offset;   // wall clock - hardware clock
    std::chrono::steady_clock::time_point chip_requested{};
    std::jthread            reader;

    explicit Impl(const Api& a) : api(a) {}

    ~Impl()
    {
        if (reader.joinable()) {
            reader.request_stop();
            reader.join();   // waits at most one 100 ms poll
        }
        if (port != XL_INVALID_PORTHANDLE) {
            if (active) api.deactivate_channel(port, mask);
            api.close_port(port);
        }
    }

    // Opens the port, sets the bit rate (with init access), TX receipts, receive event, activates. Error or empty.
    std::string init()
    {
        XLaccess permission = mask;
        char     app[]      = "caneo";
        XLstatus s = api.open_port(&port, app, mask, &permission, settings.fd ? 262'144u : 16'384u,
                                   settings.fd ? XL_INTERFACE_VERSION_V4 : XL_INTERFACE_VERSION_V3, XL_BUS_TYPE_CAN);
        if (s != XL_SUCCESS || port == XL_INVALID_PORTHANDLE) {
            port = XL_INVALID_PORTHANDLE;
            return "cannot open the port: " + error_text(api, s);
        }
        init_access = (permission & mask) != 0;
        if (init_access) {
            if (settings.fd) {
                const auto n = bit_timing(settings.baudrate, 254, 128);
                const auto d = bit_timing(settings.data_baudrate, 32, 16);
                if (!n || !d)
                    return std::format("no CAN FD bit timing for {} / {} bit/s", settings.baudrate, settings.data_baudrate);
                CanFdConf c{};
                c.arbitration_bitrate = settings.baudrate;
                c.tseg1_abr = n->tseg1;
                c.tseg2_abr = n->tseg2;
                c.sjw_abr   = n->sjw;
                c.data_bitrate = settings.data_baudrate;
                c.tseg1_dbr = d->tseg1;
                c.tseg2_dbr = d->tseg2;
                c.sjw_dbr   = d->sjw;
                s = api.can_fd_set_configuration(port, mask, &c);
            } else {
                s = api.can_set_channel_bitrate(port, mask, settings.baudrate);
            }
            if (s != XL_SUCCESS) return std::format("cannot set {} bit/s: {}", settings.baudrate, error_text(api, s));
        } else {
            std::println(stderr, "{}: no init access (the channel is in use by another application, e.g. CANoe) - "
                                 "it keeps that application's bit rate", name);
        }
        tx_receipts = api.can_set_channel_mode(port, mask, 1, 0) == XL_SUCCESS;
        if (s = api.set_notification(port, &event, 1); s != XL_SUCCESS || !event)
            return "cannot set the receive event: " + error_text(api, s);
        if (s = api.activate_channel(port, mask, XL_BUS_TYPE_CAN, 0); s != XL_SUCCESS)
            return "cannot go on bus: " + error_text(api, s);
        active = true;
        offset.reset();
        bus::reset(name);
        return {};
    }

    // Hardware timestamps count from the driver start: map them to the wall clock with the smallest
    // (now - hardware) seen, as SocketCAN does; a jump of more than 1 s restarts the estimate.
    std::chrono::system_clock::time_point wall_time(uint64_t hw_ns)
    {
        using std::chrono::microseconds;
        const auto now  = std::chrono::duration_cast<microseconds>(std::chrono::system_clock::now().time_since_epoch());
        const auto hw   = microseconds(static_cast<int64_t>(hw_ns / 1000));
        const auto seen = now - hw;
        if (!offset || seen < *offset || seen - *offset > std::chrono::seconds(1)) offset = seen;
        return std::chrono::system_clock::time_point(
            std::chrono::duration_cast<std::chrono::system_clock::duration>(hw + *offset));
    }

    // raw = busStatus, txErrorCounter, rxErrorCounter (XL_CHIP_STATE / XL_CAN_EV_CHIP_STATE)
    void chip_state(const uint8_t* raw)
    {
        if (const auto st = bus_state(raw[0]); st != bus::State::unknown) bus::report_state(name, st, raw[1], raw[2]);
    }

    // The driver sends a chip state event on request only: ask every 500 ms (answer comes through the queue).
    void request_chip_state()
    {
        const auto now = std::chrono::steady_clock::now();
        if (!api.can_request_chip_state || now - chip_requested < std::chrono::milliseconds(500)) return;
        chip_requested = now;
        std::lock_guard lock(io_mutex);
        if (active) api.can_request_chip_state(port, mask);
    }

    // Next event of the receive queue. Returns the status; `frame` is set for data frames only.
    XLstatus read(std::optional<Frame>& frame)
    {
        std::lock_guard lock(io_mutex);
        Frame out;
        uint64_t ns = 0;
        if (settings.fd) {
            Padded<RxEvent> ev;
            const XLstatus s = api.can_receive(port, &ev.v);
            if (s != XL_SUCCESS) return s;
            if (ev.v.tag == XL_CAN_EV_TAG_CHIP_STATE) chip_state(ev.v.data.raw);
            if (ev.v.tag == XL_CAN_EV_TAG_RX_ERROR || ev.v.tag == XL_CAN_EV_TAG_TX_ERROR)
                bus::report_error(name, std::format("{}{}", error_code_text(ev.v.data.raw[0]),
                                                    ev.v.tag == XL_CAN_EV_TAG_TX_ERROR ? " (TX)" : ""));
            if (ev.v.tag != XL_CAN_EV_TAG_RX_OK && ev.v.tag != XL_CAN_EV_TAG_TX_OK) return s;
            const auto& m = ev.v.data.msg;
            if (m.msg_flags & XL_CAN_RXMSG_FLAG_EF) bus::report_error(name, "error frame");
            if (m.msg_flags & (XL_CAN_RXMSG_FLAG_RTR | XL_CAN_RXMSG_FLAG_EF)) return s;
            const bool ext = (m.can_id & XL_CAN_EXT_MSG_ID) != 0;
            out.id  = m.can_id & (ext ? 0x1FFFFFFFu : 0x7FFu);
            out.fd  = (m.msg_flags & XL_CAN_RXMSG_FLAG_EDL) != 0;
            out.brs = (m.msg_flags & XL_CAN_RXMSG_FLAG_BRS) != 0;
            const std::size_t len = out.fd ? FD_LENGTHS[m.dlc & 0x0F] : std::min<std::size_t>(m.dlc, 8);
            out.data.assign(m.data, m.data + len);
            ns = ev.v.timestamp;
        } else {
            Padded<Event> ev;
            unsigned count = 1;
            const XLstatus s = api.receive(port, &count, &ev.v);
            if (s != XL_SUCCESS) return s;
            if (ev.v.tag == XL_CHIP_STATE) chip_state(ev.v.data.raw);
            if (ev.v.tag != XL_RECEIVE_MSG) return s;
            const auto& m = ev.v.data.msg;
            if (m.flags & XL_CAN_MSG_FLAG_OVERRUN) std::println(stderr, "{}: receive queue overrun", name);
            if (m.flags & XL_CAN_MSG_FLAG_ERROR_FRAME) bus::report_error(name, "error frame");
            if (m.flags & (XL_CAN_MSG_FLAG_ERROR_FRAME | XL_CAN_MSG_FLAG_REMOTE_FRAME | XL_CAN_MSG_FLAG_TX_REQUEST)) return s;
            const bool ext = (m.id & XL_CAN_EXT_MSG_ID) != 0;
            out.id = m.id & (ext ? 0x1FFFFFFFu : 0x7FFu);
            out.data.assign(m.data, m.data + std::min<std::size_t>(m.dlc, 8));
            ns = ev.v.timestamp;
        }
        out.time = wall_time(ns);
        frame    = std::move(out);
        return XL_SUCCESS;
    }

    void dispatch(const Frame& f)
    {
        std::lock_guard lock(listener_mutex);
        for (const auto& [id, fn] : listeners) fn(f);
    }

    void run(std::stop_token stop)
    {
        XLstatus reported = XL_SUCCESS;
        while (!stop.stop_requested()) {
            WaitForSingleObject(event, 100);
            request_chip_state();
            // bounded, so that a flood cannot keep us from seeing the stop request
            for (int i = 0; i < 4000 && !stop.stop_requested(); ++i) {
                std::optional<Frame> frame;
                const XLstatus s = read(frame);
                if (frame) dispatch(*frame);
                if (s == XL_ERR_QUEUE_IS_EMPTY) break;
                if (s == XL_SUCCESS) {
                    reported = XL_SUCCESS;
                    continue;
                }
                if (s != reported) std::println(stderr, "{}: {}", name, error_text(api, s));
                reported = s;
                std::this_thread::sleep_for(std::chrono::milliseconds(200));   // e.g. unplugged: don't spin
                break;
            }
        }
    }
};

bool available(std::string* error) { return load_api(error) != nullptr; }

std::vector<ChannelInfo> list_channels()
{
    std::vector<ChannelInfo> out;
    const Api* api = load_api(nullptr);
    if (!api) return out;
    for (auto& [info, cfg] : driver_channels(*api)) out.push_back(std::move(info));
    return out;
}

std::shared_ptr<Channel> Channel::open(const std::string& name, const Settings& settings)
{
    std::string error;
    const Api* api = load_api(&error);
    if (!api) throw std::runtime_error(name + ": " + error);

    std::unique_lock lock(registry_mutex);
    while (registry.contains(name)) {
        if (auto existing = registry[name].lock()) {
            lock.unlock();   // the last reference may be dropped here (the deleter takes the lock)
            if (existing->settings() != settings)
                throw std::runtime_error(name + ": already open with other bit rate settings");
            return existing;
        }
        lock.unlock();   // being closed right now
        std::this_thread::yield();
        lock.lock();
    }
    const auto channels = driver_channels(*api);
    const auto it       = std::ranges::find(channels, name, [](const auto& p) { return p.first.name; });
    if (it == channels.end()) {
        std::string known;
        for (const auto& [info, cfg] : channels) known += (known.empty() ? "" : ", ") + info.name;
        throw std::runtime_error(std::format("{}: Vector channel not connected (available: {})", name,
                                             known.empty() ? "none" : known));
    }
    if (settings.fd && !it->first.fd_capable)
        throw std::runtime_error(name + ": " + it->first.device + " does not support CAN FD");
    auto impl      = std::make_unique<Impl>(*api);
    impl->name     = name;
    impl->settings = settings;
    impl->mask     = it->second.channel_mask;
    if (const auto e = impl->init(); !e.empty()) throw std::runtime_error(name + ": " + e);   // ~Impl closes the port
    impl->reader = std::jthread([p = impl.get()](std::stop_token st) { p->run(st); });
    std::shared_ptr<Channel> channel(new Channel(std::move(impl)), [](Channel* c) {
        const std::string n = c->name();
        delete c;
        std::lock_guard l(registry_mutex);
        registry.erase(n);
    });
    registry[name] = channel;
    return channel;
}

int Channel::add_listener(Listener fn)
{
    std::lock_guard lock(impl_->listener_mutex);
    const int id = impl_->next_listener++;
    impl_->listeners.emplace(id, std::move(fn));
    return id;
}

void Channel::remove_listener(int id)
{
    std::lock_guard lock(impl_->listener_mutex);
    impl_->listeners.erase(id);
}

std::string Channel::send(uint32_t id, const std::vector<uint8_t>& data, bool fd, bool brs)
{
    Frame sent;
    sent.id = id & 0x1FFFFFFFu;
    const uint32_t ext = (id & 0x80000000u) || sent.id > 0x7FF ? XL_CAN_EXT_MSG_ID : 0;   // bit 31 = 29-bit ID
    XLstatus s;
    {
        std::lock_guard lock(impl_->io_mutex);
        if (!impl_->active) return impl_->name + ": not on bus";
        if (impl_->settings.fd) {
            Padded<TxEvent> ev;
            auto& m = ev.v.msg;
            ev.v.tag = XL_CAN_EV_TAG_TX_MSG;
            m.can_id = sent.id | ext;
            sent.fd  = fd || data.size() > 8;
            sent.brs = sent.fd && brs;
            const std::size_t n = std::min<std::size_t>(data.size(), sent.fd ? 64 : 8);
            m.dlc = sent.fd ? len_to_dlc(n) : static_cast<uint8_t>(n);
            if (sent.fd) m.msg_flags = XL_CAN_TXMSG_FLAG_EDL | (brs ? XL_CAN_TXMSG_FLAG_BRS : 0);
            std::copy_n(data.begin(), n, m.data);   // padding stays 0
            sent.data.assign(m.data, m.data + (sent.fd ? FD_LENGTHS[m.dlc] : n));
            unsigned count = 0;
            s = impl_->api.can_transmit_ex(impl_->port, impl_->mask, 1, &count, &ev.v);
        } else {
            Padded<Event> ev;
            auto& m = ev.v.data.msg;
            ev.v.tag = XL_TRANSMIT_MSG;
            m.id     = sent.id | ext;
            m.dlc    = static_cast<uint16_t>(std::min<std::size_t>(data.size(), 8));
            std::copy_n(data.begin(), m.dlc, m.data);
            sent.data.assign(m.data, m.data + m.dlc);
            unsigned count = 1;
            s = impl_->api.can_transmit(impl_->port, impl_->mask, &count, &ev.v);
        }
    }
    if (s != XL_SUCCESS) return impl_->name + ": " + error_text(impl_->api, s);
    if (!impl_->tx_receipts) {   // otherwise the hardware reports it (TX_OK / TX_COMPLETED) with its timestamp
        sent.time = std::chrono::system_clock::now();
        impl_->dispatch(sent);
    }
    return {};
}

std::string Channel::reset()
{
    std::lock_guard lock(impl_->io_mutex);
    if (impl_->active) impl_->api.deactivate_channel(impl_->port, impl_->mask);
    impl_->active = false;
    if (const XLstatus s = impl_->api.activate_channel(impl_->port, impl_->mask, XL_BUS_TYPE_CAN, 0); s != XL_SUCCESS)
        return impl_->name + ": cannot go on bus: " + error_text(impl_->api, s);
    impl_->active = true;
    impl_->offset.reset();
    bus::reset(impl_->name);
    return {};
}

#else   // not Windows: Vector has no Linux driver

struct Channel::Impl {
    std::string name;
    Settings    settings;
};

bool available(std::string* error)
{
    if (error) *error = "Vector channels need the XL Driver Library (Windows only); on Linux use a caneo gRPC server on a Windows PC";
    return false;
}

std::vector<ChannelInfo> list_channels() { return {}; }

std::shared_ptr<Channel> Channel::open(const std::string& name, const Settings&)
{
    std::string error;
    available(&error);
    throw std::runtime_error(name + ": " + error);
}

int         Channel::add_listener(Listener) { return 0; }
void        Channel::remove_listener(int) {}
std::string Channel::send(uint32_t, const std::vector<uint8_t>&, bool, bool) { return "Vector: Windows only"; }
std::string Channel::reset() { return "Vector: Windows only"; }

#endif

Channel::Channel(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Channel::~Channel() = default;

const std::string& Channel::name() const { return impl_->name; }
const Settings&    Channel::settings() const { return impl_->settings; }

std::string reset_channel(const std::string& name)
{
    std::shared_ptr<Channel> c;
    {
        std::lock_guard lock(registry_mutex);
        if (const auto it = registry.find(name); it != registry.end()) c = it->second.lock();
    }
    return c ? c->reset() : std::string{};
}

std::ostream& operator<<(std::ostream& os, const Channel& c)
{
    os << "vxl::Channel [" << c.name() << ", " << c.settings().baudrate << " bit/s";
    if (c.settings().fd) os << ", FD " << c.settings().data_baudrate << " bit/s";
    return os << "]";
}

}   // namespace vxl
