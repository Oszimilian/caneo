#include "PcanChannel.hpp"

#include "compat/print.hpp"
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

namespace pcan {

namespace {
std::mutex                                    registry_mutex;
std::map<std::string, std::weak_ptr<Channel>> registry;   // entry present until the channel is uninitialised
}   // namespace

#ifdef _WIN32

namespace {

// ── PCAN-Basic API (values and layouts of PCANBasic.h) ──────────────────────

using Handle = uint16_t;
using Status = uint32_t;

constexpr Status ERR_OK         = 0x00000;
constexpr Status ERR_BUSLIGHT   = 0x00004;
constexpr Status ERR_BUSHEAVY   = 0x00008;
constexpr Status ERR_BUSOFF     = 0x00010;
constexpr Status ERR_QRCVEMPTY  = 0x00020;
constexpr Status ERR_BUSPASSIVE = 0x40000;
constexpr Status ERR_ANYBUS     = ERR_BUSLIGHT | ERR_BUSHEAVY | ERR_BUSOFF | ERR_BUSPASSIVE;
constexpr Status ERR_CAUTION    = 0x2000000;

constexpr uint8_t  PARAM_RECEIVE_EVENT           = 0x03;
constexpr uint8_t  PARAM_ALLOW_ERROR_FRAMES      = 0x20;
constexpr uint32_t PARAMETER_ON                  = 0x01;
constexpr uint8_t  PARAM_ATTACHED_CHANNELS_COUNT = 0x2A;
constexpr uint8_t  PARAM_ATTACHED_CHANNELS       = 0x2B;
constexpr uint32_t CHANNEL_OCCUPIED              = 0x02;
constexpr uint32_t FEATURE_FD_CAPABLE            = 0x01;

constexpr uint8_t MSG_RTR      = 0x01;
constexpr uint8_t MSG_EXTENDED = 0x02;
constexpr uint8_t MSG_FD       = 0x04;
constexpr uint8_t MSG_BRS      = 0x08;
constexpr uint8_t MSG_ERRFRAME = 0x40;
constexpr uint8_t MSG_STATUS   = 0x80;

struct Msg       { uint32_t id; uint8_t type; uint8_t len; uint8_t data[8]; };
struct MsgFd     { uint32_t id; uint8_t type; uint8_t dlc; uint8_t data[64]; };
struct Timestamp { uint32_t millis; uint16_t millis_overflow; uint16_t micros; };
struct ChannelInformation {
    uint16_t handle;
    uint8_t  device_type;
    uint8_t  controller_number;
    uint32_t device_features;
    char     device_name[33];
    uint32_t device_id;
    uint32_t channel_condition;
};
static_assert(sizeof(Msg) == 16 && sizeof(MsgFd) == 72 && sizeof(Timestamp) == 8 && sizeof(ChannelInformation) == 52);

struct Api {
    Status (__stdcall* initialize)(Handle, uint16_t, uint8_t, uint32_t, uint16_t);
    Status (__stdcall* initialize_fd)(Handle, char*);
    Status (__stdcall* uninitialize)(Handle);
    Status (__stdcall* read)(Handle, Msg*, Timestamp*);
    Status (__stdcall* read_fd)(Handle, MsgFd*, uint64_t*);
    Status (__stdcall* write)(Handle, Msg*);
    Status (__stdcall* write_fd)(Handle, MsgFd*);
    Status (__stdcall* get_value)(Handle, uint8_t, void*, uint32_t);
    Status (__stdcall* set_value)(Handle, uint8_t, void*, uint32_t);
    Status (__stdcall* get_error_text)(Status, uint16_t, char*);
    Status (__stdcall* get_status)(Handle);
};

const Api* load_api(std::string* error)
{
    static std::mutex mutex;
    static Api        api{};
    static bool       loaded = false;
    std::lock_guard lock(mutex);
    if (loaded) return &api;
    // only from System32 (PEAK driver setup) or next to caneo.exe, never from the working directory
    const HMODULE dll = LoadLibraryExW(L"PCANBasic.dll", nullptr,
                                       LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!dll) {
        if (error) *error = std::format("PCANBasic.dll not found: install the PEAK device driver setup (with PCAN-Basic) from {}", DRIVER_URL);
        return nullptr;
    }
    bool ok = true;
    const auto get = [&](auto& fn, const char* symbol) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, symbol)));
        ok = ok && fn;
    };
    get(api.initialize, "CAN_Initialize");
    get(api.initialize_fd, "CAN_InitializeFD");
    get(api.uninitialize, "CAN_Uninitialize");
    get(api.read, "CAN_Read");
    get(api.read_fd, "CAN_ReadFD");
    get(api.write, "CAN_Write");
    get(api.write_fd, "CAN_WriteFD");
    get(api.get_value, "CAN_GetValue");
    get(api.set_value, "CAN_SetValue");
    get(api.get_error_text, "CAN_GetErrorText");
    get(api.get_status, "CAN_GetStatus");
    if (!ok) {
        FreeLibrary(dll);
        if (error) *error = std::format("PCANBasic.dll is too old (functions missing): update the PEAK device driver setup from {}", DRIVER_URL);
        return nullptr;
    }
    loaded = true;
    return &api;
}

