#include "seedlab.hpp"
#include <iostream>
#include <string>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
// 逐字段输出小端字节流，避免把编译器的结构体填充字节写入差分结果。
int main(int argc, char **argv) {
    const bool named = argc == 7 || argc == 10;
    if (named) --argc;
    if (argc != 6 && argc != 9) return 2;
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    seedlab::Config config{std::stoi(argv[1]), std::stoi(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]),
                           std::stoi(argv[5])};
    if (argc == 9) {
        config.resources = std::stoi(argv[6]);
        config.start = std::stoi(argv[7]);
        config.ley = std::stoi(argv[8]) != 0;
    }
    if (named) config.script = seedlab::parse_map_script(argv[argc]);
    seedlab::Engine engine(config);
    auto u32 = [](std::uint32_t v) {
        for (int k = 0; k < 4; ++k) std::cout.put(char(v >> (8 * k)));
    };
    std::int32_t seed;
    while (std::cin >> seed) {
        const auto &m = engine.generate(seed);
        for (auto x : m.calls) u32(x);
        u32(m.state);
        if (argc == 9) {
            engine.populate();
            for (auto x : m.resource_calls) u32(x);
            u32(m.resource_state);
            for (auto *a : {&m.lowland, &m.resource})
                std::cout.write(reinterpret_cast<const char *>(a->data()), m.count());
        }
        for (auto *a : {&m.land, &m.elevation, &m.biome, &m.feature, &m.lake, &m.wet, &m.fresh, &m.boundary,
                        &m.wonder})
            std::cout.write(reinterpret_cast<const char *>(a->data()), m.count());
        for (int i = 0; i < m.count(); ++i) {
            auto v = std::uint16_t(m.continent[i]);
            std::cout.put(char(v));
            std::cout.put(char(v >> 8));
        }
        std::cout.write(reinterpret_cast<const char *>(m.rivers.data()), m.rivers.size());
        for (auto *a : {&m.continent_ids, &m.volcanoes}) {
            u32(a->size());
            for (auto v : *a) u32(v);
        }
        u32(m.wonders.size());
        for (auto &x : m.wonders) {
            u32(x.id);
            u32(x.length);
            for (int i : x.tiles()) u32(i);
        }
    }
}
