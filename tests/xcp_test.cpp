// XCP self-checks and a small command line master.
//
//   caneo_xcp_test --selftest                      value encode / decode
//   caneo_xcp_test --elf <file> [filter]           list the variables of an ELF
//   caneo_xcp_test --a2l <file> [--elf <file>] [filter]   list the variables of an A2L (addresses from the ELF)
//   caneo_xcp_test --iface vcan0 --tx 0x7F0 --rx 0x7F1 [--fd [--no-brs]] [--nopad] (--elf <file> | --a2l <file>)
//                  [--read <var>]... [--write <var>=<value>]... [--poll <var>]... [--daq <var>:<event>]...
//                  [--seconds N]
//   caneo_xcp_test --iface vcan0 ... --flash <image.bin|.hex|.s19> [--flash-addr 0x0] [--flash-clear N] [--no-reset]
//                  firmware update (PROGRAM_START / CLEAR / PROGRAM / RESET), e.g. against scripts/xcp_sim.py --pgm
//   --grpc host:port: XCP through a caneo --grpc_server (e.g. the Pi), --iface = the channel on the server
#include "setup/CanLink.hpp"
#include "config/Config.hpp"
#include "xcp/XcpGrpcTransport.hpp"
#include "xcp/A2lReader.hpp"
#include "xcp/ElfReader.hpp"
#include "xcp/Firmware.hpp"
#include "xcp/XcpMaster.hpp"
#include "compat/print.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <format>
#include <map>
#include <optional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static int failures = 0;

static void check(bool ok, const std::string& what)
{
    if (!ok) {
        std::fputs(std::format("FAIL: {}\n", what).c_str(), stderr);
        ++failures;
    }
}