std::string error_text(const Api& api, Status s)
{
    char buf[256] = {};
    if (api.get_error_text(s, 0x09 /* English */, buf) == ERR_OK && buf[0]) return buf;
    return std::format("PCAN error 0x{:X}", s);
}

constexpr uint8_t FD_LENGTHS[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};

uint8_t len_to_dlc(std::size_t n)
{
    for (uint8_t dlc = 0; dlc < 16; ++dlc)
        if (n <= FD_LENGTHS[dlc]) return dlc;
    return 15;
}

}   // namespace

// ── Channel ─────────────────────────────────────────────────────────────────

struct Channel::Impl {
    const Api&  api;
    std::string name;
    Settings    settings;
    Handle      handle      = 0;
    bool        initialised = false;
    HANDLE      event       = nullptr;

    std::mutex              listener_mutex;
    std::map<int, Listener> listeners;
    int                     next_listener = 1;
    std::mutex              io_mutex;   // read / write / reset
    std::optional<std::chrono::microseconds> offset;   // wall clock - hardware clock
    std::chrono::steady_clock::time_point    status_polled{};
    std::jthread            reader;

    explicit Impl(const Api& a) : api(a) {}

    ~Impl()
    {
        if (reader.joinable()) {
            reader.request_stop();
            SetEvent(event);
            reader.join();
        }
        if (initialised) api.uninitialize(handle);
        if (event) CloseHandle(event);
    }

    // Initialises the hardware and registers the receive event. Error text or empty.
    std::string init()
    {
        Status s;
        if (settings.fd) {
            auto timing = fd_bitrate_string(settings.baudrate, settings.data_baudrate);
            if (!timing)
                return std::format("no CAN FD bit timing for {} / {} bit/s", settings.baudrate, settings.data_baudrate);
            s = api.initialize_fd(handle, timing->data());
        } else {
            const auto btr = classic_btr(settings.baudrate);
            if (!btr) return std::format("bit rate {} bit/s is not supported for PCAN (use 10k ... 1M)", settings.baudrate);
            s = api.initialize(handle, *btr, 0, 0, 0);
        }
        if (s != ERR_OK && s != ERR_CAUTION) return error_text(api, s);
        if (const Status e = api.set_value(handle, PARAM_RECEIVE_EVENT, &event, sizeof(event)); e != ERR_OK) {
            api.uninitialize(handle);
            return "cannot set the receive event: " + error_text(api, e);
        }
        // error frames come in as MSG_ERRFRAME (counted in the bus status); not every device / driver has it
        uint32_t on = PARAMETER_ON;
        api.set_value(handle, PARAM_ALLOW_ERROR_FRAMES, &on, sizeof(on));
        initialised = true;
        offset.reset();
        bus::reset(name);
        return {};
    }

