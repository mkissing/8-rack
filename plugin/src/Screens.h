// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Takes the screens of the installed effects over into the rack's own screen files, on the device itself. The effects
// are only read. The MPC reads the result when the rack is inserted the next time.
// Files and memory: only for a thread of its own.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace rack {

struct ScreenJob
{
    // Same numbers as in Plugin.cpp and make_skin.py
    // The effect's parameter n is the rack's direct + n, from directs on far + n - directs. Its name likewise.
    int direct = 0, directs = 0, names = 0, far = 0, fars = 0, farNames = 0, farNamed = 0;
    int skin = 0, skins = 0;                            // parameter that says which screen is shown, its steps
    std::vector<int> aliases;                           // parameters that stand in for one with a list of choices
    std::string rack;                                   // the rack's own folder
    std::vector<std::string> effects;                   // full paths of the effects' folders
    std::string run;                                    // tells this run of the MPC software from the ones before
    unsigned long long memory = 0;                      // bytes that decoded pictures may take
    // The MPC builds every element of every screen each time it opens the rack, 0.1 ms each. Screens above the first
    // number, and those that would take all together above the second, wait until their effect is used, see useScreen().
    int elements = 1000, allElements = 6000;
    std::function<bool()> stop;                         // asked often
    std::function<void(int, int)> progress;             // screens done, effects with a screen; the first call says there is something to do
    std::function<void(const std::string&)> log;
};

// To be called when the rack starts, before the screens are used. New screens are on trial until trialPassed(): when the
// MPC goes down before that, the next start puts the plain screen back and halves the memory for pictures.
// False: that has just happened.
bool startScreens(const std::string& rack, const std::string& run);
void trialPassed(const std::string& rack);

enum class Screens { kCurrent, kReady, kFailed, kStopped };

Screens takeScreens(const ScreenJob& job);

// Effects whose screens wait. To be called when such an effect is loaded: true when it waited, takeScreens() will bring
// its screen now, and from then on always.
std::vector<std::string> waitingScreens(const std::string& rack);
bool useScreen(const std::string& rack, const std::string& effect);

struct TakenScreen
{
    std::string folder;
    std::vector<std::pair<int, int>> aliases;           // alias (index into ScreenJob::aliases), parameter of the effect
};
std::vector<TakenScreen> readScreens(const std::string& rack);      // screen 1 is the first; empty when list and screen do not belong together

} // namespace rack