static int selftest()
{
    for (bool big : {false, true}) {
        for (XcpType t : {XcpType::U8, XcpType::I8, XcpType::U16, XcpType::I16, XcpType::U32, XcpType::I32,
                          XcpType::I64, XcpType::F32, XcpType::F64}) {
            XcpVar v;
            v.type = t;
            v.size = xcp_type_size(t);
            const double val = xcp_type_float(t) ? -12.5 : xcp_type_signed(t) ? -100.0 : 200.0;
            const auto bytes = xcp_encode(val, v, big);
            check(bytes.size() == v.size, std::format("{} size", to_string(t)));
            check(xcp_decode(bytes.data(), v, big) == val, std::format("{} roundtrip ({})", to_string(t), big ? "BE" : "LE"));
        }
        // bitfield: 3 bits at bit 5 of a 16 bit storage unit
        XcpVar b;
        b.type = XcpType::U16; b.size = 2; b.bit_offset = 5; b.bit_size = 3;
        const std::vector<uint8_t> cur = big ? std::vector<uint8_t>{0xFF, 0xFF} : std::vector<uint8_t>{0xFF, 0xFF};
        const auto w = xcp_encode(2.0, b, big, cur);
        check(xcp_decode(w.data(), b, big) == 2.0, "bitfield value");
        XcpVar rest = b; rest.bit_offset = 0; rest.bit_size = 5;
        check(xcp_decode(w.data(), rest, big) == 31.0, "bitfield neighbours untouched");
        XcpVar sb = b; sb.type = XcpType::I16;
        const auto sw = xcp_encode(-3.0, sb, big, cur);
        check(xcp_decode(sw.data(), sb, big) == -3.0, "signed bitfield");
    }
    XcpVar u8; u8.type = XcpType::U8; u8.size = 1;
    bool threw = false;
    try { xcp_encode(300.0, u8, false); } catch (const std::exception&) { threw = true; }
    check(threw, "range check");
    XcpVar le; le.type = XcpType::U32; le.size = 4;
    const auto lb = xcp_encode(0x11223344, le, false);
    check(lb == std::vector<uint8_t>{0x44, 0x33, 0x22, 0x11}, "little endian layout");
    // conversions: LINEAR phys = 0.1 * raw - 40 on an int16
    XcpVar lin; lin.type = XcpType::I16; lin.size = 2; lin.conv = {-40.0, 0.1, 1.0, 0.0};
    const auto lb2 = xcp_encode(25.0, lin, false);
    check(lb2 == std::vector<uint8_t>{0x8A, 0x02}, "linear encode (raw 650)");
    check(std::abs(xcp_decode(lb2.data(), lin, false) - 25.0) < 1e-9, "linear decode");
    threw = false;
    try { xcp_encode(4000.0, lin, false); } catch (const std::exception&) { threw = true; }
    check(threw, "linear range check on the raw value");

    // A2L parsing
    const char* a2l = R"A2L(ASAP2_VERSION 1 71
/begin PROJECT P "" /begin MODULE ecu "the ECU"
  /begin MOD_COMMON "" BYTE_ORDER MSB_FIRST /end MOD_COMMON
  /begin COMPU_METHOD cm_temp "temp" LINEAR "%6.1" "degC" COEFFS_LINEAR 0.1 -40 /end COMPU_METHOD
  /begin COMPU_METHOD cm_rat "" RAT_FUNC "%6.2" "rpm" COEFFS 0 2 0 0 0 1 /end COMPU_METHOD
  /begin COMPU_METHOD cm_mode "" TAB_VERB "%3.0" "" COMPU_TAB_REF vt_mode /end COMPU_METHOD
  /begin COMPU_VTAB vt_mode "" TAB_VERB 2 0 "OFF" 1 "ON \"fast\"" /end COMPU_VTAB
  /begin RECORD_LAYOUT rl_f32 FNC_VALUES 1 FLOAT32_IEEE COLUMN_DIR DIRECT /end RECORD_LAYOUT
  /* comment with /begin inside */
  /begin MEASUREMENT model_B.Temp "model/Sensor/Temp" SWORD cm_temp 0 0 -40 100
    ECU_ADDRESS 0x1000 /begin IF_DATA XCP /begin DAQ_EVENT FIXED_EVENT_LIST EVENT 1 /end DAQ_EVENT /end IF_DATA
  /end MEASUREMENT
  /begin MEASUREMENT speed "" UWORD cm_rat 0 0 0 30000 ECU_ADDRESS 0x1002 READ_WRITE /end MEASUREMENT
  /begin MEASUREMENT mode "" UBYTE cm_mode 0 0 0 1 ECU_ADDRESS 0x1004 BIT_MASK 0x0C /end MEASUREMENT
  /begin CHARACTERISTIC model_P.Gain "model/Ctrl/Gain/Gain" VALUE 0x2000 rl_f32 0 NO_COMPU_METHOD -10 10 /end CHARACTERISTIC
  /begin CHARACTERISTIC model_P.Tab "model/Ctrl/Lookup/Table" VAL_BLK 0x2010 rl_f32 0 NO_COMPU_METHOD 0 1 MATRIX_DIM 2 3 /end CHARACTERISTIC
/end MODULE /end PROJECT)A2L";
    try {
        const A2lModule mod = parse_a2l(a2l, "test.a2l");
        check(mod.objects.size() == 5, std::format("a2l objects ({})", mod.objects.size()));
        check(mod.little_endian == false, "a2l byte order");
        const ElfImage img = a2l_image(mod, nullptr);
        const auto* t = img.find("model_B.Temp");
        check(t && t->address == 0x1000 && t->type == XcpType::I16 && t->unit == "degC" && t->read_only, "a2l measurement");
        check(t && std::abs(t->conv.to_phys(650) - 25.0) < 1e-9, "a2l linear conversion");
        check(t && t->description == "model/Sensor/Temp" && t->name == "Temp", "a2l long identifier");
        const auto* sp = img.find("speed");
        check(sp && !sp->read_only && std::abs(sp->conv.to_phys(100) - 50.0) < 1e-9, "a2l rat_func (raw = 2 * phys)");
        check(sp && std::abs(sp->conv.to_raw(50) - 100.0) < 1e-9, "a2l rat_func inverse");
        const auto* md = img.find("mode");
        check(md && md->bit_offset == 2 && md->bit_size == 2 && md->enumerators.size() == 2 &&
                  md->enumerators[1].second == "ON \"fast\"", "a2l bit mask + verbal table");
        const auto* g = img.find("model_P.Gain");
        check(g && g->type == XcpType::F32 && g->has_limits && g->upper == 10.0 && !g->read_only, "a2l characteristic");
        const auto* e = img.find("model_P.Tab[1][2]");
        check(e && e->address == 0x2010 + 5 * 4, "a2l matrix element address");
        check(img.variables.size() == 3 && img.variables[0].name == "model", "a2l tree by long identifier");
    } catch (const std::exception& ex) {
        check(false, std::format("a2l parse: {}", ex.what()));
    }
    bool bad = false;
    try { parse_a2l("/begin PROJECT x /end MODULE"); } catch (const std::exception&) { bad = true; }
    check(bad, "a2l syntax error detected");

    // firmware images
    try {
        // Intel HEX: extended linear address 0x0800, 4 bytes at 0x08000000, 2 bytes at 0x08000006 (gap of 2)
        const auto h = parse_firmware(":020000040800F2\n:0400000001020304F2\n:020006000506ED\n:00000001FF\n", "hex");
        check(h.base == 0x08000000 && h.data == std::vector<uint8_t>{1, 2, 3, 4, 0xFF, 0xFF, 5, 6} && h.gap_bytes == 2,
              std::format("intel hex ({})", h));
        // S-record (S1, 16 bit address 0x0010) + header + S9
        const auto r = parse_firmware("S00600004844521B\nS1070010AABBCCDDDA\nS9030000FC\n", "srec");
        check(r.base == 0x10 && r.data == std::vector<uint8_t>{0xAA, 0xBB, 0xCC, 0xDD}, std::format("s-record ({})", r));
        FirmwareImage c;
        c.data = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        check(c.crc32() == 0xCBF43926u, "crc32 check value");
    } catch (const std::exception& ex) {
        check(false, std::format("firmware parse: {}", ex.what()));
    }
    bad = false;
    try { parse_firmware(":0400000001020304F3\n", "hex"); } catch (const std::exception&) { bad = true; }
    check(bad, "intel hex checksum error detected");

    // ip -details -statistics of the Pi's PCAN-M.2 channel (peak_pciefd) -> CanLinkInfo, compare with a config
    {
        const auto l = parse_can_link(
            "5: can2: <NOARP,UP,LOWER_UP,ECHO> mtu 72 qdisc pfifo_fast state UP mode DEFAULT group default qlen 10\n"
            "    link/can  promiscuity 0 allmulti 0 minmtu 0 maxmtu 0 \n"
            "    can <FD> state ERROR-ACTIVE (berr-counter tx 0 rx 3) restart-ms 100 \n"
            "\t  bitrate 1000000 sample-point 0.850\n"
            "\t  tq 12 prop-seg 33 phase-seg1 34 phase-seg2 12 sjw 6 brp 1\n"
            "\t  peak_canfd: tseg1 1..256 tseg2 1..128 sjw 1..128 brp 1..1024 brp_inc 1\n"
            "\t  dbitrate 1000000 dsample-point 0.800\n"
            "\t  dtq 25 dprop-seg 15 dphase-seg1 16 dphase-seg2 8 dsjw 4 dbrp 2\n"
            "\t  clock 80000000 \n"
            "\t  re-started bus-errors arbit-lost error-warn error-pass bus-off\n"
            "\t  2          0          0          1          1          2         numtxqueues 1\n");
        check(l.name == "can2" && l.up && l.fd && !l.fd_non_iso, std::format("can link flags: {}", l));
        check(l.bitrate == 1'000'000 && l.data_bitrate == 1'000'000 && l.clock == 80'000'000, std::format("can link rates: {}", l));
        check(std::abs(l.sample_point - 0.85) < 1e-9 && std::abs(l.data_sample_point - 0.8) < 1e-9, std::format("can link sp: {}", l));
        check(l.state == "ERROR-ACTIVE" && l.tx_errors == 0 && l.rx_errors == 3, std::format("can link state: {}", l));
        check(l.restarts == 2 && l.bus_off == 2 && l.error_passive == 1, std::format("can link stats: {}", l));
        InterfaceConfig ic;
        ic.name = "can2"; ic.baudrate = 1'000'000; ic.fd = true; ic.data_baudrate = 1'000'000;
        ic.sample_point = 0.85; ic.data_sample_point = 0.8;
        check(can_link_matches(l, ic), "can link matches 1M/1M 85/80");
        check(can_link_args(ic) == "type can bitrate 1000000 sample-point 0.85 dbitrate 1000000 dsample-point 0.8 fd on fd-non-iso off",
              "can link args: " + can_link_args(ic));
        ic.data_baudrate = 5'000'000;
        check(!can_link_matches(l, ic), "can link differs in dbitrate");
        ic.data_baudrate = 1'000'000; ic.data_sample_point = 0.75;
        check(!can_link_matches(l, ic), "can link differs in dsample-point");
        ic.data_sample_point = 0; ic.fd_non_iso = true;
        check(!can_link_matches(l, ic), "can link differs in non-ISO");
        const auto c = parse_can_link("3: can0: <NOARP,ECHO> mtu 16 qdisc noop state DOWN\n    link/can\n"
                                      "    can state STOPPED restart-ms 0 \n\t  bitrate 500000 sample-point 0.875\n");
        check(!c.up && !c.fd && c.state == "STOPPED" && c.bitrate == 500'000 && c.tx_errors == -1, std::format("can link classic: {}", c));
    }

    std::puts(failures ? "selftest FAILED" : "selftest ok");
    return failures ? 1 : 0;
}

