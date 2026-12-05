#pragma once

// Help in the GUI: links to the documentation on GitHub ("?" menu) and the "driver missing" guide for
// PCAN / Vector adapters (Windows).

#include <string>

namespace help {

inline constexpr const char* REPO_URL = "https://github.com/Oszimilian/caneo";
// docs/<path> in the repository, e.g. doc_url("getting-started/README.md")
std::string doc_url(const std::string& path);

// Button that opens `url` in the browser; tooltip = the address, right-click copies it.
// Returns the error of the last attempt (empty: fine) through `error` if given.
void link_button(const char* label, const std::string& url, std::string* error = nullptr);

enum class Driver { pcan, vector };
const char* driver_name(Driver d);   // "PEAK PCAN" / "Vector"

// Step-by-step guide to install the driver, with a button to the download page. `error` = the driver's error
// (empty: installed). Wraps at `wrap_em` font sizes. Returns true when "Check again" was clicked.
bool driver_guide(Driver d, const std::string& error, float wrap_em = 30.0f);

}   // namespace help
