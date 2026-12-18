#include "../src/starts.hpp"
#include "seedlab.hpp"
#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
// 与参考端统一为 XP2 数据库编号，避免用肉眼或截图比较地块。
int feature(const seedlab::Map &m, int i) {
    if (m.wonder[i]) return m.wonder[i];
    if (m.feature[i] == 2 && m.biome[i] == 2) return 31;
    if (m.feature[i] == 2 && m.biome[i] == 3) return 32;
    constexpr int ids[] = {-1, 34, 0, 1, 5, 2, 3, 30, 4, 33};
    return ids[m.feature[i]];
}

template <typename Fn> void array(const char *name, int count, Fn get) {
    std::cout << ",\"" << name << "\":[";
    for (int i = 0; i < count; ++i) {
        if (i) std::cout << ',';
        std::cout << get(i);
    }
    std::cout << ']';
}
} // 匿名命名空间

int main() try {
    seedlab::Config cfg;
    seedlab::StartConfig start;
    std::string script;
    std::int32_t seed;
    if (!(std::cin >> script >> seed >> cfg.size >> cfg.temperature >> cfg.world_age >> cfg.rainfall >>
          cfg.sea >> cfg.resources >> cfg.start >> cfg.ley >> start.game_seed >> start.leader >> start.ai >>
          start.minors))
        return 2;
    cfg.script = seedlab::parse_map_script(script);
    seedlab::Engine engine(cfg);
    // 旧协议到城邦数结束。扩展行再提供奇观排除掩码和未打乱的可用城邦池。
    std::string rest;
    std::getline(std::cin, rest);
    std::istringstream extra(rest);
    std::uint64_t excluded = 0;
    std::vector<std::string> pool;
    const bool variants = bool(extra >> std::ws) && !extra.eof();
    if (variants) {
        if (!(extra >> excluded)) throw std::invalid_argument("奇观排除掩码无效");
        for (std::string key; extra >> key;) {
            if (!key.starts_with("CIVILIZATION_") ||
                key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") != std::string::npos ||
                std::find(pool.begin(), pool.end(), key) != pool.end())
                throw std::invalid_argument("无效或重复的城邦");
            pool.push_back(key);
        }
        if (pool.size() > 48 || start.minors < 0 || int(pool.size()) < start.minors)
            throw std::invalid_argument("城邦池大小不合法");
    }
    engine.generate(seed, excluded);
    const auto &m = engine.populate();
    seedlab::StartTrace trace;
    auto r = engine.predict_starts(start, &trace);
    const int n = m.count();
    std::cout << "{\"width\":" << m.width << ",\"height\":" << m.height
              << ",\"calls\":" << m.resource_calls.back() << ",\"state\":" << m.resource_state
              << ",\"start_calls\":" << r.calls << ",\"start_state\":" << r.state;
    array("terrain", n,
          [&](int i) { return m.land[i] ? 3 * (m.biome[i] - 2) + m.elevation[i] : 16 - m.biome[i]; });
    array("feature", n, [&](int i) { return feature(m, i); });
    array("continent", n,
          [&](int i) { return m.continent[i] < 0 ? -1 : m.continent_ids.at(m.continent[i]); });
    array("coastal_lowland", n, [&](int i) { return int(m.lowland[i]); });
    array("resource", n, [&](int i) { return int(m.resource[i]); });
    array("river_w_flow", n, [&](int i) { return int(m.rivers[3 * i]); });
    array("river_nw_flow", n, [&](int i) { return int(m.rivers[3 * i + 1]); });
    array("river_ne_flow", n, [&](int i) { return int(m.rivers[3 * i + 2]); });
    array("fertility", n, [&](int i) { return m.continent[i] < 0 ? -1 : int(trace.fertility[i]); });
    array("leaders", int(r.leaders.size()),
          [&](int i) { return '"' + std::string(r.leaders[i].key) + '"'; });
    array("seats", int(r.seats.size()), [&](int i) { return r.seats[i]; });
    if (variants) {
        // 普通随机对手局：第一轮没有预设随机城邦槽，只推进状态；第二轮从原池重新洗牌。
        seedlab::Random sync{trace.roster_state};
        sync.skip(static_cast<unsigned>(pool.size()));
        std::vector<std::string_view> order(pool.begin(), pool.end());
        if (start.minors)
            for (auto it = order.begin(); it != order.end(); ++it)
                std::iter_swap(it, it + sync.next(static_cast<unsigned>(order.end() - it)));
        order.resize(start.minors);
        auto seats = seedlab::starts::assign_city_states(seedlab::Grid(m.width, m.height), m, r, order);
        if (seats.size() != order.size()) throw std::runtime_error("城邦席位不足，不能分配身份");
        std::cout << ",\"game_state\":" << sync.state << ",\"before_wonders\":" << m.calls[11]
                  << ",\"after_wonders\":" << m.calls[12] << ",\"land_majors\":" << r.land_starts.size();
        array("minor_keys", start.minors, [&](int i) { return '"' + std::string(order[i]) + '"'; });
        array("minor_seats", start.minors, [&](int i) { return seats[i]; });
    }
    std::sort(r.minor_starts.begin(), r.minor_starts.end());
    array("minors", int(r.minor_starts.size()), [&](int i) { return r.minor_starts[i]; });
    array("start_resource", n, [&](int i) { return int(r.estimated_resource[i]); });
    std::cout << "}\n";
    return std::cout ? 0 : 1;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
