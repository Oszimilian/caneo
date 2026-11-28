// ETH mode self-check:
//   - a .proto file parsed at runtime (ProtoSchema)
//   - Lua table -> protobuf -> bytes -> protobuf -> flattened signals / Lua table
//   - .proto text -> FileDescriptorProto -> text (ProtoText) gives the same file
//   - set_path (what the UDP Out block of the flows writes)
//   - EthRuntime: UDP in -> decode -> frames (flows / live), send() -> encode -> UDP out over localhost
//
//   caneo_eth_test <test.proto>
#include "eth/EthRuntime.hpp"
#include "eth/ProtoSchema.hpp"
#include "eth/ProtoText.hpp"
#include "eth/ProtoValue.hpp"

#include <boost/asio.hpp>
#include <sol/sol.hpp>

#include <atomic>
#include <cstdio>
#include <format>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

namespace asio = boost::asio;
using udp      = asio::ip::udp;

static int failures = 0;

static void check(bool ok, const std::string& what)
{
    std::fputs(std::format("{}: {}\n", ok ? "ok  " : "FAIL", what).c_str(), ok ? stdout : stderr);
    if (!ok) ++failures;
}

static double signal(const std::vector<DecodedSignal>& sig, const std::string& name, double fallback = -999.0)
{
    for (const auto& s : sig)
        if (s.name == name) return s.value;
    return fallback;
}

