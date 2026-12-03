#pragma once

// Small OS differences (Linux / Windows) in one place, header-only so every target can use it.

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>

namespace platform {

// Local CAN channels via Linux SocketCAN (CMake option CANEO_SOCKETCAN). Without it only gRPC channels work.
#if defined(CANEO_HAS_SOCKETCAN) && !CANEO_HAS_SOCKETCAN
inline constexpr bool has_socketcan = false;
#else
inline constexpr bool has_socketcan = true;
#endif

// The user's home directory: $HOME, on Windows %USERPROFILE% as fallback. Empty if unknown.
inline std::filesystem::path home_dir()
{
    if (const char* h = std::getenv("HOME"); h && *h) return h;
#ifdef _WIN32
    if (const char* h = std::getenv("USERPROFILE"); h && *h) return h;
#endif
    return {};
}

// caneo's per-user config directory: $XDG_CONFIG_HOME/caneo or ~/.config/caneo (Linux), %APPDATA%\caneo (Windows).
inline std::filesystem::path config_dir()
{
#ifdef _WIN32
    if (const char* a = std::getenv("APPDATA"); a && *a) return std::filesystem::path(a) / "caneo";
#endif
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) return std::filesystem::path(x) / "caneo";
    if (const auto h = home_dir(); !h.empty()) return h / ".config" / "caneo";
    return {};
}

// "~/..." shortened form of p if it lies inside the home directory (with '/' separators), else p unchanged.
inline std::string shorten_home(const std::string& p)
{
    const std::string home = home_dir().string();
    if (home.empty() || p.size() <= home.size() || !p.starts_with(home)) return p;
    const char sep = p[home.size()];
    if (sep != '/' && sep != '\\') return p;
    std::string rest = p.substr(home.size() + 1);
#ifdef _WIN32
    for (char& c : rest) if (c == '\\') c = '/';
#endif
    return "~/" + rest;
}

inline std::tm local_time(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

inline std::tm utc_time(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    return tm;
}

// Inverse of utc_time(): broken-down UTC time -> time_t (timegm).
inline std::time_t utc_to_time_t(std::tm tm)
{
#ifdef _WIN32
    return _mkgmtime(&tm);
#else
    return timegm(&tm);
#endif
}

}   // namespace platform
