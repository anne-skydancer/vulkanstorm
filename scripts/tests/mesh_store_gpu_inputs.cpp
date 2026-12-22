// SPDX-License-Identifier: GPL-3.0-or-later
// Emit the production mask table, route decisions and packed commands
// consumed by area5_gpu_parity_gl.py. No viewer or GL dependencies.
#include "llmeshstore.h"
#include "llstochasticstate.h"
#include <array>
#include <cassert>
#include <fstream>

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    std::ofstream out(argv[1], std::ios::binary);
    using namespace render::mesh;
    using namespace render::mesh_records;
    auto table = LLStochasticEngine::transparencyTable();
    out.write(reinterpret_cast<const char*>(table.data()), table.size() * sizeof(table[0]));

    std::array<Index, 6> routes{};
    for (Index n = 255; n <= 257; ++n)
    {
        const auto preferred = vertexRoute(n, true, true);
        const auto restricted = vertexRoute(n, false, true);
        assert(vertexRoute(n, false, false) == VertexRoute::Unavailable);
        assert(preferred == (n == 255 ? VertexRoute::Pull : VertexRoute::Stream));
        assert(restricted == VertexRoute::Stream);
        routes[n - 255] = preferred == VertexRoute::Pull;
        routes[n - 252] = restricted == VertexRoute::Pull;
    }
    out.write(reinterpret_cast<const char*>(routes.data()), sizeof(routes));

    Slice chair{};
    chair.indices = 6;
    chair.vertices = 4;
    std::array<IndirectCommand, 500> commands;
    commands.fill(chair.makeCommand(0, 1, true));
    auto count = packInstances(commands, 0);
    if (count != 1 || commands[0].instances != commands.size()) return 2;
    out.write(reinterpret_cast<const char*>(commands.data()), sizeof(commands[0]));
    return !out;
}
