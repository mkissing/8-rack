// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Runs plugin/src/Screens.cpp without a plugin around it, for screens_test.py.
// Usage: take <rack folder> <run> <MB for pictures> <files to copy before it is stopped, -1: all> [<effect folder> ...]
#include "../plugin/src/Screens.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv)
{
    if (argc > 2 && std::string(argv[1]) == "use")       // take use <rack folder> <effect> ...
    {
        for (int i = 3; i < argc; ++i) std::printf("%d\n", (int)rack::useScreen(argv[2], argv[i]));
        return 0;
    }
    if (argc < 5) return 2;
    rack::ScreenJob job;
    job.rack = argv[1];
    job.run = argv[2];
    job.memory = std::strtoull(argv[3], nullptr, 10) << 20;
    int left = std::atoi(argv[4]);
    for (int i = 5; i < argc; ++i) job.effects.push_back(argv[i]);
    // Same numbers as in Plugin.cpp
    job.direct = 51; job.directs = 128; job.names = 179; job.skin = 6; job.skins = 64;
    job.far = 456; job.fars = 896; job.farNames = 1544; job.farNamed = 384;
    for (int i = 0; i < 320; ++i) job.aliases.push_back(i < 128 ? 317 + i : 1352 + i - 128);
    job.stop = [&] { return left >= 0 && left-- == 0; };
    job.progress = [](int done, int all) { std::printf("PROGRESS %d of %d\n", done, all); };
    job.log = [](const std::string& line) { std::puts(line.c_str()); };
    std::printf("start %d\n", (int)rack::startScreens(job.rack, job.run));
    std::printf("shown %d\n", (int)rack::readScreens(job.rack).size());
    std::printf("result %d\n", (int)rack::takeScreens(job));
    std::printf("shown %d\n", (int)rack::readScreens(job.rack).size());
    return 0;
}
