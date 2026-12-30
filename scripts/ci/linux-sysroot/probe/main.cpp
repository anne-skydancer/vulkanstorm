// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
// Uses libstdc++ (strings, streams, threads, exceptions) and glibc, so that the toy's symbol
// versions show which runtime it linked.
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>

int probe_value();

int main()
{
    std::map<std::string, int> counts;
    std::thread worker([&counts] { counts["probe"] += probe_value(); });
    worker.join();
    try
    {
        throw std::runtime_error("probe");
    }
    catch (const std::exception& e)
    {
        std::cout << e.what() << ' ' << counts["probe"] << '\n';
    }
    return 0;
}
