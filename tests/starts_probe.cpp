#include "seedlab.hpp"
#include <algorithm>
#include <iostream>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace seedlab;
namespace {
void word(std::uint32_t n) {
    std::cout.write(reinterpret_cast<const char *>(&n), 4);
}
template <class T> void layer(const std::vector<T> &a) {
    word(static_cast<std::uint32_t>(a.size()));
    if (!a.empty()) std::cout.write(reinterpret_cast<const char *>(a.data()), a.size() * sizeof(T));
}
} // 匿名命名空间
int main(int argc, char **argv) {
    static_assert(sizeof(int) == 4);
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    Config c;
    if (argc > 2) return 2;
    if (argc == 2) c.script = parse_map_script(argv[1]);
    if (!(std::cin >> c.size >> c.temperature >> c.world_age >> c.rainfall >> c.sea >> c.resources >>
          c.start >> c.ley))
        return 2;
    Engine engine(c);
    StartConfig options;
    std::int32_t seed = 0, last = 0;
    bool first = true;
    while (std::cin >> seed >> options.game_seed >> options.leader >> options.ai >> options.minors) {
        if (first || seed != last) engine.generate(seed);
        first = false;
        last = seed;
        StartTrace trace;
        auto result = engine.predict_starts(options, &trace);
        const auto &map = engine.populate();
        std::vector<int> leaders;
        for (auto &l : result.leaders) leaders.push_back(int(&find_leader(l.key) - leader_pool().data()));
        layer(leaders);
        layer(map.resource);
        layer(trace.flags);
        layer(trace.fertility);
        layer(result.land_starts);
        layer(result.major_fallback);
        word(result.ocean_start);
        layer(trace.prepared);
        word(trace.prepared_state);
        word(trace.assigned_state);
        layer(result.seats);
        word(result.player_ties);
        word(result.state);
        word(result.calls);
        layer(trace.minor_flags);
        layer(trace.minor_fertility);
        layer(result.minor_starts);
        layer(result.minor_fallback);
        layer(result.estimated_resource);
    }
    return std::cin.eof() && std::cout ? 0 : 1;
}
