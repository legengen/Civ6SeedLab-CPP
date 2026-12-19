#include "preview_tiles.hpp"
#include <iomanip>
#include <iostream>
#include <set>

using namespace seedlab;

// 仅接受一条 discovery_store.Job，按该行配置重建，不读取或写入任务库。
int main() try {
    std::ios::sync_with_stdio(false);
    std::uint64_t seq;
    std::int32_t seed;
    int script, layers;
    Config c;
    if (!(std::cin >> seq >> seed >> script >> c.size >> c.temperature >> c.world_age >> c.rainfall >>
          c.sea >> c.resources >> c.start >> c.ley >> layers) ||
        layers != 1)
        return 2;
    c.script = map_info(static_cast<MapScript>(script)).script;
    Engine engine(c);
    engine.generate(seed);
    const auto &m = engine.populate();
    std::cout << "{\"seed\":" << seed << ",\"width\":" << m.width << ",\"height\":" << m.height
              << (wraps_x(m.script) ? "" : ",\"wrapX\":false") << ",\"rng\":[" << m.state << ','
              << m.calls.back() << ',' << m.resource_state << ',' << m.resource_calls.back()
              << "],\"wonders\":{";
    bool first = true;
    for (const auto &w : m.wonders) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << '"' << w.id << "\":" << std::quoted(wonder_name(w.id));
    }
    std::cout << "},\"resources\":{";
    first = true;
    for (int r : std::set<int>(m.resource.begin(), m.resource.begin() + m.count())) {
        if (r < 0) continue;
        if (!first) std::cout << ',';
        first = false;
        std::cout << '"' << r << "\":[" << std::quoted(resource_name(r)) << ",\"" << resource_group(r)
                  << "\"]";
    }
    std::cout << "},\"tiles\":[";
    write_preview_tiles(std::cout, engine, m);
    std::cout << "]}\n";
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
