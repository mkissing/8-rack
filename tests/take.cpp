// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Runs plugin/src/Screens.cpp without a plugin around it, for screens_test.py.
// Usage: take <rack folder> <run> <MB for pictures> <files to copy before it is stopped, -1: all> [<effect folder> ...]
#include "../plugin/src/Screens.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv)
{
    if (argc < 5) return 2;
    rack::ScreenJob job;
    job.rack = argv[1];
    job.run = argv[2];
    job.memory = std::strtoull(argv[3], nullptr, 10) << 20;
    int left = std::atoi(argv[4]);
    for (int i = 5; i < argc; ++i) job.effects.push_back(argv[i]);
    // Same numbers as in Plugin.cpp
    job.direct = 51; job.directs = 128; job.names = 179; job.skin = 6; job.skins = 64;
    for (int i = 0; i < 128; ++i) job.aliases.push_back(317 + i);
    job.stop = [&] { return left >= 0 && left-- == 0; };
    job.begin = [] { std::puts("BEGIN"); };
    job.log = [](const std::string& line) { std::puts(line.c_str()); };
    std::printf("start %d\n", (int)rack::startScreens(job.rack, job.run));
    std::printf("shown %d\n", (int)rack::readScreens(job.rack).size());
    std::printf("result %d\n", (int)rack::takeScreens(job));
    std::printf("shown %d\n", (int)rack::readScreens(job.rack).size());
    return 0;
}
