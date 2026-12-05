#pragma once

#include <string>

namespace platform {

// Opens an http(s) URL in the default browser, detached (Windows: ShellExecute, Linux: xdg-open).
// Returns an error text, empty on success. Other schemes are refused.
std::string open_url(const std::string& url);

}   // namespace platform
