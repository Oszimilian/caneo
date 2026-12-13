#include "config/AppConfig.hpp"
#include "compat/print.hpp"
#include "logger/LogReader.hpp"
#include "modes/config_picker.hpp"
#if CANEO_HAS_GUI
#include "modes/run_gui.hpp"
#endif
#include "modes/run_live.hpp"
#include "modes/run_playback.hpp"
#include "modes/run_tui.hpp"
#include "setup/InterfaceSetup.hpp"
#include "grpc/RemoteInterfaces.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

// Replaces the running caneo by a new one with `args` (args[0] = program name). Only returns on failure.
[[noreturn]] void restart_process(const std::vector<std::string>& args)
{
#ifdef _WIN32
    // No exec on Windows: start the new process, then end this one.
    wchar_t exe[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) {
        std::println(stderr, "Restart failed: cannot determine the executable path");
        std::exit(1);
    }
    // Command line with the quoting rules of CommandLineToArgvW (backslashes only special before '"')
    std::string cmdline;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = i == 0 ? std::string("caneo") : args[i];
        if (!cmdline.empty()) cmdline += ' ';
        if (!a.empty() && a.find_first_of(" \t\"") == std::string::npos) {
            cmdline += a;
            continue;
        }
        cmdline += '"';
        std::size_t backslashes = 0;
        for (char c : a) {
            if (c == '\\') { ++backslashes; continue; }
            if (c == '"') cmdline.append(backslashes * 2 + 1, '\\');
            else          cmdline.append(backslashes, '\\');
            backslashes = 0;
            cmdline += c;
        }
        cmdline.append(backslashes * 2, '\\');
        cmdline += '"';
    }
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, cmdline.c_str(), -1, nullptr, 0);
    std::wstring wcmd(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, cmdline.c_str(), -1, wcmd.data(), wlen);

    STARTUPINFOW        si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof si;
    if (!CreateProcessW(exe, wcmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        std::println(stderr, "Restart failed: CreateProcess error {}", GetLastError());
        std::exit(1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::exit(0);
#else
    std::vector<char*> argv_new;
    for (const auto& a : args)
        argv_new.push_back(const_cast<char*>(a.c_str()));
    argv_new.push_back(nullptr);
    execv("/proc/self/exe", argv_new.data());
    std::println(stderr, "Restart failed: {}", std::strerror(errno));
    std::exit(1);
#endif
}

}   // namespace

int main(int argc, char* argv[]) {
    AppConfig app;
    try {
        app = AppConfig::parse(argc, argv);
    } catch (const std::exception& e) {
        std::println(stderr, "Error loading config: {}", e.what());
        return 1;
    }

    // In playback mode: auto-detect interfaces from the log if none were specified.
    if (!app.playback_path.empty() && app.config.interfaces.empty()) {
        std::unique_ptr<LogReader> reader;
        try {
            reader = open_log_reader(app.playback_path);
        } catch (const std::exception& e) {
            std::println(stderr, "Error: {}", e.what());
            return 1;
        }
        for (const auto& iface : reader->scan_interfaces()) {
            InterfaceConfig cfg;
            cfg.name = iface;
            app.config.interfaces.push_back(std::move(cfg));
        }
    }

    // Terminal UI without a config: let the user search one (the GUI opens its own dialog).
    if (!app.config_found && app.playback_path.empty() && app.tui_mode) {
        const auto chosen = pick_config_tui();
        if (!chosen) return 0;
        try {
            app.config      = load_config(*chosen);
            app.config_path = *chosen;
        } catch (const std::exception& e) {
            std::println(stderr, "Error loading config: {}", e.what());
            return 1;
        }
    }

    // The GUI can start without interfaces: channels are set up in Settings.
    if (app.config.interfaces.empty() && app.playback_path.empty() && !app.gui_mode) {
        std::println(stderr, "Error: no interfaces specified and no caneo.yaml found.");
        return 1;
    }

    // The GUI sets the interfaces up when "Start" is pressed (no password prompt before that).
    if (!app.gui_mode && !app.config.interfaces.empty() && app.grpc_client.empty()) {
        try {
            setup_interfaces(app.config);
        } catch (const std::exception& e) {
            std::println(stderr, "Error setting up interfaces: {}", e.what());
            return 1;
        }
        // remote channels with a Baudrate block: the server applies the bit timing
        std::vector<std::string> errors;
        for (const auto& line : configure_remote_channels(app.config.interfaces, errors)) std::println("  {}", line);
        for (const auto& e : errors) std::println(stderr, "Warning: remote channel setup: {}", e);
    }

    bool restart = false;
    try {
        if (!app.playback_path.empty()) run_playback(app);
        else if (app.tui_mode)          run_tui(app);
#if CANEO_HAS_GUI
        else if (app.gui_mode)          restart = run_gui(app);
#else
        else if (app.gui_mode)          throw std::runtime_error("built without GUI (CANEO_GUI=OFF), use --tui or --headless");
#endif
        else                            run_live(app);
    } catch (const std::exception& e) {
        std::println(stderr, "Error: {}", e.what());
        return 1;
    }

    if (restart) {
        // Everything is shut down at this point (sockets closed, log flushed):
        // replace the process with a fresh caneo using the saved config.
        std::println("Restarting with {}", app.config_path);
        restart_process(app.restart_args());
    }
}