static void print_var(const ElfVariable& v, const std::string& filter, int depth)
{
    if (v.leaf() && (filter.empty() || v.path.find(filter) != std::string::npos || v.description.find(filter) != std::string::npos))
        std::println("{:<34} 0x{:08X} {:>3} {:<7}{}{}  {}", v.path, v.address, v.size, to_string(v.type),
                     v.bit_size ? std::format(" bits {}+{}", v.bit_offset, v.bit_size) : "",
                     v.unit.empty() ? "" : " [" + v.unit + "]", v.description.empty() ? v.type_name : v.description);
    for (const auto& c : v.children) print_var(c, filter, depth + 1);
}

int main(int argc, char* argv[])
{
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty()) {
        std::puts("usage: see the comment at the top of tests/xcp_test.cpp");
        return 2;
    }
    if (args[0] == "--selftest") return selftest();

    std::string elf_path, a2l_path, iface;
    XcpTargetConfig target;
    std::vector<std::string> reads, polls;
    std::vector<std::pair<std::string, double>> writes;
    std::vector<std::pair<std::string, int>> daqs;
    double seconds = 2.0;
    std::string flash_path;
    XcpFlashOptions flash_opt;
    std::string filter;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto next = [&] { return i + 1 < args.size() ? args[++i] : std::string{}; };
        const std::string& a = args[i];
        if (a == "--elf") elf_path = next();
        else if (a == "--a2l") a2l_path = next();
        else if (a == "--iface") target.interface = next();
        else if (a == "--grpc") target.grpc = next();   // host:port of a caneo --grpc_server, --iface = its channel
        else if (a == "--tx") target.tx_id = static_cast<uint32_t>(std::stoul(next(), nullptr, 0));
        else if (a == "--rx") target.rx_id = static_cast<uint32_t>(std::stoul(next(), nullptr, 0));
        else if (a == "--fd") target.fd = true;
        else if (a == "--no-brs") target.brs = false;
        else if (a == "--nopad") target.pad = false;
        else if (a == "--pad") target.pad = true;
        else if (a == "--read") reads.push_back(next());
        else if (a == "--poll") polls.push_back(next());
        else if (a == "--seconds") seconds = std::stod(next());
        else if (a == "--flash") flash_path = next();
        else if (a == "--flash-addr") flash_opt.address = std::stoull(next(), nullptr, 0);
        else if (a == "--flash-clear") flash_opt.clear_size = static_cast<uint32_t>(std::stoul(next(), nullptr, 0));
        else if (a == "--no-reset") flash_opt.reset = false;
        else if (a == "--write") {
            const auto s = next();
            const auto eq = s.find('=');
            writes.emplace_back(s.substr(0, eq), std::stod(s.substr(eq + 1)));
        } else if (a == "--daq") {
            const auto s = next();
            const auto c = s.rfind(':');
            daqs.emplace_back(s.substr(0, c), std::stoi(s.substr(c + 1)));
        } else filter = a;
    }

    if (!flash_path.empty()) {   // firmware update only
        const FirmwareImage fw = load_firmware(flash_path);
        std::println("{} -> {} @ 0x{:X}", fw, target.interface, flash_opt.address);
        XcpMaster m(target);
        if (!target.grpc.empty())
            m.set_transport_factory([](const XcpTargetConfig& c) -> std::unique_ptr<XcpTransport> {
                return std::make_unique<XcpGrpcTransport>(c.interface, c.grpc, c.interface, c.tx_id, c.rx_id, c.fd, c.pad);
            });
        m.flash(fw.data, flash_opt);
        XcpFlashProgress p;
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            p = m.flash_progress();
            for (const auto& msg : m.take_messages()) std::println("  {}", msg);
        } while (p.active);
        std::println("{}", p);
        return p.ok ? 0 : 1;
    }

    ElfImage img;
    if (!a2l_path.empty()) {
        const A2lModule mod = load_a2l(a2l_path);
        std::println("{}", mod);
        std::optional<ElfImage> elf;
        if (!elf_path.empty()) elf = load_elf(elf_path);
        img = a2l_image(mod, elf ? &*elf : nullptr);
    } else {
        img = load_elf(elf_path);
    }
    std::println("{}", img);
    for (const auto& w : img.warnings) std::println("warning: {}", w);
    if (target.interface.empty()) {
        for (const auto& v : img.variables) print_var(v, filter, 0);
        return 0;
    }

    const auto var = [&](const std::string& name, int event) {
        const auto* v = img.find(name);
        if (!v) throw std::runtime_error("unknown variable " + name);
        return XcpVar::from(*v, 0, event);
    };

    XcpMaster m(target);
    if (!target.grpc.empty())
        m.set_transport_factory([](const XcpTargetConfig& c) -> std::unique_ptr<XcpTransport> {
            return std::make_unique<XcpGrpcTransport>(c.interface, c.grpc, c.interface, c.tx_id, c.rx_id, c.fd, c.pad);
        });
    std::mutex mu;
    std::map<std::string, std::pair<int, double>> seen;   // count, last
    m.set_sample_fn([&](const std::string& n, double t, double v) {
        std::lock_guard l(mu);
        auto& s = seen[n];
        ++s.first;
        s.second = v;
        (void)t;
    });
    m.connect();
    for (int i = 0; i < 100 && m.state() == XcpMaster::State::Connecting || m.state() == XcpMaster::State::Disconnected; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::println("state: {} - {}", to_string(m.state()), m.status());
    std::println("{}", m.info());
    for (const auto& e : m.events()) std::println("event {}: {} ({} s)", e.number, e.name, e.cycle_s);

    for (const auto& r : reads) m.read(var(r, -1));
    for (const auto& [n, v] : writes) m.write(var(n, -1), v);
    std::vector<XcpVar> meas;
    for (const auto& p : polls) meas.push_back(var(p, -1));
    for (const auto& [n, e] : daqs) meas.push_back(var(n, e));
    if (!meas.empty()) m.set_measurements(meas, 20);
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    std::println("rate: {:.1f} samples/s", m.rate_hz());
    for (const auto& msg : m.take_messages()) std::println("  {}", msg);
    std::lock_guard l(mu);
    for (const auto& [n, s] : seen) std::println("{:<40} {:>6} samples, last {}", n, s.first, s.second);
    m.disconnect();
    return m.state() == XcpMaster::State::Error ? 1 : 0;
}