    // Hardware timestamps count from an arbitrary start: map them to the wall clock with the smallest
    // (now - hardware) seen, as SocketCAN does; a jump of more than 1 s restarts the estimate.
    std::chrono::system_clock::time_point wall_time(uint64_t hw_us)
    {
        using std::chrono::microseconds;
        const auto now  = std::chrono::duration_cast<microseconds>(std::chrono::system_clock::now().time_since_epoch());
        const auto hw   = microseconds(static_cast<int64_t>(hw_us));
        const auto seen = now - hw;
        if (!offset || seen < *offset || seen - *offset > std::chrono::seconds(1)) offset = seen;
        return std::chrono::system_clock::time_point(
            std::chrono::duration_cast<std::chrono::system_clock::duration>(hw + *offset));
    }

    // Next frame of the receive queue. Returns the status; `frame` is set for data frames only.
    Status read(std::optional<Frame>& frame)
    {
        std::lock_guard lock(io_mutex);
        uint32_t       id   = 0;
        uint8_t        type = 0;
        const uint8_t* data = nullptr;
        std::size_t    len  = 0;
        uint64_t       us   = 0;
        Msg            m{};
        MsgFd          f{};
        Status         s;
        if (settings.fd) {
            s    = api.read_fd(handle, &f, &us);
            id   = f.id;
            type = f.type;
            data = f.data;
            len  = FD_LENGTHS[f.dlc & 0x0F];
            if (!(type & MSG_FD)) len = std::min<std::size_t>(len, 8);
        } else {
            Timestamp t{};
            s    = api.read(handle, &m, &t);
            id   = m.id;
            type = m.type;
            data = m.data;
            len  = std::min<std::size_t>(m.len, 8);
            us   = t.micros + 1000ull * t.millis + 0x100000000ull * 1000ull * t.millis_overflow;
        }
        if ((s & ERR_QRCVEMPTY) || (s & ~ERR_ANYBUS) != 0) return s;   // nothing read
        if (type & MSG_ERRFRAME) bus::report_error(name, "error frame");
        if (type & (MSG_STATUS | MSG_ERRFRAME | MSG_RTR)) return s;
        Frame out;
        out.id  = id & (type & MSG_EXTENDED ? 0x1FFFFFFFu : 0x7FFu);
        out.fd  = (type & MSG_FD) != 0;
        out.brs = (type & MSG_BRS) != 0;
        out.data.assign(data, data + len);
        out.time = wall_time(us);
        frame    = std::move(out);
        return s;
    }

    void dispatch(const Frame& f)
    {
        std::lock_guard lock(listener_mutex);
        for (const auto& [id, fn] : listeners) fn(f);
    }