int main(int argc, char* argv[])
{
    if (argc != 2) {
        std::fputs("usage: caneo_eth_test <test.proto>\n", stderr);
        return 2;
    }
    const std::string proto = argv[1];

    // ── schema ──
    const auto schema = ProtoSchema::load(proto);
    for (const auto& e : schema->errors()) std::fputs((e + "\n").c_str(), stderr);
    check(schema->ok(), "parse " + proto);
    if (!schema->ok()) return 1;
    const auto names = schema->message_names();
    check(std::ranges::contains(names, "caneo.test.Pose") && std::ranges::contains(names, "caneo.test.Wheel"), "message names");
    const auto* pose_d = schema->find_message("Pose");
    const auto* cmd_d  = schema->find_message("caneo.test.Command");
    check(pose_d && cmd_d, "find_message by short and full name");
    const auto broken = ProtoSchema::load_text("broken.proto", "syntax = \"proto3\";\nmessage A { int32 x = 1 }\n");
    check(!broken->ok() && !broken->errors().empty() && broken->errors().front().starts_with("2:"), "error with line number");

    // ── Lua -> protobuf -> bytes -> flattened / Lua ──
    {
        sol::state lua;
        lua.open_libraries(sol::lib::base);
        const sol::table t = lua.script(R"(return {
            x = 1.5, y = -2, yaw = 0.25, mode = "MODE_AUTO", label = "hello", seq = 7, lidar = 3,
            wheels = { {speed = 10, slip = true}, {speed = 11} },
            gains = { kp = 2.5 } })");
        auto m = schema->make(pose_d);
        const auto err = proto_value::from_lua(t, *m);
        check(err.empty(), "from_lua " + err);
        std::string raw;
        m->SerializeToString(&raw);
        auto back = schema->make(pose_d);
        check(back->ParseFromString(raw), std::format("parse {} bytes", raw.size()));

        std::vector<DecodedSignal> sig;
        proto_value::flatten(*back, sig);
        check(signal(sig, "x") == 1.5 && signal(sig, "y") == -2 && signal(sig, "yaw") == 0.25, "flatten scalars");
        check(signal(sig, "mode") == 1, "flatten enum");
        check(signal(sig, "wheels[0].speed") == 10 && signal(sig, "wheels[0].slip") == 1 && signal(sig, "wheels[1].speed") == 11,
              "flatten repeated messages");
        check(signal(sig, "gains[kp]") == 2.5, "flatten map");
        check(signal(sig, "seq") == 7 && signal(sig, "lidar") == 3 && signal(sig, "camera") == 0, "flatten optional / oneof");
        check(signal(sig, "label") == -999.0, "strings are not signals");

        const sol::table l = proto_value::to_lua(lua, *back);
        check(l["wheels"][2]["speed"].get<double>() == 11 && l["gains"]["kp"].get<double>() == 2.5 &&
                  l["label"].get<std::string>() == "hello",
              "to_lua");
        const auto bad = proto_value::from_lua(lua.script("return {nope = 1}"), *schema->make(pose_d));
        check(bad.find("nope") != std::string::npos, "unknown field is reported: " + bad);

        auto w = schema->make(pose_d);
        check(proto_value::set_path(*w, "x", 3.5).empty() && proto_value::set_path(*w, "wheels[2].speed", 7).empty() &&
                  proto_value::set_path(*w, "gains[kd]", 0.5).empty() && proto_value::set_path(*w, "mode", 2).empty() &&
                  proto_value::set_path(*w, "seq", 9).empty(),
              "set_path");
        std::vector<DecodedSignal> ws;
        proto_value::flatten(*w, ws);
        check(signal(ws, "x") == 3.5 && signal(ws, "wheels[2].speed") == 7 && signal(ws, "wheels[0].speed") == 0 &&
                  signal(ws, "gains[kd]") == 0.5 && signal(ws, "mode") == 2 && signal(ws, "seq") == 9,
              "set_path values");
        check(!proto_value::set_path(*w, "label", 1).empty() && !proto_value::set_path(*w, "nope", 1).empty() &&
                  !proto_value::set_path(*w, "wheels[x].speed", 1).empty(),
              "set_path errors");

        const auto paths = proto_value::field_paths(pose_d, 2);
        check(std::ranges::contains(paths, "wheels[1].slip") && std::ranges::contains(paths, "x") &&
                  !std::ranges::contains(paths, "label"),
              "field_paths");
    }

    // ── .proto text round trip ──
    {
        std::ifstream     in(proto);
        std::stringstream ss;
        ss << in.rdbuf();
        google::protobuf::FileDescriptorProto a, b;
        std::vector<std::string>              errs;
        check(proto_text::parse(ss.str(), a, errs), "proto_text::parse");
        check(proto_text::unsupported(a).empty(), "structure editable");
        const std::string printed = proto_text::print(a);
        check(proto_text::parse(printed, b, errs), "parse printed text");
        check(a.SerializeAsString() == b.SerializeAsString(), "print -> parse gives the same file");
        check(ProtoSchema::load_text(proto, printed)->ok(), "printed text compiles");
        if (a.SerializeAsString() != b.SerializeAsString())
            std::fputs(("--- original\n" + a.DebugString() + "--- printed + parsed\n" + b.DebugString()).c_str(), stderr);
    }

    // ── EthRuntime over localhost ──
    {
        asio::io_context io;
        auto             work = asio::make_work_guard(io);
        std::thread      th([&io] { io.run(); });

        udp::socket sink(io, udp::endpoint(asio::ip::make_address("127.0.0.1"), 0));   // receives the commands
        const int   out_port = sink.local_endpoint().port();
        int         in_port  = 0;
        {
            udp::socket probe(io, udp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
            in_port = probe.local_endpoint().port();
        }

        PipelineSpec spec;
        const auto node = [&](int id, std::string type, auto&& fill) {
            PipelineNodeSpec n;
            n.id   = id;
            n.type = std::move(type);
            fill(n);
            spec.nodes.push_back(n);
        };
        node(1, "udp_in", [&](auto& n) { n.host = "127.0.0.1"; n.port = in_port; });
        node(2, "proto_decode", [&](auto& n) { n.name = "pose"; n.proto = proto; });
        node(3, "live", [](auto&) {});
        node(4, "process", [](auto&) {});
        node(5, "proto_encode", [&](auto& n) { n.name = "cmd"; n.proto = proto; });
        node(6, "udp_out", [&](auto& n) { n.host = "127.0.0.1"; n.port = out_port; });
        spec.links = {{1, 0, 2, 0}, {2, 0, 3, 0}, {2, 0, 4, 0}, {4, 0, 5, 0}, {5, 0, 6, 0}};

        EthRuntime rt(io);
        std::mutex                   mtx;
        std::map<std::string, double> seen;   // iface/signal -> value
        rt.set_frame_fn([&](const CanFrame& f) {
            std::lock_guard lock(mtx);
            for (const auto& s : f.decoded()) seen[f.header().interface + "/" + f.msg_name() + "/" + s.name] = s.value;
        });
        const auto problems = rt.configure(spec);
        for (const auto& p : problems) std::fputs(("problem: " + p + "\n").c_str(), stderr);
        check(problems.empty() && rt.running(), "configure");

        auto pose = schema->make(pose_d);
        pose->GetReflection()->SetDouble(pose.get(), pose_d->FindFieldByName("x"), 21.0);
        std::string raw;
        pose->SerializeToString(&raw);
        udp::socket tx(io, udp::v4());
        tx.send_to(asio::buffer(raw), udp::endpoint(asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(in_port)));
        for (int i = 0; i < 200; ++i) {
            {
                std::lock_guard lock(mtx);
                if (seen.contains("eth/pose/Pose/x")) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        {
            std::lock_guard lock(mtx);
            check(seen["eth/pose/Pose/x"] == 21.0, "frame of the decoded input");
            // a datagram does not name its type: it is published as every type it fits without unknown fields
            // (here also Command, whose field 1 is a double too); the flow block picks the type
            check(seen["eth/pose/Command/x"] == 21.0, "the same datagram as another fitting type");
        }

        // what a UDP Out block of a flow does (on the io thread)
        std::promise<std::string> sent;
        asio::post(io, [&] { sent.set_value(rt.send("cmd", "Command", {{"x", 42.0}, {"mode", 2.0}})); });
        const std::string send_err = sent.get_future().get();
        check(send_err.empty(), "send() " + send_err);
        std::promise<std::string> bad;
        asio::post(io, [&] { bad.set_value(rt.send("nope", "Command", {})); });
        check(!bad.get_future().get().empty(), "send() to an unknown block fails");
        std::promise<std::string> bad_msg;
        asio::post(io, [&] { bad_msg.set_value(rt.send("cmd", "Nope", {})); });
        check(!bad_msg.get_future().get().empty(), "send() of an unknown message fails");

        std::vector<char> buf(2048);
        udp::endpoint     from;
        sink.non_blocking(true);
        std::size_t n = 0;
        for (int i = 0; i < 200 && n == 0; ++i) {
            boost::system::error_code ec;
            n = sink.receive_from(asio::buffer(buf), from, 0, ec);
            if (ec) { n = 0; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        }
        check(n > 0, "command received over UDP");
        auto cmd = schema->make(cmd_d);
        check(n > 0 && cmd->ParseFromArray(buf.data(), static_cast<int>(n)), "command parses");
        std::vector<DecodedSignal> sig;
        proto_value::flatten(*cmd, sig);
        check(signal(sig, "x") == 42.0 && signal(sig, "mode") == 2, std::format("command x = {}, mode = {}", signal(sig, "x"), signal(sig, "mode")));
        {
            std::lock_guard lock(mtx);
            check(seen["eth/cmd/Command/x"] == 42.0, "frame of the sent output");
        }

        // a second configure with the same ports must work (old sockets are released first)
        check(rt.configure(spec).empty(), "reconfigure on the same ports");
        rt.stop();
        check(!rt.running(), "stop");
        work.reset();
        io.stop();
        th.join();
    }

    std::fputs(failures ? "FAILED\n" : "all ok\n", failures ? stderr : stdout);
    return failures ? 1 : 0;
}
