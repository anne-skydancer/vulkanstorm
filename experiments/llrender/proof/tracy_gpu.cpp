// SPDX-License-Identifier: GPL-3.0-or-later
// Offline helper for the Tracy 0.11.1 server library. No viewer linkage.
#ifdef _WIN32
#include <windows.h>
#endif
#include <chrono>
#include <memory>
#include <thread>
#include <cstdio>
#include "server/TracyFileRead.hpp"
#include "server/TracyWorker.hpp"
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    auto file = std::unique_ptr<tracy::FileRead>(tracy::FileRead::Open(argv[1]));
    if (!file) return 2;
    auto data = std::make_unique<tracy::Worker>(*file, tracy::EventType::None);
    for (int i=0; i<3000 && !data->AreGpuSourceLocationZonesReady(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!data->AreGpuSourceLocationZonesReady()) return 3;
    std::puts("name\tline\tcpu_start\tcpu_end\tgpu_start\tgpu_end");
    for (const auto& pair: data->GetGpuSourceLocationZones()) {
        auto& loc = data->GetSourceLocation(pair.first);
        const auto* name = data->GetString(loc.name.active ? loc.name : loc.function);
        for (auto& sample: pair.second.zones) {
            auto* z = sample.Zone();
            std::printf("%s\t%u\t%lld\t%lld\t%lld\t%lld\n", name, static_cast<unsigned>(loc.line),
                        static_cast<long long>(z->CpuStart()), static_cast<long long>(z->CpuEnd()),
                        static_cast<long long>(z->GpuStart()), static_cast<long long>(z->GpuEnd()));
        }
    }
}
