// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Finds effects in a "VST2 Plugins" folder by reading each plugin.json. Never opens a plugin binary.
// Reads files: not for the audio thread.
#pragma once

#include <string>
#include <vector>

namespace rack {

struct FoundPlugin
{
    std::string name;
    std::string manufacturer;
    std::string folder;     // folder name inside "VST2 Plugins"
    std::string root;       // the "VST2 Plugins" folder itself
    std::string file;       // full path of the library for this machine
};

struct ScanResult
{
    int folders = 0;                    // plugin folders seen, i.e. with a plugin.json, usable or not
    std::vector<FoundPlugin> effects;   // usable effects, sorted by name
};

// fileKey: "file64" or "file32", as in plugin.json. skipFolder: full path of the caller's own folder.
ScanResult scanFolder(const std::string& root, const std::string& fileKey, const std::string& skipFolder);

} // namespace rack
