#pragma once

#include <string>
#include <vector>

// Files opened / saved in any file dialog of the GUI, kept in ~/.config/caneo/recent_files (independent of a caneo.yaml),
// newest first, max 200 absolute paths. The dialogs filter them by their extensions.
std::vector<std::string> recent_files();   // only files that still exist
void                     remember_file(const std::string& path);
void                     forget_file(const std::string& path);
