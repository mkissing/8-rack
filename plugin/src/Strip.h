// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Film strips: PNG pictures with the positions of a knob one below the other. The MPC keeps every picture decoded in
// memory, so a strip with 101 positions costs three times what one with 33 does.
#pragma once

#include <string>

namespace rack {

struct PngInfo { unsigned width = 0, height = 0; bool simple = false; };     // simple: 8 bits, not interlaced
bool pngInfo(const std::string& png, PngInfo& info);        // the first 33 bytes are enough

int fewerFrames(int frames);        // how many are kept: 31 to 63 of 64 and more, an odd number, so the middle stays

// The same picture with only some of its frames, in the same colour format. False: damaged or not a simple strip.
bool thinStrip(const std::string& png, int frames, int keep, std::string& out);

} // namespace rack
