#include "OpenUrl.hpp"

#include <cstdlib>
#include <format>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace platform {

std::string open_url(const std::string& url)
{
    if (!url.starts_with("https://") && !url.starts_with("http://")) return "not a web address: " + url;
    if (url.find_first_of("\"'`\\ \r\n") != std::string::npos) return "invalid characters in the address: " + url;
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, w.data(), n);
    const auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return r > 32 ? std::string{} : std::format("cannot open the browser (error {})", r);
#else
    // the address has no quotes / spaces (checked above), single quotes keep the shell from touching it
    const std::string cmd = std::format("setsid xdg-open '{}' >/dev/null 2>&1 &", url);
    return std::system(cmd.c_str()) == 0 ? std::string{} : "cannot start xdg-open (open " + url + " in a browser)";
#endif
}

}   // namespace platform