    // Controller state (CAN_GetStatus) -> bus status, at most every 100 ms.
    void poll_status()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - status_polled < std::chrono::milliseconds(100)) return;
        status_polled = now;
        Status s;
        {
            std::lock_guard lock(io_mutex);
            if (!initialised) return;
            s = api.get_status(handle);
        }
        if ((s & ~ERR_ANYBUS) != 0) return;   // not a bus state (e.g. adapter unplugged): reported by run()
        bus::State st = bus::State::active;
        if (s & ERR_BUSOFF)                         st = bus::State::bus_off;
        else if (s & ERR_BUSPASSIVE)                st = bus::State::passive;
        else if (s & (ERR_BUSHEAVY | ERR_BUSLIGHT)) st = bus::State::warning;
        bus::report_state(name, st);
    }

    void run(std::stop_token stop)
    {
        Status reported = ERR_OK;
        while (!stop.stop_requested()) {
            WaitForSingleObject(event, 100);
            poll_status();
            // bounded, so that a repeating error status cannot keep us from seeing the stop request
            for (int i = 0; i < 2000 && !stop.stop_requested(); ++i) {
                std::optional<Frame> frame;
                const Status s = read(frame);
                if (frame) dispatch(*frame);
                if (s & ERR_QRCVEMPTY) break;
                if (s == ERR_OK) {
                    reported = ERR_OK;
                    continue;
                }
                // bus states (light / heavy / passive / off) are reported by poll_status()
                if (s != reported && (s & ~ERR_ANYBUS) != 0) std::println(stderr, "{}: {}", name, error_text(api, s));
                reported = s;
                if ((s & ~ERR_ANYBUS) != 0) {   // e.g. adapter unplugged: don't spin
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    break;
                }
                if (!frame) break;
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
    uint32_t count = 0;
    if (api->get_value(0, PARAM_ATTACHED_CHANNELS_COUNT, &count, sizeof(count)) != ERR_OK || count == 0 || count > 256)
        return out;
    std::vector<ChannelInformation> info(count);
    if (api->get_value(0, PARAM_ATTACHED_CHANNELS, info.data(),
                       static_cast<uint32_t>(count * sizeof(ChannelInformation))) != ERR_OK)
        return out;
    for (const auto& c : info) {
        ChannelInfo i;
        i.name = channel_name(c.handle);
        if (i.name.empty()) continue;
        i.device.assign(c.device_name, strnlen(c.device_name, sizeof(c.device_name)));
        i.fd_capable = (c.device_features & FEATURE_FD_CAPABLE) != 0;
        i.occupied   = (c.channel_condition & CHANNEL_OCCUPIED) != 0;
        out.push_back(std::move(i));
    }
    std::ranges::sort(out, {}, &ChannelInfo::name);
    return out;
}

std::shared_ptr<Channel> Channel::open(const std::string& name, const Settings& settings)
{
    const auto handle = parse_channel(name);
    if (!handle) throw std::runtime_error(name + ": not a PCAN channel name (pcan_usb1, pcan_pci1, pcan_lan1, ...)");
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
    auto impl      = std::make_unique<Impl>(*api);
    impl->name     = name;
    impl->settings = settings;
    impl->handle   = *handle;
    impl->event    = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl->event) throw std::runtime_error(name + ": cannot create the receive event");
    if (const auto e = impl->init(); !e.empty()) throw std::runtime_error(name + ": " + e);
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
    const uint8_t extended = (id & 0x80000000u) || sent.id > 0x7FF ? MSG_EXTENDED : 0;   // bit 31 = 29-bit ID
    Status s;
    {
        std::lock_guard lock(impl_->io_mutex);
        if (impl_->settings.fd) {
            MsgFd m{};
            m.id    = sent.id;
            m.type  = extended;
            sent.fd  = fd || data.size() > 8;
            sent.brs = sent.fd && brs;
            const std::size_t n = std::min<std::size_t>(data.size(), sent.fd ? 64 : 8);
            m.dlc = len_to_dlc(n);
            if (sent.fd) m.type |= MSG_FD | (brs ? MSG_BRS : 0);
            std::copy_n(data.begin(), n, m.data);   // padding stays 0
            sent.data.assign(m.data, m.data + FD_LENGTHS[m.dlc]);
            s = impl_->api.write_fd(impl_->handle, &m);
        } else {
            Msg m{};
            m.id   = sent.id;
            m.type = extended;
            m.len  = static_cast<uint8_t>(std::min<std::size_t>(data.size(), 8));
            std::copy_n(data.begin(), m.len, m.data);
            sent.data.assign(m.data, m.data + m.len);
            s = impl_->api.write(impl_->handle, &m);
        }
    }
    if ((s & ~ERR_ANYBUS) != 0 || (s & ERR_BUSOFF)) return impl_->name + ": " + error_text(impl_->api, s);
    sent.time = std::chrono::system_clock::now();
    impl_->dispatch(sent);
    return {};
}

std::string Channel::reset()
{
    std::lock_guard lock(impl_->io_mutex);
    impl_->api.uninitialize(impl_->handle);
    impl_->initialised = false;
    const auto e = impl_->init();
    return e.empty() ? e : impl_->name + ": " + e;
}

#else   // not Windows: PCAN adapters are SocketCAN interfaces there

struct Channel::Impl {
    std::string name;
    Settings    settings;
};

bool available(std::string* error)
{
    if (error) *error = "PCAN-Basic channels are Windows only (Linux: use the SocketCAN interface of peak_usb)";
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
std::string Channel::send(uint32_t, const std::vector<uint8_t>&, bool, bool) { return "PCAN: Windows only"; }
std::string Channel::reset() { return "PCAN: Windows only"; }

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
    os << "pcan::Channel [" << c.name() << ", " << c.settings().baudrate << " bit/s";
    if (c.settings().fd) os << ", FD " << c.settings().data_baudrate << " bit/s";
    return os << "]";
}

}   // namespace pcan
